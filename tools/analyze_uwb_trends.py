#!/usr/bin/env python3
"""Summarize verified one-way UWB bursts and plot PRR and receiver RSSI."""

import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path
from statistics import median


AXES = {
    'distance': ('distance_mm', 'Distance by DS-TWR (m)'),
    'angle': ('yaw_deg', 'Receiver yaw (degrees)'),
    'power': ('tx_power_hex', 'TX gain register word'),
}
CONDITION = ('source', 'role', 'rate_kbps', 'position', 'pose', 'distance_mm', 'yaw_deg', 'tx_power_hex')


def read_csv(path):
    with path.open(newline='') as handle:
        return list(csv.DictReader(handle))


def grouped_metrics(rows, packets):
    """Keep PRR denominators and decoded-packet RSSI populations separate."""
    packet_groups = defaultdict(list)
    for packet in packets:
        packet_groups[(packet['token'], packet['role'], packet['rate_kbps'])].append(float(packet['rssi_db']))
    groups = defaultdict(list)
    for row in rows:
        groups[tuple(row[field] for field in CONDITION)].append(row)
    summaries = []
    for key, attempts in groups.items():
        valid = [row for row in attempts if row['status'] == 'ok']
        sent = sum(int(row['sent']) for row in valid)
        received = sum(int(row['received']) for row in valid)
        signal = [sample for row in valid for sample in packet_groups[
            (row['token'], row['role'], row['rate_kbps'])]]
        summaries.append(dict(
            zip(CONDITION, key), valid_bursts=len(valid), invalid_bursts=len(attempts) - len(valid),
            sent=sent, received=received, prr_pct=100 * received / sent if sent else None,
            rssi_samples=len(signal), median_rssi_db=median(signal) if signal else None,
        ))
    return summaries


def series_label(axis, row, role_yaws):
    details = [row['role']]
    # Identify a fixed reference yaw in the legend alongside the moving sweep.
    if axis != 'distance':
        details.append(f'{int(row["distance_mm"]) / 1000:g} m' if row['distance_mm'] else 'distance unmeasured')
    if axis != 'angle' or len(role_yaws[row['role']]) == 1:
        details.append(f'{float(row["yaw_deg"]):g}°' if row['yaw_deg'] else 'yaw unmeasured')
    if axis != 'power':
        details.append(row['tx_power_hex'])
    return ' / '.join(details)


def plot(directory, axis, summaries, bursts, moving_role):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt

    field, caption = AXES[axis]
    levels = sorted({row[field] for row in summaries}, key=lambda v: int(v, 16)) if axis == 'power' else []
    moving_yaw = {(row['position'], row['pose']): row['yaw_deg']
                  for row in summaries if row['role'] == moving_role}
    moving_distance = {
        row['position']: row['distance_mm'] for row in summaries if row['role'] == moving_role
    }
    role_yaws = defaultdict(set)
    for row in summaries:
        role_yaws[row['role']].add(row['yaw_deg'])

    def x(row):
        if axis == 'power':
            return levels.index(row[field])
        if axis == 'distance':
            return int(moving_distance.get(row['position'], row[field])) / 1000
        return float(moving_yaw.get((row['position'], row['pose']), row[field]))

    if moving_yaw and any(row['role'] != moving_role for row in summaries) and axis in ('distance', 'angle'):
        caption = 'Moving receiver ' + ('distance by DS-TWR (m)' if axis == 'distance' else 'yaw (degrees)')

    rates = sorted({int(row['rate_kbps']) for row in summaries})
    fig, panels = plt.subplots(2, len(rates), squeeze=False,
                               figsize=(7.6 * len(rates), 8), layout='constrained')
    if all(row['source'] == 'synthetic' for row in summaries):
        fig.suptitle('Synthetic test data')
    labels = sorted({series_label(axis, row, role_yaws) for row in summaries})
    colors = {label: plt.get_cmap('tab20')(index % 20) for index, label in enumerate(labels)}
    for column, rate in enumerate(rates):
        selected = [row for row in summaries if int(row['rate_kbps']) == rate]
        panels[0][column].set_title(f'{rate} kbps')
        for line, metric, name in [(0, 'prr_pct', 'Packet reception (%)'),
                                   (1, 'median_rssi_db', 'Median decoded-packet RSSI (dB)')]:
            panel = panels[line][column]
            for label in labels:
                points = sorted(
                    ((x(row), row[metric]) for row in selected
                     if series_label(axis, row, role_yaws) == label),
                    key=lambda item: item[0],
                )
                if not any(value is not None for _, value in points):
                    continue
                color = colors[label]
                # A missing measurement breaks the line; a verified zero PRR remains a point.
                panel.plot([pos for pos, _ in points],
                           [value if value is not None else float('nan') for _, value in points],
                           marker='o', color=color, label=label)
                individual = [(x(row), float(row[metric])) for row in bursts
                              if int(row['rate_kbps']) == rate and row['status'] == 'ok'
                              and row[metric] and series_label(axis, row, role_yaws) == label]
                if individual:
                    panel.scatter(*zip(*individual), s=13, color=color, alpha=0.35)
            panel.set(xlabel=caption, ylabel=name)
            panel.grid(alpha=0.25)
            if line == 0:
                panel.set_ylim(-3, 103)
            if axis == 'power':
                panel.set_xticks(range(len(levels)), levels, rotation=30)
            if panel.get_legend_handles_labels()[0]:
                panel.legend(fontsize='small')
    fig.savefig(directory / f'{axis}.png', dpi=160)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='directory containing bursts.csv and packets.csv')
    parser.add_argument('--out', type=Path, required=True, help='new analysis directory')
    parser.add_argument('--role', choices=['rx1', 'rx2'])
    parser.add_argument('--position', type=int)
    parser.add_argument('--yaw', type=float)
    parser.add_argument('--power', type=lambda value: int(value, 0))
    parser.add_argument('--axes', choices=AXES, nargs='+', default=list(AXES))
    args = parser.parse_args()
    try:
        rows = read_csv(args.capture / 'bursts.csv')
        packets = read_csv(args.capture / 'packets.csv')
        if args.role:
            rows = [row for row in rows if row['role'] == args.role]
        if args.position is not None:
            rows = [row for row in rows if int(row['position']) == args.position]
        if args.yaw is not None:
            rows = [row for row in rows if row['yaw_deg'] and float(row['yaw_deg']) == args.yaw]
        if args.power is not None:
            rows = [row for row in rows if int(row['tx_power_hex'], 16) == args.power]
        summaries = grouped_metrics(rows, packets)
        if not summaries:
            raise ValueError('No burst rows match the selected conditions')
        args.out.mkdir(parents=True, exist_ok=False)
        with (args.out / 'conditions.csv').open('x', newline='') as handle:
            writer = csv.DictWriter(handle, fieldnames=list(summaries[0]))
            writer.writeheader()
            writer.writerows(summaries)
        session = args.capture / 'session.json'
        moving = json.loads(session.read_text())['config'].get('moving_receiver', 1) if session.is_file() else 1
        for axis in args.axes:
            field, _ = AXES[axis]
            positioned = [row for row in summaries if row[field]]
            if positioned:
                plot(args.out, axis, positioned, [row for row in rows if row[field]], f'rx{moving}')
            else:
                print(f'Skipped {axis} plot because this capture has no measured values for that axis.')
    except (ImportError, OSError, ValueError, KeyError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
