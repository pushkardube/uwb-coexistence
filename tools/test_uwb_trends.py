"""Exercise trend collection and analysis without connected boards."""

import csv
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from analyze_uwb_trends import grouped_metrics
from capture_files import write_json
from collect_uwb_trends import Capture, UsbBoards, capture_position, export_csv, POWERS


class ScriptedBoards(UsbBoards):
    def __init__(self, received=0, rx_end=0):
        self.received = received
        self.rx_end = rx_end
        self.queue = []
        self.commands = []
        self.token = self.rate = 0

    def send(self, role, command):
        self.commands.append((role, command))
        if command == b'c':
            self.queue.append((role, 'TREND_RX', (
                role, self.token, self.rate, self.received, 0, 0, 0, 40, 900, 35, self.rx_end,
            )))
            if self.received:
                self.queue.append((role, 'TREND_RSSI', (role, self.token, self.rate, 0, -70000, 200, 90, 2)))
            self.queue.append((role, 'TREND_END', (role, self.token)))
            return
        action, token, rate, power = command.decode().strip().split(',')
        token, rate, power = int(token, 16), int(rate), int(power, 16)
        if action == '!A':
            self.token, self.rate = token, rate
            self.queue.append((role, 'TREND_ARMED', (role, token - 1, rate)))
            self.queue.append((role, 'TREND_ARMED', (role, token, rate)))
        elif action == '!T':
            self.queue.append((0, 'TREND_TX', (token, rate, power, 100, 1)))
            self.queue.append((0, 'TREND_END', (0, token)))
        elif action == '!R':
            self.queue.append((0, 'TREND_RANGE', (token, 1, 1830, 5, 0)))
            self.queue.append((0, 'TREND_END', (0, token)))

    def pump(self, capture):
        if self.queue:
            capture.add(*self.queue.pop(0))


GEOMETRY = {1: dict(source='synthetic', position=1, pose=1, repeat=1, utc='sample',
                    distance_mm=1830, range_samples=5, range_error=0, yaw_deg=90)}


class TrendCaptureTest(unittest.TestCase):
    def test_zero_count_is_preserved_without_certifying_prr(self):
        boards = ScriptedBoards()
        with patch('collect_uwb_trends.sleep'):
            record = boards.exchange((1,), 850, POWERS[0], token=123).export(GEOMETRY)
        self.assertEqual([role for role, _ in boards.commands], [1, 0, 1])
        row, = record['rows']
        self.assertEqual(row['received'], 0)
        self.assertEqual(row['status'], 'unverified_zero')
        self.assertEqual(row['prr_pct'], '')
        self.assertEqual(row['median_rssi_db'], '')
        self.assertEqual(record['packets'], [])

    def test_timeout_or_no_polls_does_not_measure_zero(self):
        boards = ScriptedBoards(rx_end=2)
        with patch('collect_uwb_trends.sleep'):
            capture = boards.exchange((1,), 6810, POWERS[1], token=124)
        self.assertEqual(capture.export(GEOMETRY)['rows'][0]['prr_pct'], '')
        capture.rx[1] = (6810, 0, 0, 0, 0, 20, 0, 0, 0)
        self.assertEqual(capture.export(GEOMETRY)['rows'][0]['status'], 'invalid')
        capture.rx[1] = (6810, 0, 0, 0, 0, 20, 800, 0, 0)
        self.assertEqual(capture.export(GEOMETRY)['rows'][0]['status'], 'invalid')

    def test_range_and_csv_analysis(self):
        with patch('collect_uwb_trends.sleep'):
            capture = ScriptedBoards().exchange((1,), token=125)
            self.assertTrue(capture.range_valid(1))
            rx = ScriptedBoards(received=1).exchange((1,), 6810, POWERS[1], token=126)
        with TemporaryDirectory() as temporary:
            directory = Path(temporary)
            (directory / 'bursts').mkdir()
            write_json(directory / 'bursts' / '01.json', rx.export(GEOMETRY))
            export_csv(directory)
            with (directory / 'bursts.csv').open() as bursts, (directory / 'packets.csv').open() as packets:
                row, = grouped_metrics(list(csv.DictReader(bursts)), list(csv.DictReader(packets)))
        self.assertEqual(row['prr_pct'], 1)
        self.assertEqual(row['median_rssi_db'], -70)
        self.assertEqual(row['rssi_samples'], 1)

    def test_can_capture_with_unranged_fixed_reference(self):
        capture = Capture(127, (1, 2), 0, 0)
        capture.tx_finished_before_close = True
        capture.ended.update((1, 2))
        capture.ranges = {1: (0, 0, 2), 2: (414, 5, 0)}
        capture.rx[2] = (0, 0, 0, 0, 0, 20, 900, 3, 0)
        boards = SimpleNamespace(exchange=lambda receivers: capture)
        with TemporaryDirectory() as temporary, patch('builtins.input', return_value=''):
            directory = Path(temporary)
            (directory / 'ranges').mkdir()
            ranges = capture_position(boards, (1, 2), directory, 1, False, 2, True)
        self.assertEqual(ranges, {'1': ('', 0, 2), '2': (414, 5, 0)})

    def test_stale_report_and_wrong_role(self):
        capture = Capture(123, (1,), 850, POWERS[0])
        capture.add(1, 'TREND_ARMED', ['1', '987', '850'])
        self.assertFalse(capture.all_armed)
        with self.assertRaisesRegex(ValueError, 'Wrong firmware role'):
            capture.add(1, 'TREND_ARMED', ['2', '123', '850'])
