#!/usr/bin/env python3
"""Range and capture two independent UWB links controlled over Bluetooth."""

import argparse
import asyncio
from contextlib import ExitStack
import csv
from pathlib import Path

from capture_files import write_json
from collect_uwb_trends import (
    BURST_FIELDS, PACKET_FIELDS, PACKETS_PER_RATE, REPORTS, RATES, Capture,
    ble_address, new_token, power_word, utc_now,
)
from collect_uwb_trends_ble import ARMED, DONE, BleBoards

TX_A, RX_A, TX_B, RX_B = 'tx_a', 'rx_a', 'tx_b', 'rx_b'
INTENDED = {TX_A: RX_A, TX_B: RX_B}
TX_ROLES = (TX_A, TX_B)
RX_ROLES = (RX_A, RX_B)
MASK = (1 << 40) - 1
TICKS_PER_US = 63897.6
START_US = 12000
PERIOD_US = 16000
END_US = START_US + PACKETS_PER_RATE * PERIOD_US + 10000
MAX_OFFSET_US = 3000
MAX_CLOCK_SKEW = 200e-6
TX_TOLERANCE_TICKS = 512


def elapsed(tick, reference):
    return (tick - reference) & MASK


def read_timestamps(log, token):
    references = None
    stamps = {}
    for line in log.decode('ascii').splitlines():
        tag, *fields = line.split(',')
        if tag not in ('REUSE_REF', 'REUSE_TS'):
            continue
        wire_token, first, second = map(int, fields)
        if wire_token != token or not 0 <= second <= MASK:
            raise ValueError('Unexpected timing record')
        if tag == 'REUSE_REF':
            if references is not None or not 0 <= first <= MASK:
                raise ValueError('Duplicate or invalid sync reference')
            references = (first, second)
        else:
            if first in stamps or not 0 <= first < PACKETS_PER_RATE:
                raise ValueError('Duplicate or invalid TX sequence')
            stamps[first] = second
    if references is None or len(stamps) != PACKETS_PER_RATE:
        raise ValueError('Missing sync markers or packet TX timestamps')
    return references, stamps


def packet_timing(log_a, token_a, log_b, token_b, requested_offset_us, rate):
    (start_a, end_a), stamps_a = read_timestamps(log_a, token_a)
    (start_b, end_b), stamps_b = read_timestamps(log_b, token_b)
    span_a, span_b = elapsed(end_a, start_a), elapsed(end_b, start_b)
    if abs(span_a - round(END_US * TICKS_PER_US)) > TX_TOLERANCE_TICKS:
        raise ValueError('Leader end marker was outside its scheduled time')
    if not span_b or abs(span_b / span_a - 1) > MAX_CLOCK_SKEW:
        raise ValueError('Follower sync marks do not match the leader burst')
    clock_ratio = span_a / span_b
    result = []
    # 128 preamble symbols + 8-symbol SFD, standard PHR, and one FEC block
    # for 14 payload bytes plus the 2-byte FCS. Both TXs use the same PHY.
    airtime_us = 136 * 1.01763 + 21.538 + (16 * 8 + 48) * (
        1.02564 if rate == 850 else 0.128205
    )
    for seq in range(PACKETS_PER_RATE):
        a_elapsed = elapsed(stamps_a[seq], start_a)
        b_elapsed = elapsed(stamps_b[seq], start_b)
        scheduled_us = START_US + seq * PERIOD_US
        if (abs(a_elapsed - round(scheduled_us * TICKS_PER_US)) > TX_TOLERANCE_TICKS
                or abs(b_elapsed - round((scheduled_us + requested_offset_us) *
                                         TICKS_PER_US)) > TX_TOLERANCE_TICKS):
            raise ValueError(f'TX timestamp outside the scheduled slot at packet {seq}')
        # Correct relative clock drift between marks. The residual includes
        # sync propagation delay from A to B and timestamp/calibration error.
        offset_us = (b_elapsed * clock_ratio - a_elapsed) / TICKS_PER_US
        result.append(dict(
            sequence=seq, tx_a_timestamp_dtu=stamps_a[seq], tx_b_timestamp_dtu=stamps_b[seq],
            tx_offset_us=offset_us, tx_overlap_est_us=max(0.0, airtime_us - abs(offset_us)),
        ))
    return result


def feed_report(capture, logical_role, data):
    for line in data.decode('ascii').splitlines():
        tag, *fields = line.strip().split(',')
        if tag in REPORTS:
            capture.add(logical_role, tag, fields)


