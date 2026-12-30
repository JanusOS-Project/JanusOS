# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Check the offline performance parser with deterministic device output.

from pathlib import Path
import runpy
import unittest


reader = runpy.run_path(str(Path(__file__).with_name('cpu_cadence.py')))
measure = reader['measure']
budget = reader['budget']


class Cadence(unittest.TestCase):
    @staticmethod
    def fixture():
        lines = []
        for run in range(4):
            for step in range(12):
                key = f'{run} {step}'
                delay = 15000 if run in {1, 2} else 20000
                lines.extend([f'replay: scan {key} 0 {delay} 20000 0 0 0 0',
                              f'replay: sample {key} 3 20000 20100 50 2 1500 987',
                              f'replay: latency {key} 1 50100 24000000'])
        return '\n'.join(lines + ['replay: display complete, failures 0'])

    def test_split_crossover_order(self):
        rows = measure(self.fixture())
        self.assertEqual(len(rows), 16)
        self.assertEqual(rows[0][:5], ['software', 'launcher', 4, 50.0, 20000])
        self.assertEqual(rows[8], ['auto', 'launcher', 4, 57.14, 15000, 20000,
                                   20000, 20000, 2, 50100, 1500, 987, 4])

    def test_motion_only(self):
        # A redraw 980 ms after the launcher's motion, in both software rounds
        late = self.fixture()
        for key in ('0 1', '3 1'):
            late = late.replace(f'scan {key} 0 20000 20000 0 ', f'scan {key} 0 20000 20000 980000 ')
        self.assertEqual(measure(late)[0][:8],
                         ['software', 'launcher', 6, 2.94, 20000, 980000, 980000, 980000])
        ended = late + '\nreplay: motion 0 1 3 3\nreplay: motion 3 1 3 3'
        self.assertEqual(measure(ended), measure(self.fixture()))
        # Each window by its own record; the last scan's own redraw cuts nothing
        rows = measure(late + '\nreplay: motion 0 1 3 3\nreplay: motion 3 1 4 3')
        self.assertEqual(rows[0][:8], ['software', 'launcher', 5, 4.72, 20000, 980000, 980000,
                                       980000])
        # Accepted where no FPS is measured, and in the face picker's rounds
        rows = measure(ended + '\nreplay: motion 2 10 1 1\nreplay: motion 5 1 1 1')
        self.assertEqual(rows, measure(self.fixture()))
        self.assertEqual(len(budget('\n'.join(
            [f'replay: {kind} {n} {step} 1 2 3 4 5 6 7' for n in range(4) for step in range(12)
             for kind in ('prepare', 'compose', 'pipeline')] + [ended]))), 48)
        # 128 intervals can be the last ones of a longer window
        full = ' '.join(['20000'] * 6)
        long = '\n'.join([line for line in late.splitlines() if 'scan 0 1 ' not in line] +
                         [f'replay: scan 0 1 {i} {full}' for i in range(0, 126, 6)] +
                         ['replay: scan 0 1 126 20000 20000 0 0 0 0'])
        self.assertEqual(measure(long)[0][2], 131)
        for bad in (ended + '\nreplay: motion 0 1 3 3', late + '\nreplay: motion 0 1 3',
                    late + '\nreplay: motion 0 1 5 5', late + '\nreplay: motion 0 1 1 1',
                    late + '\nreplay: motion 0 1 0 0', long + '\nreplay: motion 0 1 3 3'):
            with self.assertRaises(ValueError):
                measure(bad)

    def test_single_redraw(self):
        text = self.fixture().replace('scan 3 10 ', 'skipped ')
        rows = measure(text)
        self.assertEqual(rows[6][1:10], ['power', 0, '', '', '', '', '', 2, 50100])
        with self.assertRaises(ValueError):
            measure(text.replace('latency 3 10 1', 'latency 3 10 0'))

    def test_budget(self):
        rows = [f'replay: {kind} {n} {step} 1 2 3 4 5 6 7'
                for n in range(4) for step in range(12)
                for kind in ('prepare', 'compose', 'pipeline')]
        text = '\n'.join(rows + [self.fixture()])
        result = budget(text)
        self.assertEqual(len(result), 48)
        self.assertEqual(result[18], ['auto', 1, 6, 'open', *list(range(1, 8)) * 3])
        for bad in (self.fixture(), text + '\n' + rows[2], text.replace('prepare 0 1 ', 'lost '),
                    text.replace('5 6 7', '5 -1 7'), text.replace('5 6 7', '5 6')):
            with self.assertRaises(ValueError):
                budget(bad)

    def test_incomplete_or_failed(self):
        data = self.fixture()
        for bad in (data[:-2], data + '\n' + data, data.replace('failures 0', 'failures 1'),
                    data.replace('scan 0 1 0 ', 'scan 0 1 6 '), data.replace('sample 0 1 ', 'lost '),
                    data.replace('scan 2 1 ', 'lost '), data.replace('latency 1 1 ', 'lost '),
                    data.replace('20000 0 0', '4294967295 0 0')):
            with self.assertRaises(ValueError):
                measure(bad)


if __name__ == '__main__':
    unittest.main()
