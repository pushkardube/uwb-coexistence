#!/usr/bin/env python3
"""Guide DS-TWR position measurements and one-way UWB burst capture over USB."""

import argparse
import csv
from contextlib import ExitStack
from datetime import datetime, timezone
import itertools
import json
import math
from pathlib import Path
import random
import re
import secrets
from statistics import median
from time import monotonic, sleep

from capture_files import write_json

PACKETS_PER_RATE = 100
RATES = (850, 6810)
POWERS = (0xFEFEFEFE, 0x82828282, 0x22222222)
PLANS = {
    'bench': (1, [0], POWERS[:2], 1),
    'distance': (5, [0], POWERS[:1], 3),
    'angle': (2, list(range(0, 360, 45)) + [0], POWERS[:1], 3),
    'power': (1, [0], POWERS, 3),
    'corridor': (5, [90], POWERS[:1], 3),
}
RANGE_POWER = '0xFEFEFEFE'
TX_COMPLETE = 1
USB_CLOSE = 0
BURST_FIELDS = (
    'source', 'transport', 'token', 'position', 'pose', 'repeat', 'utc', 'role', 'distance_mm',
    'range_samples', 'range_error', 'yaw_deg', 'tx_yaw_deg', 'rate_kbps', 'tx_power_hex',
    'tx_power_readback_hex', 'sent', 'received', 'prr_pct', 'rssi_samples',
    'median_rssi_db', 'wrong_rate', 'foreign_frames', 'rx_errors',
    'rx_arms', 'rx_polls', 'rx_events', 'tx_end', 'rx_end', 'status', 'reason',
    'rx_dgc_enabled',
)
PACKET_FIELDS = ('token', 'role', 'rate_kbps', 'sequence', 'rssi_db',
                 'cir_power', 'preamble_count', 'dgc')
REPORTS = {
    'TREND_ARMED': (3, 1), 'TREND_TX': (5, 0), 'TREND_RX': (11, 1),
    'TREND_RSSI': (8, 1), 'TREND_DGC': (3, 1), 'TREND_RANGE': (5, 0), 'TREND_END': (2, 1),
}


def utc_now():
    return datetime.now(timezone.utc).isoformat()


def new_token():
    # The range exchange also uses the low 16 bits as its on-air round ID.
    return secrets.randbits(16) << 16 | (secrets.randbelow(0xffff) + 1)


def power_word(text, channel=None):
    word = int(text, 0)
    octet = word & 0xff
    if channel is not None:
        if word != octet * 0x01010101 or (channel == 9 and (octet & 3) == 3):
            raise argparse.ArgumentTypeError('Use four equal DW3000 gain bytes and a coarse code supported by the selected channel')
        return word
    if word != octet * 0x01010101 or octet & 3 != 2:
        raise argparse.ArgumentTypeError('Use four equal DW3000 gain bytes, each with coarse gain 2')
    return word


def ble_address(text):
    if not re.fullmatch(r'(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}', text):
        raise argparse.ArgumentTypeError('Use a Bluetooth address in AA:BB:CC:DD:EE:FF form')
    return text.upper()


def hex_word(word):
    return f'0x{word:08X}'


def make_tasks(config, position, pose):
    for repeat in range(1, config['repeats'] + 1):
        cases = list(itertools.product(config['rates'], config['powers']))
        random.Random(f"{config['seed']}:{position}:{pose}:{repeat}").shuffle(cases)
        for rate, power in cases:
            yield repeat, rate, power