class SpatialReuse(BleBoards):
    """Coordinate two TXs and two RXs over independent BLE connections."""

    async def _report(self, role, token):
        status = await self.wait(role, token, DONE, 9)
        return await self.download(role, status)

    async def _wait_all(self, participants, state, seconds):
        results = await asyncio.gather(*(self.wait(role, token, state, seconds)
                                         for role, token in participants.items()),
                                       return_exceptions=True)
        for role, result in zip(participants, results):
            if isinstance(result, Exception):
                raise RuntimeError(f'{role}: {result}')

    async def _trial(self, receivers, rate, powers, offset_us):
        # receivers maps each active transmitter to the receivers listening
        # to it. When only one TX is active both RXs can hear the same probes.
        senders = tuple(receivers)
        scheduled = len(senders) == 2
        tokens = {tx: new_token() for tx in senders}
        if scheduled:
            while (tokens[TX_A] & 0xffff) == (tokens[TX_B] & 0xffff):
                tokens[TX_B] = new_token()
        captures = {
            (tx, rx): Capture(tokens[tx], (1,), rate, powers[tx], allow_foreign_frames=scheduled)
            for tx in senders for rx in receivers[tx]
        }
        attempted_tx, attempted_rx = {}, {}
        logs = {}
        issue = ''
        try:
            if scheduled:
                attempted_tx.update(tokens)
                await self.command(TX_A, 'S', tokens[TX_A], rate, powers[TX_A])
                await self.command(TX_B, 'W', tokens[TX_B], rate, powers[TX_B],
                                   sync_token=tokens[TX_A], offset_us=offset_us)
                await self._wait_all(attempted_tx, ARMED, 3)
            for tx, rx in captures:
                attempted_rx[rx] = tokens[tx]
                await self.command(rx, 'A', tokens[tx], rate)
            await self._wait_all(attempted_rx, ARMED, 3)
            if scheduled:
                await self.command(TX_A, 'G', tokens[TX_A])
            else:
                tx = senders[0]
                attempted_tx[tx] = tokens[tx]
                await self.command(tx, 'T' if rate else 'R', tokens[tx], rate, powers[tx])
            await self._wait_all(attempted_tx, DONE, 5)
            for (_, rx), capture in captures.items():
                status = await self.status(rx)
                capture.tx_finished_before_close = True
                if status.token != capture.token or status.state != ARMED:
                    capture.early_rx.add(1)
        except Exception as error:
            issue = str(error)
        finally:
            closing = attempted_rx | (attempted_tx if scheduled and issue else {})
            results = await asyncio.gather(*(self.command(role, 'C', token)
                                             for role, token in closing.items()),
                                           return_exceptions=True)
            for role, result in zip(closing, results):
                if isinstance(result, Exception):
                    issue = issue or f'{role} close failed: {result}'

        participants = attempted_tx | attempted_rx
        results = await asyncio.gather(*(self._report(role, token)
                                         for role, token in participants.items()),
                                       return_exceptions=True)
        for role, result in zip(participants, results):
            if isinstance(result, Exception):
                issue = issue or f'{role} report failed: {result}'
            else:
                logs[role] = result

        for (tx, rx), capture in captures.items():
            try:
                if tx in logs:
                    feed_report(capture, 0, logs[tx])
                if rx in logs:
                    feed_report(capture, 1, logs[rx])
            except (ValueError, UnicodeError) as error:
                capture.issue = str(error)
            capture.issue = capture.issue or issue
        timing = []
        if scheduled and not issue:
            try:
                timing = packet_timing(logs[TX_A], tokens[TX_A], logs[TX_B], tokens[TX_B],
                                       offset_us, rate)
            except (ValueError, UnicodeError) as error:
                for capture in captures.values():
                    capture.issue = capture.issue or str(error)
        return captures, timing

    def trial(self, receivers, rate, powers, offset_us=0):
        return self.loop.run_until_complete(self._trial(receivers, rate, powers, offset_us))


def range_paths(boards, output):
    ranges = {}
    for tx in TX_ROLES:
        for rx in RX_ROLES:
            captures, _ = boards.trial({tx: (rx,)}, 0, {tx: 0})
            capture = captures[tx, rx]
            mm, samples, error = capture.ranges.get(1, (None, 0, None))
            ranges[f'{tx}/{rx}'] = dict(
                token=capture.token, distance_mm=mm if capture.range_valid(1) else None,
                range_samples=samples, range_error=error, transport_issue=capture.issue,
            )
            write_json(output / 'ranges.json', ranges)
            print(f"{tx} → {rx}: {mm if capture.range_valid(1) else 'unverified'} mm"
                  f" ({samples} ranges)", flush=True)
            if capture.issue:
                raise RuntimeError(capture.issue)
    return ranges


def parse_gain_pair(value, channel):
    gains = value.split(':')
    if len(gains) != 2:
        raise argparse.ArgumentTypeError('Use A_GAIN:B_GAIN, for example 0xFEFEFEFE:0x22222222')
    return {tx: power_word(gain, channel) for tx, gain in zip(TX_ROLES, gains)}


