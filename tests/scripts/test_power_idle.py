# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Synthetic capture fixtures for the offline standby checker.

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class StandbyCapture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.top = Path(temp.name)
        self.config = """CONFIG_JANUS_POWER_STATS=y
CONFIG_JANUS_POWER_TRACE=y
CONFIG_JANUS_POWER_SAMPLE_COUNT=1024
CONFIG_JANUS_POWER_POLL_S=60
CONFIG_JANUS_POWER_MINUTE_POLL=y
CONFIG_JANUS_WDT_TIMEOUT_MS=8000
CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS=120000
CONFIG_JANUS_WDT_CHECK_MS=4000
CONFIG_SYS_CLOCK_TICKS_PER_SEC=1000
CONFIG_SF32LB52X_DEEP_SLEEP=y
"""
        self.a = self.summary(0)
        self.b = self.summary(482)
        self.b['samples'] = 481
        self.events = ''
        self.rows = []
        for i in range(481):
            s = self.summary(i + 1)
            self.rows.append([i, s['ms'], s['mv'], s['raw'], s['pct'], s['charge'],
                              s['quality'], s['dark_ms'], 0, s['idle_us'], s['idle_n'],
                              s['deep_us'], s['deep_n']])

    @staticmethod
    def summary(i):
        # Wrap the uptime and dark duration at different minutes.
        return dict(session=42, ms=(60000 * i - 110000) % (1 << 32), dark=1, blanks=2,
                    dark_ms=(60000 * i - 180000) % (1 << 32), expired=i, errors=0,
                    deep_us=i * 58500000, deep_n=i, idle_us=i * 1000000, idle_n=i, reads=i,
                    verified=i, corrupt=0, longest_us=59997000, clock_errors=0,
                    mv=4100 - i // 60, charge=0, quality=7, raw=92, pct=92, samples=i)

    def check(self, failure=None, *options, history=True, samples=481):
        def line(s):
            return ' '.join(f'{k}={v}' for k, v in s.items()) + '\n'
        (self.top / 'config').write_text(self.config)
        (self.top / 'start').write_text(line(self.a))
        csv = ''.join(','.join(map(str, row)) + '\n' for row in self.rows)
        (self.top / 'end').write_text(line(self.b) + 'samples\n' + csv + 'events\n' + self.events)
        duration = ['--history-seconds', '28800'] if history else []
        p = subprocess.run([sys.executable, '-I', Path(__file__).with_name('power_idle.py'),
                            'config', 'start', 'end', *duration, *options],
                           text=True, capture_output=True, cwd=self.top)
        if failure is None:
            self.assertEqual(p.returncode, 0, p.stderr)
            if history:
                self.assertIn(f'{samples} battery samples, 28800000 ms', p.stdout)
            if '--shallow' in options:
                self.assertIn('shallow waits', p.stdout)
                self.assertNotIn('verified waits', p.stdout)
        else:
            self.assertNotEqual(p.returncode, 0)
            self.assertIn(failure, p.stderr)
            self.assertNotIn('Traceback', p.stderr)

    def test_continuous(self):
        self.check()
        self.config = self.config.replace('120000', '0')
        self.check('supervisor deadline')

    def test_dark_period(self):
        # A reading every five minutes of the dark, in a build which allows it
        self.rows = [[i, *row[1:]] for i, row in enumerate(self.rows[::5])]
        self.b['samples'] = len(self.rows)
        self.config += 'CONFIG_JANUS_POWER_DARK_POLL_S=60\n'
        self.check('battery sample gap')
        self.config = self.config.replace('DARK_POLL_S=60', 'DARK_POLL_S=300')
        self.check(None, samples=len(self.rows))

    def test_supply_readback(self):
        self.config += 'CONFIG_SF32LB52X_RETAIN_D1=y\n'
        self.a.update(d1=0, d0=0)
        self.b.update(d1=2, d0=0)
        self.check()
        self.config += 'CONFIG_SF32LB52X_DVFS=y\nCONFIG_JANUS_CPU_GOVERNOR=y\n'
        self.check('no repeated calibrated D0 waits')
        self.b.update(d0=480)
        self.check()
        self.b.update(d1=3)
        self.check('inconsistent supply totals')
        self.b.pop('d0')
        self.check('missing D0 readback')

    def test_rate_after_reconnection(self):
        self.config += 'CONFIG_JANUS_IDLE_POLICY=y\nCONFIG_JANUS_CPU_FREQ=y\n'
        self.a.update(hz=240000000, changes=2, events=4)
        self.b.update(hz=240000000, changes=4, events=6, overhead_us=7440, peak_us=8500)
        option = ('--idle-hz', '48000000')
        self.check('no measurement', *option)
        self.events = '3,4294857295,hz,48000000\n'
        self.check('no measurement', *option)
        self.events += '4,4294867296,hz,48000000\n5,1000,hz,240000000\nvectors\n15,19\n'
        self.check(None, *option)
        self.events = '4,4294800000,hz,48000000\n'
        self.check('outside the measurement', *option)
        self.events = ''
        self.b['hz'] = 48000000
        self.check(None, *option)

    def test_shallow_clock(self):
        self.config = self.config.replace('CONFIG_SF32LB52X_DEEP_SLEEP=y', 'CONFIG_JANUS_CPU_FREQ=y')
        # A report can restore the fast clock before the second snapshot.
        self.a.update(hz=240000000, changes=2, events=4)
        self.b.update(hz=240000000, changes=4, events=6, deep_us=0, deep_n=0, verified=0)
        self.events = '4,4294867296,hz,48000000\n5,1000,hz,240000000\n'
        option = ('--idle-hz', '48000000')
        self.check(None, '--shallow', *option, history=False)
        self.check('deep sleep disabled', *option, history=False)
        self.check('requires deep sleep', '--shallow')
        self.b['clock_errors'] = 1
        self.check('transition missing or failed', '--shallow', *option, history=False)

    def test_shallow_fallback(self):
        # A connection may temporarily block retention on a deep-capable build.
        self.a.update(deep_n=self.b['deep_n'], deep_us=self.b['deep_us'],
                      verified=self.b['verified'])
        self.check(None, '--shallow', history=False)
        self.b['deep_n'] += 1
        self.check('unexpected retained wait', '--shallow', history=False)
        self.b['deep_n'] -= 1
        self.b['corrupt'] = 1
        self.check('unexpected PSRAM', '--shallow', history=False)
        self.b['corrupt'] = 0
        self.b['idle_n'] = self.a['idle_n']
        self.check('missing or implausible', '--shallow', history=False)

    def test_fixed_clock_policy(self):
        option = ('--deep', '--idle-hz', '48000000')
        self.b.update(hz=48000000, changes=3, overhead_us=0, peak_us=0)
        self.check('frequency control disabled', *option, history=False)
        self.config += 'CONFIG_JANUS_CPU_FREQ=y\n'
        self.check(None, *option, history=False)
        self.config += 'CONFIG_JANUS_IDLE_POLICY=y\n'
        self.check('invalid transition time', *option, history=False)
        self.b.update(overhead_us=7300, peak_us=8400, verified=0)
        self.check('PSRAM readback', *option, history=False)

    def test_bounds(self):
        self.b['longest_us'] = 60002001
        self.check('supervisor deadline')
        self.b['longest_us'] = 60002000
        self.check()

    def test_invalid_session(self):
        self.b['session'] += 1
        self.check('session changed')
        del self.b['session']
        self.check('missing power summary')
        self.b = self.summary(482)
        del self.b['errors']
        self.check('incomplete capture')

    def test_missing(self):
        del self.rows[23]
        self.check('sequence gap')

    def test_early_end(self):
        self.rows.pop()
        self.check('incomplete sample')

    def test_power(self):
        for quality in [0, 1, 3, 13, 15]:
            self.rows[5][6] = quality
            self.check('external power')

    def test_screen(self):
        self.rows[8][8] = 1
        self.check('display activity')

    def test_reversal(self):
        self.rows[6][-1] = 0
        self.check('counter reversed')

    def test_gap(self):
        self.rows[5][1] += 4000
        self.check('sample gap')

    def test_short(self):
        self.a['samples'] += 1
        self.a['ms'] = self.rows[0][1]
        self.a['dark_ms'] = self.rows[0][7]
        self.check('only 28740000 ms')


if __name__ == '__main__':
    unittest.main()