class UsbBoards:
    """Route token-matched reports while retaining the complete UART transcript."""

    def __init__(self, stack, directory, ports):
        import serial

        self.streams, self.logs, self.partial = {}, {}, {}
        for role, port in ports.items():
            self.streams[role] = stack.enter_context(serial.Serial(
                port, 115200, timeout=0, write_timeout=2, exclusive=True))
            self.logs[role] = stack.enter_context((directory / f'board_{role}.log').open('ab'))
            self.partial[role] = b''
        sleep(1)

    def send(self, role, command):
        # Pace the short control message for the firmware's polled UART.
        for byte in command:
            self.streams[role].write(bytes([byte]))
            sleep(0.002)

    def command(self, role, operation, token, rate=0, power=0):
        self.send(role, f'!{operation},{token:08x},{rate},{power:08x}\n'.encode('ascii'))

    def pump(self, capture):
        for role, stream in self.streams.items():
            data = stream.read(stream.in_waiting)
            if not data:
                continue
            self.logs[role].write(data)
            self.logs[role].flush()
            *lines, self.partial[role] = (self.partial[role] + data).split(b'\n')
            for raw in lines:
                marker = raw.find(b'TREND_')
                if marker < 0:
                    continue
                tag, *fields = raw[marker:].decode('ascii').strip().split(',')
                if tag in REPORTS:
                    capture.add(role, tag, fields)

    def wait(self, capture, ready, seconds, action):
        deadline = monotonic() + seconds
        while not ready():
            if monotonic() >= deadline:
                raise TimeoutError(action)
            self.pump(capture)
            sleep(0.005)

    def exchange(self, receivers, rate=0, power=0, token=None):
        capture = Capture(token or new_token(), receivers, rate, power)
        attempted = []
        try:
            for role in receivers:
                attempted.append(role)
                self.command(role, 'A', capture.token, rate)
            self.wait(capture, lambda: capture.all_armed or capture.ended & set(receivers),
                      3, 'Receiver arm timed out')
            if not capture.all_armed or capture.ended:
                raise RuntimeError('Receiver closed before transmit')
            self.command(0, 'T' if rate else 'R', capture.token, rate, power)
            self.wait(capture, lambda: 0 in capture.ended, 5, 'Transmitter timed out')
            capture.tx_finished_before_close = True
        except (OSError, RuntimeError, ValueError) as error:
            capture.issue = str(error)
        finally:
            for role in attempted:
                try:
                    self.send(role, b'c')
                except OSError as error:
                    capture.issue = capture.issue or str(error)
        try:
            self.wait(capture, lambda: set(attempted) <= capture.ended, 4,
                      'Receiver completion timed out')
        except (OSError, RuntimeError, ValueError) as error:
            capture.issue = capture.issue or str(error)
        return capture


