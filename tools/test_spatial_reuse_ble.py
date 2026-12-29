"""Regression checks for BLE control ordering and two-clock TX alignment."""

from io import BytesIO
import unittest

from collect_spatial_reuse_ble import (
    END_US, INTENDED, MASK, PERIOD_US, RX_A, RX_B, START_US, TICKS_PER_US,
    TX_A, TX_B, SpatialReuse, packet_timing,
)
from collect_uwb_trends import PACKETS_PER_RATE
from collect_uwb_trends_ble import (
    ARMED, COMMAND, DONE, PAGE_SELECT_UUID, PAGE_UUID, SELECT, STATUS,
    STATUS_UUID, SYNC_PREPARE, WRITE_UUID,
)


def timing_log(token, reference, offset_us=0, skew=0, count=PACKETS_PER_RATE, slip=0):
    end = (reference + round(END_US * TICKS_PER_US * (1 + skew))) & MASK
    lines = [f'REUSE_REF,{token},{reference},{end}']
    for seq in range(count):
        local = round((START_US + offset_us + PERIOD_US * seq) * TICKS_PER_US)
        stamp = (reference + local + (slip if seq == 1 else 0)) & MASK
        lines.append(f'REUSE_TS,{token},{seq},{stamp}')
    return ('\n'.join(lines) + '\n').encode()


class TimingTest(unittest.TestCase):
    def test_wrap_and_clock_rate_correction(self):
        leader = timing_log(1, MASK - 2000)
        follower = timing_log(2, 14239, -100, 20e-6)
        rows = packet_timing(leader, 1, follower, 2, -100, 6810)
        self.assertEqual(len(rows), 100)
        self.assertAlmostEqual(rows[0]['tx_offset_us'], -100.238, places=2)
        self.assertLess(rows[-1]['tx_offset_us'], -130)
        self.assertGreater(rows[-1]['tx_overlap_est_us'], 0)

    def test_separated_bursts_and_missing_or_late_packet(self):
        leader = timing_log(1, 111)
        follower = timing_log(2, 222, 2000)
        rows = packet_timing(leader, 1, follower, 2, 2000, 850)
        self.assertTrue(all(row['tx_overlap_est_us'] == 0 for row in rows))
        for faulty in (timing_log(2, 222, 2000, count=99), timing_log(2, 222, 2000, slip=2048)):
            with self.assertRaises(ValueError):
                packet_timing(leader, 1, faulty, 2, 2000, 850)


class ScriptedRadio:
    def __init__(self, role, peers, operations):
        self.role, self.peers, self.operations = role, peers, operations
        self.is_connected = True
        self.token = self.state = self.rate = self.power = 0
        self.log = b''
        self.page = (0, 0)

    async def write_gatt_char(self, characteristic, payload, response):
        if characteristic == PAGE_SELECT_UUID:
            token, start, count = SELECT.unpack(payload)
            assert token == self.token and self.state == DONE
            self.page = start, count
            return
        assert characteristic == WRITE_UUID and response
        action, token, rate, power = COMMAND.unpack(payload[:COMMAND.size])
        action = chr(action)
        self.operations.append((self.role, action))
        if action in ('S', 'W', 'A'):
            self.token, self.rate, self.power = token, rate, power
            self.state = ARMED
        if action == 'W':
            _, _, _, _, sync_token, self.offset = SYNC_PREPARE.unpack(payload)
            assert sync_token == self.peers[TX_A].token
        if action == 'A':
            self.log = f'TREND_ARMED,1,{token},{rate}\n'.encode()
        if action == 'G':
            assert token == self.token
            assert all(peer.state == ARMED for peer in self.peers.values())
            for index, tx in enumerate((TX_A, TX_B)):
                peer = self.peers[tx]
                offset = peer.offset if tx == TX_B else 0
                peer.log = timing_log(peer.token, 333 * (index + 1), offset)
                peer.log += (f'TREND_TX,{peer.token},{peer.rate},{peer.power},100,1\n'
                             f'TREND_END,0,{peer.token}\n').encode()
                peer.state = DONE
        if action == 'C':
            assert token == self.token
            assert self.peers[TX_A].state == self.peers[TX_B].state == DONE
            self.log += (f'TREND_RX,1,{token},{self.rate},95,0,15,0,20,500,20,0\n'
                         f'TREND_END,1,{token}\n').encode()
            self.state = DONE

    async def read_gatt_char(self, characteristic):
        if characteristic == STATUS_UUID:
            return STATUS.pack(self.token, self.state, len(self.log), False)
        assert characteristic == PAGE_UUID
        start, count = self.page
        return self.log[start:start + count]


class CommandOrderTest(unittest.IsolatedAsyncioTestCase):
    async def test_prepare_both_transmitters_and_arm_before_go(self):
        operations = []
        boards = SpatialReuse.__new__(SpatialReuse)
        clients = {}
        for role in (TX_A, RX_A, TX_B, RX_B):
            clients[role] = ScriptedRadio(role, clients, operations)
        boards.clients = clients
        boards.logs = {role: BytesIO() for role in clients}
        captures, times = await boards._trial(
            {tx: (rx,) for tx, rx in INTENDED.items()}, 6810,
            {TX_A: 0xFEFEFEFE, TX_B: 0x22222222}, -200,
        )
        self.assertEqual(operations, [
            (TX_A, 'S'), (TX_B, 'W'), (RX_A, 'A'), (RX_B, 'A'),
            (TX_A, 'G'), (RX_A, 'C'), (RX_B, 'C'),
        ])
        self.assertEqual(len(times), 100)
        self.assertAlmostEqual(times[0]['tx_offset_us'], -200, places=4)
        for capture in captures.values():
            row = capture.export({1: {}})['rows'][0]
            self.assertEqual(row['status'], 'ok')
            self.assertEqual(row['received'], 95)
            self.assertEqual(row['foreign_frames'], 15)
