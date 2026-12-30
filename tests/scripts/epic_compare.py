# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Pair validated measurements by workload, independent of log order.

"""Compare two device backends with the software control in each capture."""

import argparse
import csv
from pathlib import Path
import runpy
import statistics
import sys

scripts = Path(__file__).parent
reader = runpy.run_path(str(scripts / 'epic_report.py'))
cadence = runpy.run_path(str(scripts / 'cpu_cadence.py'))['measure']


def indices(report, keys):
    header, rows = report
    table = {}
    for row in rows:
        data = dict(zip(header.split(), row, strict=True))
        key = tuple(data[k] for k in keys)
        if key in table:
            raise ValueError(f'duplicate workload {key}')
        table[key] = data
    return table


def load(paths, runtime):
    matrix, draw, points, frames = (path.read_text() for path in paths)
    tables = reader['matrix_log'](matrix, runtime)
    tables.update(reader['draw_log'](draw))
    tables.update(reader['points_log'](points))
    tables['frames'] = ('policy scene intervals fps p50_us p95_us p99_us max_us '
                        'input_windows input_worst_us heap_used_max lv_free_min epic_jobs',
                        cadence(frames))
    return tables


def compare(old, new):
    # Compare each median with the same operation and dimensions. A ratio
    # of two pooled medians hides the cost of short or strided jobs.
    for name, keys, fields in [
        ('engine', 'op width height pitch', 'sw_ns hw_ns p95_ns sw_cpu_ns hw_cpu_ns cache_ns'),
        ('pixels', 'id', 'ns cpu_ns peak beyond1 missing interior'),
        ('points', 'hz op side', 'sw50 sw95 sw99 hw50 hw95 hw99 sw_cpu hw_cpu'),
        ('draw', 'side op mode', 'us tiles retries peak beyond2'),
        ('frames', 'policy scene', 'fps p50_us p95_us p99_us max_us input_worst_us '
         'heap_used_max lv_free_min epic_jobs'),
    ]:
        a, b = (indices(t[name], keys.split()) for t in (old, new))
        if not a or a.keys() != b.keys():
            raise ValueError(f'{name} workload mismatch')
        for key in sorted(a):
            for field in fields.split():
                x = a[key][field]
                y = b[key][field]
                if (x == '') != (y == ''):
                    raise ValueError(f'{name} inconsistent {field} at {key}')
                if x == '':
                    continue
                if name == 'pixels' and field in ('peak', 'beyond1', 'missing', 'interior'):
                    if y > x:
                        raise ValueError(f'{name} regression in {field} at {key}: {x} to {y}')
                ratio = round(y / x, 6) if x else ''
                yield [name, '/'.join(map(str, key)), field, x, y, ratio]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ('baseline', 'candidate'):
        parser.add_argument('--' + option, nargs=4, type=Path, required=True,
                            metavar=('MATRIX', 'DRAW', 'CLOCKS', 'REPLAY'))
    args = parser.parse_args()
    try:
        results = list(compare(load(args.baseline, None), load(args.candidate, '1')))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    out = csv.writer(sys.stdout, lineterminator='\n')
    out.writerow(['table', 'workload', 'metric', 'baseline', 'candidate', 'ratio'])
    out.writerows(results)
    for table, field in [('engine', 'hw_ns'), ('engine', 'hw_cpu_ns'),
                         ('points', 'hw50'), ('points', 'hw95'), ('points', 'hw99')]:
        ratios = [r[-1] for r in results if r[0] == table and r[2] == field]
        if any(r == '' for r in ratios):
            parser.error(f'{table} zero {field} in baseline')
        print(f'{table} {field} pairs {len(ratios)} median ratio {statistics.median(ratios):.4f}',
              file=sys.stderr)


if __name__ == '__main__':
    main()