class Capture:
    """Validate each UART record against the board role and capture token."""

    def __init__(self, token, receivers, rate, power, *, allow_foreign_frames=False):
        self.token, self.receivers, self.rate, self.power = token, receivers, rate, power
        self.armed, self.ended = set(), set()
        self.tx = None
        self.rx, self.ranges, self.samples = {}, {}, {}
        self.early_rx = set()
        self.dgc_enabled = {}
        self.issue = ''
        self.tx_finished_before_close = False
        self.allow_foreign_frames = allow_foreign_frames

    @property
    def all_armed(self):
        return self.armed == set(self.receivers)

    def add(self, role, tag, fields):
        width, token_index = REPORTS[tag]
        if len(fields) != width:
            raise ValueError(f'Malformed {tag} on board {role}')
        values = tuple(map(int, fields))
        if values[token_index] != self.token:
            return
        if token_index and values[0] != role:
            raise ValueError(f'Wrong firmware role reported on board {role}')
        if tag == 'TREND_END':
            self.ended.add(role)
        elif role == 0 and tag == 'TREND_RANGE':
            _, peer, mm, samples, error = values
            self.ranges[peer] = (mm, samples, error)
        elif role == 0 and tag == 'TREND_TX':
            self.tx = values[1:]
        elif role in self.receivers:
            if tag == 'TREND_ARMED' and values[2] == self.rate:
                self.armed.add(role)
            elif tag == 'TREND_RX':
                if not self.tx_finished_before_close:
                    self.early_rx.add(role)
                self.rx[role] = values[2:]
            elif tag == 'TREND_DGC':
                if values[2] not in (0, 1):
                    raise ValueError(f'Invalid DGC state on board {role}')
                self.dgc_enabled[role] = values[2]
            elif tag == 'TREND_RSSI':
                _, _, rate, seq, mdb, power, accum, dgc = values
                if rate == self.rate and 0 <= seq < PACKETS_PER_RATE:
                    self.samples[(role, seq)] = (mdb / 1000, power, accum, dgc)

    def range_valid(self, role):
        mm, samples, _ = self.ranges.get(role, (0, 0, 0))
        rx = self.rx.get(role)
        return (not self.issue and self.tx_finished_before_close and role in self.ended and role not in self.early_rx
                and rx and rx[0] == 0 and rx[-1] == USB_CLOSE and mm > 0 and samples >= 3)

    def export(self, geometry):
        tx_rate, power, sent, tx_end = self.tx or (None,) * 4
        rows, packets = [], []
        for role in self.receivers:
            rx_rate, received, wrong, foreign, errors, arms, polls, events, rx_end = self.rx.get(role, (None,) * 9)
            usable = (not self.issue and self.tx_finished_before_close and role in self.armed
                      and role in self.ended and role not in self.early_rx and tx_rate == rx_rate == self.rate
                      and power == self.power and sent == PACKETS_PER_RATE and tx_end == TX_COMPLETE
                      and rx_end == USB_CLOSE and arms and arms >= 2 and polls and events
                      and not wrong and (self.allow_foreign_frames or not foreign)
                      and 0 <= received <= sent)
            samples = [(seq, values) for (receiver, seq), values in sorted(self.samples.items())
                       if receiver == role]
            if received is not None and len(samples) > received:
                usable = False
            if not usable:
                status = 'invalid'
                reason = self.issue or 'Unconfirmed burst, power, rate, or RX window'
            elif not received:
                status = 'unverified_zero'
                reason = 'Receiver activity diagnostics have not validated a zero-packet window on hardware'
            else:
                status, reason = 'ok', ''
            signal = [values[0] for _, values in samples]
            rows.append(dict(
                **geometry[role], token=self.token, role=f'rx{role}', rate_kbps=self.rate,
                tx_power_hex=hex_word(self.power), tx_power_readback_hex=hex_word(power) if power is not None else '',
                sent=sent, received=received, prr_pct=100 * received / sent if status == 'ok' else '',
                rssi_samples=len(signal), median_rssi_db=median(signal) if signal else '',
                wrong_rate=wrong, foreign_frames=foreign, rx_errors=errors,
                rx_arms=arms, rx_polls=polls, rx_events=events,
                tx_end=tx_end, rx_end=rx_end, status=status, reason=reason,
                rx_dgc_enabled=self.dgc_enabled.get(role),
            ))
            for seq, (rssi, cir, accum, dgc) in samples:
                packets.append(dict(token=self.token, role=f'rx{role}', rate_kbps=self.rate,
                                    sequence=seq, rssi_db=rssi, cir_power=cir, preamble_count=accum, dgc=dgc))
        return dict(rows=rows, packets=packets)


def export_csv(directory):
    """Rebuild tables from atomic burst records after normal exit or interruption."""
    with (directory / 'bursts.csv').open('w', newline='') as bursts, \
         (directory / 'packets.csv').open('w', newline='') as packets:
        groups = csv.DictWriter(bursts, fieldnames=BURST_FIELDS)
        samples = csv.DictWriter(packets, fieldnames=PACKET_FIELDS)
        groups.writeheader()
        samples.writeheader()
        for path in sorted((directory / 'bursts').glob('*.json')):
            record = json.loads(path.read_text())
            groups.writerows(record['rows'])
            samples.writerows(record['packets'])


def capture_position(boards, receivers, directory, position, as_placed, moving, allow_unranged_reference):
    placement = 'leave both boards as placed' if as_placed else f'place RX{moving} on the test line at 0°'
    while True:
        answer = input(f'Position {position}: {placement}. Enter=range, q=stop: ')
        if answer.lower() == 'q':
            return None
        capture = boards.exchange(receivers)
        write_json(directory / 'ranges' / f'{position:03}_{capture.token:010}.json',
                   dict(token=capture.token, tx_power_hex=RANGE_POWER,
                        ranges=capture.ranges, receiver_reports=capture.rx, reason=capture.issue))
        valid = {role for role in receivers if capture.range_valid(role)}
        if len(valid) == len(receivers) or (allow_unranged_reference and moving in valid):
            return {
                str(role): capture.ranges[role] if role in valid
                else ('', *capture.ranges.get(role, (0, 0, 0))[1:])
                for role in receivers
            }
        print(f'No verified range for every receiver: {capture.issue or capture.ranges}. Retry at this position.')


