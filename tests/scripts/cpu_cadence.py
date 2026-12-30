# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Summarize untethered launcher replays without depending on the transport.

import argparse
from collections import defaultdict
import csv
from pathlib import Path
import re
import sys


SCENES = {
    1: 'launcher', 2: 'zoom-in', 3: 'zoom-out', 6: 'open', 7: 'close',
    8: 'home', 10: 'power', 11: 'dismiss',
}


def percentile(values, percent):
    return sorted(values)[(len(values) * percent - 1) // 100]


def check(condition, reason):
    if not condition:
        raise ValueError(reason)


def motion_only(scans, ended):
    """Keep the intervals between the scans before the first redraw after the motion."""
    # The replay logs at most 128 intervals, the last ones of a longer window.
    check(len(scans) < 128, 'scan record may have lost the start of its motion')
    check(ended <= len(scans) + 1, 'motion ends beyond its scans')
    return scans[:max(ended - 1, 0)]


def measure(text):
    """Return independent software and automatic results for a complete run."""
    scans = defaultdict(list)
    ended = {}
    timings = {}
    samples = {}
    complete = 0
    for line in text.splitlines():
        if 'replay: ' not in line:
            continue
        body = line.split('replay: ', 1)[1].strip()
        if body == 'display complete, failures 0':
            complete += 1
        check('failures' not in body or body.endswith('failures 0'), body)
        check(not body.startswith('state '), body)
        if not re.match(r'^(scan|sample|latency|motion) ', body):
            continue
        kind, number, step, *fields = body.split()
        key = (int(number), int(step))
        if key[0] == 5:
            continue  # Face picker gesture prelude.
        check(0 <= key[0] < 4 and 0 <= key[1] < 12, body)
        values = [int(v) for v in fields]
        check(all(0 <= v < 2**32 for v in values), body)
        if kind == 'scan':
            check(len(values) == 7 and values[0] == len(scans[key]), body)
            for us in values[1:]:
                if us:
                    check(us < 5000000, 'implausible scan interval')
                    scans[key].append(us)
        elif kind == 'latency':
            check(key not in timings and len(values) == 3 and values[2], body)
            timings[key] = values
        elif kind == 'motion':
            # Scans and frames before the first redraw after the scene's motion. Older
            # captures have none and keep every interval.
            check(key not in ended and len(values) == 2, body)
            ended[key] = values[0]
        else:
            check(key not in samples and len(values) == 7, body)
            samples[key] = values
    check(complete == 1, 'expected one complete replay with zero failures')
    check(len(samples) == len(timings) == 48, 'missing sample or latency record')
    rows = []
    for policy, rounds in [('software', (0, 3)), ('auto', (1, 2))]:
        for step, name in SCENES.items():
            keys = [(n, step) for n in rounds]
            inputs = [timings[k][1] for k in keys if timings[k][0]]
            if step in (10, 11):
                # This overlay opens and closes with a single redraw. An
                # incidental second tick does not constitute an animation.
                check(all(samples[k][0] for k in keys) and len(inputs) == len(keys),
                      f'missing display or input for {name} in {policy}')
                cadence = [0, '', '', '', '', '']
            else:
                kept = [motion_only(scans[k], ended[k]) if k in ended else scans[k]
                        for k in keys]
                check(all(kept), f'missing scans for {name} in {policy}')
                gaps = [v for intervals in kept for v in intervals]
                cadence = [len(gaps), round(len(gaps) * 1e6 / sum(gaps), 2),
                           *(percentile(gaps, p) for p in (50, 95, 99)), max(gaps)]
            rows.append([policy, name, *cadence,
                         len(inputs), max(inputs, default=''),
                         max(samples[k][5] for k in keys), min(samples[k][6] for k in keys),
                         sum(samples[k][4] for k in keys)])
    return rows


STAGES = {
    'pipeline': ['renders', 'render_us', 'wait_us', 'scans', 'te_wait_us', 'bus_us',
                 'scale_us'],
    'compose': ['compose_us', 'device_us', 'copy_us', 'fence_us', 'bands_us', 'snapshot_us',
                'defer_us'],
    'prepare': ['io_us', 'worker_us', 'xml_us', 'create_us', 'layout_us', 'dispatch_us',
                'worst_slip_us'],
}


def budget(text):
    """Return raw per-window times. Nested and concurrent work must not be summed."""
    measure(text)
    records = {}
    for line in text.splitlines():
        if 'replay: ' not in line:
            continue
        fields = line.split('replay: ', 1)[1].split()
        if not fields or fields[0] not in STAGES:
            continue
        kind = fields[0]
        check(len(fields) == 3 + len(STAGES[kind]), line)
        number, step, *times = map(int, fields[1:])
        if number == 5:
            continue
        key = (number, step, kind)
        check(0 <= number < 4 and 0 <= step < 12, line)
        check(key not in records and all(0 <= n < 2**32 for n in times), line)
        records[key] = times
    check(len(records) == 48 * len(STAGES), 'missing stage totals')
    names = {0: 'initial', 4: 'interrupt', 5: 'return', 9: 'hold', **SCENES}
    return [['auto' if n in (1, 2) else 'software', n, step, names[step],
             *(v for kind in STAGES for v in records[n, step, kind])]
            for n in range(4) for step in range(12)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    parser.add_argument('--budget', action='store_true', help='print raw stage totals')
    args = parser.parse_args()
    out = csv.writer(sys.stdout, lineterminator='\n')
    if args.budget:
        out.writerow(['capture', 'policy', 'round', 'step', 'scene',
                      *(field for fields in STAGES.values() for field in fields)])
    else:
        out.writerow(['capture', 'policy', 'scene', 'intervals', 'fps', 'p50_us', 'p95_us',
                      'p99_us', 'max_us', 'input_windows', 'input_worst_us', 'heap_used_max',
                      'lv_free_min', 'epic_jobs'])
    for path in args.logs:
        try:
            result = (budget if args.budget else measure)(path.read_text())
        except (OSError, ValueError) as exc:
            parser.error(f'{path}: {exc}')
        for row in result:
            out.writerow([path.name, *row])


if __name__ == '__main__':
    main()
