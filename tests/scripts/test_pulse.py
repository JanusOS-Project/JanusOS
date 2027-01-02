# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The cases of tests/pulse/ on this computer, where a wrong access or an overflow is caught too, and
# one number over ten minutes says that the watch's processor answers the same. And that the cases
# notice what may never be: each fault is put into a copy of the module, which then has to fail.

from pathlib import Path
import os
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
MODULE = ROOT / 'services/health/pulse.c'
MAIN = '''#include "pulse_test.h"
#include <stdio.h>
int test_failures;
int main(void)
{
	test_pulse();
	printf("%d failure(s)\\n", test_failures);
	return test_failures != 0;
}
'''
# What is wrong, what it is put in place of, and cases that have to fail for it
FAULTS = [
    ('missing readings are zero',
     'memcpy(&past.light[SPAN - PULSE_HZ], s->light, sizeof(s->light));',
     'for (unsigned i = 0; i < PULSE_HZ; i++) past.light[SPAN - PULSE_HZ + i] = '
     's->light[i] == PULSE_MISSING ? 0 : s->light[i];',
     ['rest', 'missing']),
    ('movement is ignored',
     'uint32_t active = (uint32_t)((uint64_t)shakes * ONE / (shakes + QUIET * QUIET));',
     'uint32_t active = 0 * shakes;',
     ['steps alone', 'hidden']),
    ('harmonics are not told apart',
     'return first + second * counts / 1000;',
     'return first + 0 * second * counts;',
     ['harmonics']),
    ('a slower rhythm is not looked for',
     'return own != 0 ? p * (own * own * 512 / (own * own + slow * slow)) / 512 : 0;',
     'return p + 0 * own * slow;',
     ['breathing']),
    ('a rate is never let go',
     'if (past.unseen > HOLD || near == 0)',
     'if (near == 0)',
     ['gone']),
    ('a rate is never forgotten',
     'if (past.faint > MEMORY)',
     'if (false)',
     ['no pulse']),
    ('it is always as sure',
     'rate.confidence = confidence((uint32_t)((uint64_t)near * 100 / BELIEF));',
     'rate.confidence = 90 + 0 * confidence((uint32_t)((uint64_t)near * 100 / BELIEF));',
     ['confidence', 'no pulse']),
    ('beginning anew leaves what was believed',
     'belief[i] = usual(PULSE_BPM_MIN + i);',
     'belief[i] = belief[i] != 0 ? belief[i] : usual(PULSE_BPM_MIN + i);',
     ['faint', 'drifting']),
    ('the lamp is not followed',
     'follow_lamp(s->light);',
     '(void)follow_lamp;',
     ['loose']),
    ('a loud second counts as much as the others',
     'if (work.loud[i] > limit) {',
     'if (false) {',
     ['now and then']),
    ('a loud second is looked at for as long as the others',
     'if (still < SINCE || still == seconds)',
     'if (still <= SECONDS)',
     ['soon']),
    ('the first look counts as little as the later ones',
     '(past.first ? FIRST : 1)',
     '1',
     ['soon']),
    ('the drift of the light is taken for change',
     'change[i] -= sum / (int32_t)(2 * reach + 1);',
     'sum /= (int32_t)(2 * reach + 1);',
     ['drifting']),
    ('the rate is that of some seconds ago',
     'if (past.unseen == 0 && ',
     'if (past.unseen > HOLD && ',
     ['now']),
    ('a hand that moves is taken for the rate of now',
     'calm * 100U >= CALM * 256 * newer',
     'calm >= newer',
     ['now and then']),
    ('the noise of the sensor is taken for change',
     'noise = noise < of ? noise : (uint32_t)of;',
     'noise = 0 * (uint32_t)of;',
     ['faint']),
    ('all that is fast is taken for the noise of the sensor',
     'noise = noise < of ? noise : (uint32_t)of;',
     '(void)of;',
     ['gone']),
]


class Pulse(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.top = Path(temp.name)
        (self.top / 'main.c').write_text(MAIN)

    def cases(self, source, flags=()):
        """Runs them on a module, and gives how many checks failed in each"""
        (self.top / 'pulse.c').write_text(source)
        tool = self.top / 'pulse'
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-O2', '-Wall', '-Wextra',
                        *flags, '-I', ROOT / 'services', '-I', ROOT / 'tests/pulse', '-o', tool,
                        self.top / 'pulse.c', self.top / 'main.c', ROOT / 'tests/pulse/made.c',
                        ROOT / 'tests/pulse/cases.c', ROOT / 'tests/common/check.c'], check=True)
        done = subprocess.run([tool], stdout=subprocess.PIPE, text=True, timeout=120)
        got = {name: int(n) for name, n in
               re.findall(r'^([a-z ]+): (\d+) failure\(s\)$', done.stdout, re.M)}
        self.assertEqual(len(got), 29, done.stdout)
        self.assertEqual(done.returncode, 1 if sum(got.values()) else 0, done.stdout)
        return got, done.stdout

    def test_cases(self):
        got, said = self.cases(MODULE.read_text(), ['-fsanitize=address,undefined',
                                                       '-fno-sanitize-recover=all'])
        self.assertEqual(sum(got.values()), 0, said)

    def test_faults(self):
        source = MODULE.read_text()
        for name, right, wrong, noticed in FAULTS:
            with self.subTest(name):
                self.assertEqual(source.count(right), 1)
                got, _ = self.cases(source.replace(right, wrong))
                failed = [case for case, n in got.items() if n and case != 'same']
                print(f'{name}: {", ".join(failed)}')
                self.assertLessEqual(set(noticed), set(failed))


if __name__ == '__main__':
    unittest.main()
