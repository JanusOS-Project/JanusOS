# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Validate retained device logs before comparing accelerator backends.

import argparse
import csv
from pathlib import Path
import re


def check(condition, message):
    if not condition:
        raise ValueError(message)


def numbers(data, tag, width):
    rows = []
    for row in re.findall(rf'\b{tag} ([^\r\n]*)', data):
        values = list(map(int, row.split()))
        check(len(values) == width, f'malformed {tag} record')
        rows.append(values)
    return rows


def matrix_log(text, runtime=None):
    if runtime is not None:
        cycles = re.findall(r'epic_matrix: power runtime (\d+) cycle (\d+)\b', text)
        check(cycles == [(runtime, '1')], 'missing or wrong runtime PM cycle')
    cases = numbers(text, 'epic_matrix: case', 12)
    rows = numbers(text, 'epic_bench: row', 9)
    costs = numbers(text, 'epic_bench: cost', 7)
    identifiers = {base + n for base in (0, 100) for n in range(86)
                   if n not in (9, 67, 68, 69)} | set(range(200, 208))
    check(len(cases) == len(identifiers) and {r[0] for r in cases} == identifiers,
          'missing or duplicate device cases')
    check(len(rows) == len(costs) == 80 and text.count('epic_bench: complete') == 1,
          'incomplete performance run')
    check(text.count('epic_matrix: matrix samples 7012 guard 0 failures 0 checks 1') == 1,
          'missing device checks or write outside clip')
    check(text.count('epic_matrix: timeout -116 resumed 0') == 1,
          'interrupt loss or recovery was not verified')
    alphas = re.findall(r'epic_matrix: alpha (\d+) all 256 max ([01]) changed \d+ beyond 0\b',
                        text)
    check(len(alphas) == len({a for a, _ in alphas}) == 4, 'alpha coverage')
    check(len(re.findall('epic_matrix: stress 4096 worst [01] beyond 0', text)) == 1,
          'stress results')
    for n, (row, cost) in enumerate(zip(rows, costs)):
        check(row[0] == n % 4 and cost[0] == n, f'out of order at {n}')
        check(not cost[-1] and 0 <= cost[-2] <= 1, f'pixel mismatch at {n}')
        check(all(x > 0 for x in row[1:8]) and row[3] >= row[1] and row[7] >= row[6],
              f'invalid timing or pitch at {n}')
    for r in cases:
        check(not r[1] and not r[7] and r[2] > 0, f'bad job or guard at {r[0]}')
    return {
        'engine': ('op width height pitch sw_ns submit_ns hw_ns p95_ns changed group '
                   'sw_cpu_ns hw_cpu_ns cache_ns irq_ns peak guards',
                   [r + c for r, c in zip(rows, costs)]),
        'pixels': ('id status ns cpu_ns peak changed beyond1 guards polls lcd missing interior',
                   cases),
    }


def draw_log(text):
    rows = numbers(text, 'draw_test: sample', 9)
    keys = {(side, op, mode) for side in (24, 48, 80, 81, 128, 224)
            for op in range(21) for mode in range(3)}
    check(len(rows) == len(keys) and {tuple(r[:3]) for r in rows} == keys,
          'missing or duplicate draw cases')
    check(text.count('draw_test: complete 126 errors 0') == 1, 'draw tests did not pass')
    for side, op, mode, time, tiles, retries, peak, bad, guards in rows:
        check(time > 0 and not guards, f'timing or guard at {side}/{op}')
        check(mode or not (tiles or retries or peak), 'software must be the reference')
        check(mode != 1 or not bad, 'automatic policy exceeded pixel tolerance')
    return {'draw': ('side op mode us tiles retries peak beyond2 guards', rows)}


def points_log(text):
    points = numbers(text, 'epic_bench: point', 9)
    costs = numbers(text, 'epic_bench: work', 8)
    rates = [240000000, 144000000, 48000000, 24000000]
    keys = [(rate, op, side) for rate in rates for side in (1, 16, 48, 96, 160)
            for op in range(4)]
    check(len(points) == len(costs) == len(keys) and [tuple(r[:3]) for r in points] == keys,
          'incomplete or disordered clock matrix')
    check(text.count('epic_bench: points complete result 0 restore 0 hz 240000000') == 1,
          'failed operating point or restore')
    for p, c in zip(points, costs):
        check(all(v > 0 for v in p[3:]) and p[3] <= p[4] <= p[5] and p[6] <= p[7] <= p[8],
              'invalid percentile ordering')
        check(c[0] % 4 == p[1] and c[5] <= 1 and c[6] == 0, 'operation or pixel failure')
    return {'points': ('hz op side sw50 sw95 sw99 hw50 hw95 hw99 group sw_cpu hw_cpu cache '
                       'irq peak guards changed', [p + c for p, c in zip(points, costs)])}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('matrix', type=Path)
    parser.add_argument('draw', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--points', type=Path, help='optional four-point watch capture')
    parser.add_argument('--runtime', choices=('0', '1'), help='require a PM reference check')
    args = parser.parse_args()
    try:
        reports = matrix_log(args.matrix.read_text(), args.runtime) | draw_log(args.draw.read_text())
        if args.points:
            reports.update(points_log(args.points.read_text()))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    args.output.mkdir(exist_ok=True, parents=True)
    for section, (header, rows) in reports.items():
        with (args.output / f'{section}.csv').open('w', newline='') as stream:
            writer = csv.writer(stream, lineterminator='\n')
            writer.writerow(header.split())
            writer.writerows(rows)
        print(f'{section} passed {len(rows)} records')


if __name__ == '__main__':
    main()
