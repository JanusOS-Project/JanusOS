# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Reject incomplete device logs even when their final result was successful.

from pathlib import Path
import runpy
import unittest

module = runpy.run_path(str(Path(__file__).with_name('epic_report.py')))
matrix_log = module['matrix_log']
draw_log = module['draw_log']
comparison = runpy.run_path(str(Path(__file__).with_name('epic_compare.py')))


def engine():
    log = ['epic_matrix: matrix samples 7012 guard 0 failures 0 checks 1',
           'epic_matrix: timeout -116 resumed 0',
           'epic_matrix: stress 4096 worst 1 beyond 0']
    for mode in range(4):
        log.append(f'epic_matrix: alpha {mode} all 256 max 1 changed 100 beyond 0')
    for base in (0, 100, 200):
        for n in range(86 if base != 200 else 8):
            if n not in (9, 67, 68, 69):
                log.append(f'epic_matrix: case {base+n} 0 10 5 0 0 0 0 0 0 0 0')
    for i in range(80):
        side = 16 + i // 4
        log.append(f'epic_bench: row {i % 4} {side} {side} {side+1} 20 5 12 18 0')
        log.append(f'epic_bench: cost {i} 20 5 3 2 0 0')
    log.append('epic_bench: complete')
    return '\n'.join(log)


def drawing():
    log = [f'draw_test: sample {side} {op} {mode} 10 0 0 0 0 0'
           for side in (24, 48, 80, 81, 128, 224) for op in range(21) for mode in range(3)]
    log.append('draw_test: complete 126 errors 0')
    return '\n'.join(log)


class Report(unittest.TestCase):
    def test_complete(self):
        parsed = matrix_log(engine())
        self.assertEqual(len(parsed['engine'][1]), 80)
        self.assertEqual(len(parsed['pixels'][1]), 172)
        self.assertEqual(len(draw_log(drawing())['draw'][1]), 378)

    def test_matrix(self):
        for old, new in [('case 0 ', 'case 1 '), ('cost 0 ', 'cost 4 '), ('resumed 0', 'resumed 1'),
                         ('17 20 5', '14 20 5'), ('guard 0', 'guard 3'),
                         ('5 3 2 0 0', '5 3 2 0 2'), ('alpha 0 ', 'alpha 1 ')]:
            with self.subTest(field=old), self.assertRaises(ValueError):
                matrix_log(engine().replace(old, new, 1))

    def test_power(self):
        for expected in ('0', '1'):
            line = f'epic_matrix: power runtime {expected} cycle 1\n'
            matrix_log(line + engine(), expected)
            for prefix in ('', line * 2, line.replace('cycle 1', 'cycle 0')):
                with self.subTest(prefix=prefix), self.assertRaises(ValueError):
                    matrix_log(prefix + engine(), expected)
            with self.assertRaises(ValueError):
                matrix_log(line + engine(), str(1 - int(expected)))

    def test_points(self):
        log = []
        for hz in (240000000, 144000000, 48000000, 24000000):
            for side in (1, 16, 48, 96, 160):
                for op in range(4):
                    log.append(f'epic_bench: point {hz} {op} {side} 10 19 20 2 3 7')
                    log.append(f'epic_bench: work {op} 10 1 1 1 0 0 0')
        log.append('epic_bench: points complete result 0 restore 0 hz 240000000')
        text = '\n'.join(log)
        read = module['points_log']
        self.assertEqual(len(read(text)['points'][1]), 80)
        for old, new in [('24000000 ', '48000000 '), ('restore 0', 'restore -5'),
                         ('2 3 7', '5 3 7')]:
            with self.assertRaises(ValueError):
                read(text.replace(old, new, 1))

    def test_pairing(self):
        original = matrix_log(engine())
        modified = matrix_log(engine())
        new = modified['engine'][1]
        new[0][6] *= 2
        new.reverse()
        pair = comparison['compare']
        rows = pair(original, modified)
        first = [next(rows) for _ in range(6)]
        self.assertEqual(first[1], ['engine', '0/16/16/17', 'hw_ns', 12, 24, 2.0])
        new.pop()
        with self.assertRaisesRegex(ValueError, 'workload mismatch'):
            next(pair(original, modified))

    def test_missing_edges(self):
        original = matrix_log(engine())
        modified = matrix_log(engine())
        modified['pixels'][1][0][-2] = 1
        with self.assertRaisesRegex(ValueError, 'regression in missing'):
            list(comparison['compare'](original, modified))

    def test_draw(self):
        for old, new in [('sample 24', 'sample 48'), ('errors 0', 'errors 1'),
                         ('10 0 0 0 0 0', '10 0 0 0 0 1'),
                         ('1 10 0 0 0 0 0', '1 10 2 0 7 1 0')]:
            with self.subTest(field=old), self.assertRaises(ValueError):
                draw_log(drawing().replace(old, new, 1))


if __name__ == '__main__':
    unittest.main()
