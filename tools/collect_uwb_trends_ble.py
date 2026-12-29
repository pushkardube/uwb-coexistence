"""BLE transport for the trend collector's timed UWB transactions."""

import asyncio
from contextlib import AsyncExitStack
from dataclasses import dataclass
from struct import Struct

from collect_uwb_trends import Capture, REPORTS, new_token

SUFFIX = '-9124-4d6c-995e-5b443ccd07d8'
WRITE_UUID = '8a265f21' + SUFFIX
STATUS_UUID = '8a265f22' + SUFFIX
PAGE_SELECT_UUID = '8a265f23' + SUFFIX
PAGE_UUID = '8a265f24' + SUFFIX
COMMAND = Struct('<BIHI')
SYNC_PREPARE = Struct('<BIHIIi')
STATUS = Struct('<IBHB')
SELECT = Struct('<IHH')
ARMED = 3
DONE = 4
PAGE_SIZE = 192
SHORT_PAGE_SIZE = 20


@dataclass(frozen=True)
class BoardStatus:
    token: int
    state: int
    length: int
    overflow: bool


class BleBoards:
    """Keep one BLE connection per board and read each completed log by token."""

    def __init__(self, stack, directory, addresses):
        self.streams = dict(addresses)
        self.clients = {}
        self.loop = asyncio.new_event_loop()
        stack.callback(self.loop.close)
        self.connections = AsyncExitStack()
        stack.callback(lambda: self.loop.run_until_complete(self.connections.aclose()))
        self.logs = {role: stack.enter_context((directory / f'board_{role}_ble.log').open('ab'))
                     for role in addresses}
        try:
            self.loop.run_until_complete(self.connect(addresses))
        except Exception as error:
            raise RuntimeError(f'Could not connect the BLE trend boards: {error}') from error

    async def connect(self, addresses):
        from bleak import BleakClient, BleakScanner

        devices = {device.address.upper(): device for device in await BleakScanner.discover(timeout=8)}
        for role, address in addresses.items():
            if address not in devices:
                raise RuntimeError(f'Board {role} at {address} was not discovered over BLE')
            client = await self.connections.enter_async_context(BleakClient(devices[address], timeout=10))
            if client.services.get_characteristic(STATUS_UUID) is None:
                raise RuntimeError(f'Board {role} needs the corridor trend BLE firmware')
            self.clients[role] = client

    async def command(self, role, operation, token, rate=0, power=0, *, sync_token=0, offset_us=0):
        if operation == 'W':
            request = SYNC_PREPARE.pack(ord(operation), token, rate, power, sync_token, offset_us)
        else:
            request = COMMAND.pack(ord(operation), token, rate, power)
        await asyncio.wait_for(self.clients[role].write_gatt_char(WRITE_UUID, request, response=True), 3)

    async def status(self, role):
        client = self.clients[role]
        if not client.is_connected:
            await asyncio.wait_for(client.connect(), 8)
        raw = await asyncio.wait_for(client.read_gatt_char(STATUS_UUID), 3)
        if len(raw) != STATUS.size:
            raise RuntimeError(f'Unexpected BLE status size on board {role}')
        return BoardStatus(*STATUS.unpack(raw))

    async def wait(self, role, token, state, seconds):
        deadline = asyncio.get_running_loop().time() + seconds
        while asyncio.get_running_loop().time() < deadline:
            current = await self.status(role)
            if current.token == token and current.state == state:
                return current
            if current.token == token and state == ARMED and current.state == DONE:
                raise RuntimeError(f'Board {role} closed before transmitting')
            await asyncio.sleep(0.04)
        raise TimeoutError(f'Board {role} timed out waiting for its BLE trend report')

    async def download(self, role, report):
        client = self.clients[role]
        data = bytearray()
        page_size = PAGE_SIZE
        while len(data) < report.length:
            count = min(page_size, report.length - len(data))
            request = SELECT.pack(report.token, len(data), count)
            await asyncio.wait_for(client.write_gatt_char(PAGE_SELECT_UUID, request, response=True), 3)
            block = await asyncio.wait_for(client.read_gatt_char(PAGE_UUID), 3)
            if len(block) == count:
                data.extend(block)
            elif page_size != SHORT_PAGE_SIZE and 0 < len(block) < count:
                # Some BLE stacks do not return the long-read continuation.
                page_size = SHORT_PAGE_SIZE
            else:
                raise RuntimeError(f'Incomplete BLE transcript page on board {role}')
        self.logs[role].write(data)
        self.logs[role].flush()
        if report.overflow:
            raise RuntimeError(f'BLE transcript overflow on board {role}')
        return data

    async def _collect(self, capture, role):
        report = await self.wait(role, capture.token, DONE, 14)
        data = await self.download(role, report)
        for line in data.decode('ascii').splitlines():
            tag, *fields = line.split(',')
            if tag in REPORTS:
                capture.add(role, tag, fields)

    async def _exchange(self, receivers, rate, power, token):
        capture = Capture(token, receivers, rate, power)
        attempted = []
        transmitter_started = False
        cleanup_errors = []
        try:
            for role in receivers:
                attempted.append(role)
                await self.command(role, 'A', token, rate)
            await asyncio.gather(*(self.wait(role, token, ARMED, 4) for role in receivers))
            transmitter_started = True
            await self.command(0, 'T' if rate else 'R', token, rate, power)
            await self.wait(0, token, DONE, 6)
            ready = await asyncio.gather(*(self.status(role) for role in receivers))
            for role, status in zip(receivers, ready):
                if status.token != token or status.state != ARMED:
                    capture.early_rx.add(role)
            capture.tx_finished_before_close = True
        except Exception as error:
            capture.issue = str(error)
        finally:
            closed = await asyncio.gather(
                *(self.command(role, 'C', token) for role in attempted), return_exceptions=True,
            )
            cleanup_errors.extend(str(result) for result in closed if isinstance(result, Exception))
        participants = ([0] if transmitter_started else []) + attempted
        reports = await asyncio.gather(
            *(self._collect(capture, role) for role in participants), return_exceptions=True,
        )
        cleanup_errors.extend(str(result) for result in reports if isinstance(result, Exception))
        capture.issue = capture.issue or '; '.join(cleanup_errors)
        return capture

    def exchange(self, receivers, rate=0, power=0, token=None):
        return self.loop.run_until_complete(self._exchange(receivers, rate, power, token or new_token()))