def run(boards, directory, session):
    config = session['config']
    receivers = tuple(role for role in boards.streams if role)
    moving = config.get('moving_receiver', 1)
    for position in range(1, config['positions'] + 1):
        missing = [
            (pose, angle, repeat, rate, power)
            for pose, angle in enumerate(config['angles'], 1)
            for repeat, rate, power in make_tasks(config, position, pose)
            if not burst_path(directory, position, pose, repeat, rate, power).is_file()
        ]
        if not missing:
            continue
        key = str(position)
        if key not in session['ranges']:
            ranges = capture_position(
                boards, receivers, directory, position, config.get('as_placed', False), moving,
                config.get('allow_unranged_reference', False),
            )
            if ranges is None:
                return
            session['ranges'][key] = ranges
            write_json(directory / 'session.json', session)
        else:
            if input(f'Restore RX{moving} at saved position {position}. Enter=continue, q=stop: ').lower() == 'q':
                return
        previous_pose = None
        for pose, angle, repeat, rate, power in missing:
            if pose != previous_pose:
                placement = f'leave RX{moving} as placed' if angle is None else f'set RX{moving} yaw to {angle:g}°'
                if input(f'Position {position}: {placement}. Enter=capture, q=stop: ').lower() == 'q':
                    return
                previous_pose = pose
            geometry = {}
            for role in receivers:
                mm, samples, error = session['ranges'][key][str(role)]
                geometry[role] = dict(source='hardware', position=position, pose=pose,
                                      repeat=repeat, utc=utc_now(), distance_mm=mm,
                                      range_samples=samples, range_error=error,
                                      yaw_deg=angle if role == moving else config['reference_yaw'],
                                      tx_yaw_deg=config.get('tx_yaw_deg'))
            data = boards.exchange(receivers, rate, power).export(geometry)
            path = burst_path(directory, position, pose, repeat, rate, power)
            failed = any(row['status'] == 'invalid' for row in data['rows'])
            if failed:
                path = path.with_name(f'{path.stem}_invalid_{data["rows"][0]["token"]:010}.json')
                for row in data['rows']:
                    if row['status'] == 'ok':
                        row.update(status='invalid', prr_pct='', reason='Other receiver in shared burst was invalid')
            write_json(path, data)
            report = ', '.join(f"{row['role']} {row['received']}/{row['sent']} ({row['status']})"
                               for row in data['rows'])
            print(f'{rate} kbps {hex_word(power)} repeat {repeat}: {report}', flush=True)
            if failed:
                # Preserve the failed attempt and require an intentional resume.
                raise RuntimeError(f'Invalid capture saved as {path.name}. Check the raw logs before resuming.')


def burst_path(directory, position, pose, repeat, rate, power):
    return directory / 'bursts' / f'{position:03}_{pose:03}_{repeat:03}_{rate}_{power:08x}.json'


