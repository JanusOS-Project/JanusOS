#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Check power summaries and optional battery history from one RAM session.

import argparse
from pathlib import Path


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def read(path):
    lines = Path(path).read_text().splitlines()
    require(lines and lines[0].startswith('session='), f'{path}: missing power summary')
    fields = {}
    for item in lines[0].split():
        key, sep, value = item.partition('=')
        require(key and sep and key not in fields, f'{path}: invalid field {item}')
        if value.isascii() and value.isdecimal():
            fields[key] = int(value)
    return fields


def supervisor_period(config):
    normal = min(int(config['CONFIG_JANUS_WDT_CHECK_MS']),
                 int(config['CONFIG_JANUS_WDT_TIMEOUT_MS']) // 2)
    extended = int(config.get('CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS', 0)) // 2
    return max(normal, extended)


def delta(a, b, key):
    return (b[key] - a[key]) % (1 << 32)


def history(config, a, b, lines, seconds):
    """Use all new rows, with neither endpoint extrapolated to the host request."""
    require(config.get('CONFIG_JANUS_POWER_TRACE') == 'y', 'history disabled')
    require(0 < seconds < (1 << 32) // 1000, 'unsupported observation length')
    capacity = int(config['CONFIG_JANUS_POWER_SAMPLE_COUNT'])
    require(2 <= b['samples'] - a['samples'] <= capacity, 'missing or overwritten history')
    require(lines.count('samples') == 1 and lines.count('events') == 1,
            'missing or duplicate history markers')
    keys = 'seq ms mv raw pct charge quality dark_ms wakes idle_us idle_n deep_us deep_n'.split()
    rows = []
    for line in lines[lines.index('samples') + 1:lines.index('events')]:
        fields = line.split(',')
        require(len(fields) == len(keys) and all(v.isascii() and v.isdecimal() for v in fields),
                'malformed sample')
        row = dict(zip(keys, map(int, fields)))
        require(all(row[k] < (1 << (64 if k.endswith('_us') else 32)) for k in keys),
                'sample counter out of range')
        if row['seq'] < a['samples']:
            require(not rows, 'sequence went backwards')
            continue
        require(row['seq'] == a['samples'] + len(rows), 'sample sequence gap')
        rows.append(row)
    require(len(rows) == b['samples'] - a['samples'], 'incomplete sample history')
    spacing = int(config.get('CONFIG_JANUS_POWER_HISTORY_INTERVAL_S', 0))
    # A missed minute has a two-second backup. Include one second for
    # completion of a sensor conversion and the two clock quantizations.
    slack = 2 if config.get('CONFIG_JANUS_POWER_MINUTE_POLL') == 'y' else 0
    period = int(config.get('CONFIG_JANUS_POWER_DARK_POLL_S', config['CONFIG_JANUS_POWER_POLL_S']))
    maximum = (spacing + period + slack + 1) * 1000
    for row in [a, *rows, b]:
        require(row['quality'] == 7 and row['charge'] == 0 and row['mv'] > 0,
                'external power, unknown supply or invalid battery sample')
        require(0 <= row['pct'] <= 100 and 0 <= row['raw'] <= 100, 'bad percentage')
    first, last = rows[0], rows[-1]
    require(delta(a, first, 'ms') <= maximum and delta(last, b, 'ms') <= maximum,
            'uncovered measurement boundary')
    span = 0
    for left, right in zip(rows, rows[1:]):
        ms = delta(left, right, 'ms')
        require(0 < ms <= maximum, 'battery sample gap')
        require(ms == delta(left, right, 'dark_ms') and left['wakes'] == right['wakes'],
                'display activity in battery history')
        span += ms
    require(span == delta(first, last, 'ms') and
            delta(a, first, 'ms') + span + delta(last, b, 'ms') == delta(a, b, 'ms'),
            'ambiguous counter wrap')
    for left, right in zip([a, *rows], [*rows, b]):
        for key in ('idle_us', 'deep_us', 'idle_n', 'deep_n'):
            require(right[key] >= left[key], f'{key} counter reversed')
    deep = last['deep_us'] - first['deep_us']
    idle = last['idle_us'] - first['idle_us']
    waits = last['deep_n'] + last['idle_n'] - first['deep_n'] - first['idle_n']
    require(span >= seconds * 1000, f'only {span} ms of continuous battery samples')
    require(deep > 0 and span * 900 <= deep + idle <= span * 1010,
            'invalid battery window residency')
    return (f"{len(rows)} battery samples, {span} ms, {first['mv']} to {last['mv']} mV, "
            f"raw {first['raw']} to {last['raw']}%, indicated {first['pct']} to {last['pct']}%, "
            f"deep {deep * 0.1 / span:.3f}%, shallow idle {idle * 0.1 / span:.3f}%, "
            f"{waits * 1000 / span:.3f} waits/s")


def measured_rate(path, a, b, hz):
    # A BLE status request can restore the foreground rate before the
    # worker prepares the response. Check only events inside this run.
    if hz == b['hz']:
        return True
    lines = Path(path).read_text().splitlines()
    if lines.count('events') != 1 or b['changes'] <= a['changes']:
        return False
    found = False
    previous = None
    for line in lines[lines.index('events') + 1:]:
        if line == 'vectors':
            break
        seq, ms, kind, value = line.split(',')
        seq, ms, value = int(seq), int(ms), int(value)
        require(previous is None or seq == previous + 1, 'event sequence gap')
        previous = seq
        if a['events'] <= seq < b['events']:
            require(0 <= ms < 1 << 32 and delta(a, {'ms': ms}, 'ms') <= delta(a, b, 'ms'),
                    'event outside the measurement window')
            found |= kind == 'hz' and value == hz
    return found


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('config', help='Zephyr .config for the measured watch')
    parser.add_argument('start')
    parser.add_argument('end')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--deep', action='store_true',
                      help='require repeated retained waits and check their accounting')
    mode.add_argument('--shallow', action='store_true',
                      help='require shallow idle with no retained waits in this interval')
    parser.add_argument('--idle-hz', type=int,
                        help='require the measured dark CPU rate in Hz, with deep unless --shallow')
    parser.add_argument('--history-seconds', type=int,
                        help='check all new battery-only rows in the end dump and require deep sleep')
    args = parser.parse_args()
    if args.shallow and args.history_seconds is not None:
        parser.error('--history-seconds requires deep sleep')
    config = dict(line.split('=', 1) for line in Path(args.config).read_text().splitlines()
                  if line.startswith('CONFIG_') and '=' in line)
    require(config.get('CONFIG_JANUS_POWER_STATS') == 'y', 'enable power statistics')
    period = supervisor_period(config)
    a, b = read(args.start), read(args.end)
    require(a['session'] and a['session'] == b['session'], 'session changed during standby')
    elapsed = delta(a, b, 'ms')
    dark = delta(a, b, 'dark_ms')
    require(elapsed >= int(config['CONFIG_JANUS_WDT_TIMEOUT_MS']) * 2, 'interval too short')
    require(dark == elapsed and a['dark'] == b['dark'] == 1, 'display woke during standby')
    require(b['expired'] > a['expired'], 'no one-shot wake measured')
    require(b['errors'] == a['errors'], 'battery sampling failed')
    if args.idle_hz is not None:
        require(config.get('CONFIG_JANUS_CPU_FREQ') == 'y', 'CPU frequency control disabled')
        require(b['clock_errors'] == 0 and b['changes'] > 0, 'clock transition missing or failed')
        require(args.idle_hz > 0 and measured_rate(args.end, a, b, args.idle_hz),
                f"no measurement at {args.idle_hz} Hz, end rate {b['hz']} Hz")
        print(f"{args.idle_hz} Hz observed, end rate {b['hz']} Hz")
    if args.shallow:
        require(b['deep_n'] == a['deep_n'] and b['deep_us'] == a['deep_us'],
                'unexpected retained wait')
        require(b['verified'] == a['verified'] and b['corrupt'] == 0,
                'unexpected PSRAM result')
        idle = b['idle_us'] - a['idle_us']
        require(b['idle_n'] > a['idle_n'] and 0 < idle <= elapsed * 1010,
                'missing or implausible shallow idle')
        print(f"shallow waits {b['idle_n'] - a['idle_n']}, {idle * 0.1 / elapsed:.2f}% shallow idle")
    elif args.deep or args.idle_hz is not None or args.history_seconds is not None:
        require(config.get('CONFIG_SF32LB52X_DEEP_SLEEP') == 'y', 'deep sleep disabled')
        count = b['deep_n'] - a['deep_n']
        require(count >= 2, 'no repeated deep sleep measured')
        require(b['verified'] - a['verified'] == count and b['corrupt'] == 0,
                'PSRAM readback missing or corrupt')
        adaptive = (config.get('CONFIG_SF32LB52X_DVFS') == 'y' and
                    config.get('CONFIG_JANUS_CPU_GOVERNOR') == 'y')
        if adaptive or config.get('CONFIG_SF32LB52X_RETAIN_D1') == 'y':
            state = 'd0' if adaptive else 'd1'
            require(state in a and state in b, f'missing {state.upper()} readback')
            measured = b[state] - a[state]
            other = 'd1' if adaptive else 'd0'
            remaining = b.get(other, 0) - a.get(other, 0)
            require(2 <= measured <= count, f'no repeated calibrated {state.upper()} waits')
            require(0 <= remaining <= count - measured, 'inconsistent supply totals')
            print(f"{measured} verified {state.upper()} waits")
        deep = b['deep_us'] - a['deep_us']
        total = deep + b['idle_us'] - a['idle_us']
        # A quiet interval includes the two short diagnostic exchanges.
        # A stale counter at WFI exit can hide most of the standby time.
        require(deep > 0 and elapsed * 900 <= total <= elapsed * 1010,
                f"implausible standby accounting, {total} us over {elapsed} ms")
        if args.idle_hz is not None and config.get('CONFIG_JANUS_IDLE_POLICY') == 'y':
            require(0 < b['overhead_us'] <= b['peak_us'], 'invalid transition time')
            print(f"transition average {b['overhead_us']} us, peak {b['peak_us']} us")
        print(f"{count} verified waits, {deep * 0.1 / elapsed:.2f}% deep")
    # The supervisor always has a deadline. A lost scheduler opportunity
    # after timer wake can leave its thread ready while the CPU sleeps
    # until a much later deadline. Allow two ticks for clock quantization.
    hz = int(config['CONFIG_SYS_CLOCK_TICKS_PER_SEC'])
    tick_us = (1000000 + hz - 1) // hz
    require(0 < b['longest_us'] <= period * 1000 + 2 * tick_us,
            f"supervisor deadline missed, longest wait {b['longest_us']} us")
    if args.history_seconds is not None:
        require(a['reads'] < b['reads'], 'no new battery reading')
        require(a['clock_errors'] == b['clock_errors'] == 0, 'clock transition failed')
        require(a['blanks'] == b['blanks'], 'unexpected blank transition')
        print(history(config, a, b, Path(args.end).read_text().splitlines(),
                      args.history_seconds))
    print(f"session {b['session']}, {elapsed} ms dark, {b['expired'] - a['expired']} expiries")


if __name__ == '__main__':
    try:
        main()
    except (KeyError, ValueError, OSError) as error:
        raise SystemExit(f'incomplete capture or configuration: {error}') from error