def run(args, addresses, powers_list):
    output = args.out
    output.mkdir(parents=True, exist_ok=False)
    write_json(output / 'session.json', dict(
        created_utc=utc_now(), addresses=addresses, channel=args.channel,
        rates=args.rates, gains=powers_list, offsets_us=args.offset_us,
        repeats=args.repeats, mode=args.mode, placement=args.placement,
    ))
    with ExitStack() as stack:
        boards = SpatialReuse(stack, output, addresses)
        ranges = {} if args.skip_range else range_paths(boards, output)
        labels = ('trial', 'condition', 'sender', 'receiver', 'requested_offset_us')
        burst_stream = stack.enter_context((output / 'bursts.csv').open('w', newline=''))
        packet_stream = stack.enter_context((output / 'packets.csv').open('w', newline=''))
        timing_stream = stack.enter_context((output / 'timing.csv').open('w', newline=''))
        bursts = csv.DictWriter(burst_stream, fieldnames=(*labels, *BURST_FIELDS))
        packets = csv.DictWriter(packet_stream, fieldnames=(*labels, *PACKET_FIELDS))
        stamps = csv.DictWriter(timing_stream, fieldnames=(
            'trial', 'requested_offset_us', 'sequence', 'tx_a_timestamp_dtu',
            'tx_b_timestamp_dtu', 'tx_offset_us', 'tx_overlap_est_us',
        ))
        for writer in (bursts, packets, stamps):
            writer.writeheader()
        trial = 0
        for repeat in range(1, args.repeats + 1):
            for rate in args.rates:
                for powers in powers_list:
                    cases = []
                    if args.mode != 'scheduled':
                        cases.extend(('isolated', {tx: RX_ROLES}, None) for tx in TX_ROLES)
                    if args.mode != 'isolated':
                        cases.extend(('scheduled', {tx: (rx,) for tx, rx in INTENDED.items()}, offset)
                                     for offset in args.offset_us)
                    for condition, receivers, offset in cases:
                        trial += 1
                        captures, timing = boards.trial(receivers, rate, powers, offset or 0)
                        invalid = False
                        for (tx, rx), capture in captures.items():
                            info = dict(trial=trial, condition=condition, sender=tx,
                                        receiver=rx, requested_offset_us=offset)
                            geometry = {1: dict(source='hardware', transport='ble',
                                                position=1, pose=1, repeat=repeat, utc=utc_now(),
                                **{key: ranges.get(f'{tx}/{rx}', {}).get(key) for key in
                                   ('distance_mm', 'range_samples', 'range_error')})}
                            record = capture.export(geometry)
                            bursts.writerows(dict(**info, **row) for row in record['rows'])
                            packets.writerows(dict(**info, **row) for row in record['packets'])
                            row = record['rows'][0]
                            invalid |= row['status'] == 'invalid'
                            print(f"{trial} {condition} {tx} → {rx}: {row['received']}/{row['sent']}"
                                  f" RSSI {row['median_rssi_db']} ({row['status']})"
                                  f" {row['reason']}", flush=True)
                        stamps.writerows(dict(trial=trial, requested_offset_us=offset, **row)
                                         for row in timing)
                        for stream in (burst_stream, packet_stream, timing_stream):
                            stream.flush()
                        if invalid:
                            raise RuntimeError(f'Incomplete trial {trial}. Logs saved in {output}.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for role in (*TX_ROLES, *RX_ROLES):
        parser.add_argument('--' + role.replace('_', '-'), type=ble_address, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--placement', default='', help='Operator notes about position and yaw')
    parser.add_argument('--channel', type=int, choices=(5, 9), default=9,
                        help='Must match the channel built into all four images')
    parser.add_argument('--rates', nargs='+', type=int, choices=RATES, default=[6810])
    parser.add_argument('--gain', action='append', help='A_GAIN:B_GAIN. Repeat for each pair of gains.')
    parser.add_argument('--offset-us', action='append', type=int,
                        help='B start relative to A in microseconds, from -3000 to +3000. Repeat as needed.')
    parser.add_argument('--repeats', type=int, default=1)
    parser.add_argument('--mode', choices=('all', 'scheduled', 'isolated'), default='all')
    parser.add_argument('--skip-range', action='store_true', help='Skip DS-TWR, e.g. for a rotation in place')
    args = parser.parse_args()
    addresses = {role: getattr(args, role) for role in (*TX_ROLES, *RX_ROLES)}
    args.offset_us = args.offset_us or [0]
    if len(set(addresses.values())) != 4:
        parser.error('Supply four distinct board addresses')
    if args.repeats < 1 or any(abs(offset) > MAX_OFFSET_US for offset in args.offset_us):
        parser.error('Use positive repeats and offsets in [-3000, 3000]')
    try:
        powers = [parse_gain_pair(value, args.channel) for value in
                  (args.gain or ['0xFEFEFEFE:0xFEFEFEFE'])]
        run(args, addresses, powers)
    except (argparse.ArgumentTypeError, ImportError, ValueError, OSError, RuntimeError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