def jlink_port(probe):
    return f'/dev/serial/by-id/usb-SEGGER_J-Link_{probe:012d}-if00'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--test', choices=PLANS, default='bench')
    parser.add_argument('--tx', type=int, help='TX J-Link serial')
    parser.add_argument('--rx1', type=int, help='RX1 J-Link serial (required when using RX1 as the reference)')
    parser.add_argument('--rx2', type=int, help='RX2 J-Link serial')
    parser.add_argument('--moving-receiver', type=int, choices=(1, 2), default=1,
                        help='firmware role of the receiver that moves or rotates')
    parser.add_argument('--reference-yaw', type=float, help='reference receiver yaw, blank if unmeasured')
    parser.add_argument('--allow-unranged-reference', action='store_true',
                        help='capture bursts even if only the moving receiver has a valid range')
    parser.add_argument('--positions', type=int)
    parser.add_argument('--angles', nargs='+', type=float)
    parser.add_argument('--powers', nargs='+', type=power_word)
    parser.add_argument('--rates', nargs='+', type=int, choices=RATES, default=list(RATES))
    parser.add_argument('--repeats', type=int)
    parser.add_argument('--seed', type=int, default=42)
    parser.add_argument('--notes', default='', help='room, height, fixture, and geometry notes')
    parser.add_argument('--resume', action='store_true', help='continue the saved test and board configuration')
    parser.add_argument('--plan-only', action='store_true', help='print capture size without accessing boards')
    parser.add_argument('--as-placed', action='store_true', help='leave both boards in place and save yaw as unmeasured')
    args = parser.parse_args()
    directory = args.out.resolve()
    try:
        if args.resume:
            session = json.loads((directory / 'session.json').read_text())
        else:
            positions, angles, powers, repeats = PLANS[args.test]
            probes = {}
            if args.tx is not None:
                probes[0] = args.tx
            if args.rx1 is not None:
                probes[1] = args.rx1
            if args.rx2 is not None:
                probes[2] = args.rx2
            if not args.plan_only and (0 not in probes or args.moving_receiver not in probes):
                parser.error('Provide J-Link serials for TX and the selected moving receiver')
            if not args.plan_only and args.test == 'corridor' and len(probes) != 3:
                parser.error('The corridor preset requires both receivers')
            if len(probes) != len(set(probes.values())) or any(probe <= 0 for probe in probes.values()):
                parser.error('Use distinct positive J-Link serial numbers')
            config = dict(
                positions=positions if args.positions is None else args.positions,
                angles=args.angles or angles, powers=args.powers or powers,
                repeats=repeats if args.repeats is None else args.repeats, rates=args.rates,
                reference_yaw=args.reference_yaw, moving_receiver=args.moving_receiver,
                allow_unranged_reference=args.allow_unranged_reference,
                seed=args.seed, notes=args.notes,
                ports={role: jlink_port(probe) for role, probe in probes.items()}, test=args.test,
            )
            if min(config['positions'], config['repeats']) < 1:
                parser.error('Positions and repeats must be positive')
            known_angles = config['angles'] + ([args.reference_yaw] if args.reference_yaw is not None else [])
            if not all(math.isfinite(angle) and 0 <= angle < 360 for angle in known_angles):
                parser.error('Use angles from 0 to below 360 degrees')
            if len(set(config['powers'])) != len(config['powers']) or len(set(config['rates'])) != len(config['rates']):
                parser.error('Power settings and data rates must be unique')
            if args.as_placed:
                if (args.test != 'bench' or (not args.plan_only and len(probes) != 2)
                        or args.angles or config['positions'] != 1):
                    parser.error('--as-placed requires one position in a two-board bench test without --angles')
                config.update(as_placed=True, angles=[None])
            session = dict(config=config, created_utc=utc_now(), ranges={})
        config = session['config']
        expected = math.prod([config['positions'], len(config['angles']), len(config['powers']),
                              len(config['rates']), config['repeats']])
        print(f'{config["test"]}: {expected} bursts, {expected * PACKETS_PER_RATE} transmitted packets')
        if args.plan_only:
            return
        if not args.resume:
            directory.mkdir(parents=True, exist_ok=False)
            (directory / 'bursts').mkdir()
            (directory / 'ranges').mkdir()
            write_json(directory / 'session.json', session)
        try:
            with ExitStack() as stack:
                boards = UsbBoards(stack, directory, {int(role): port for role, port in config['ports'].items()})
                run(boards, directory, session)
        finally:
            export_csv(directory)
        print(f'Saved results to {directory}')
    except (ImportError, OSError, ValueError, RuntimeError, EOFError) as error:
        parser.exit(1, f'{error}\n')
    except KeyboardInterrupt:
        parser.exit(130, 'Stopped. Completed burst records are saved.\n')


if __name__ == '__main__':
    main()
