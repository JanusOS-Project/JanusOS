#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
#   check_prints.py ROOT
#
# Every line the firmware prints is a log line (Kconfig): this fails, naming each, if a C
# file of the firmware calls printf(), printk(), puts() or another of the C library's or
# Zephyr's prints. The answers of the simulator's commands are not log lines, and go through
# ports/sim/sim_cmd.h's sim_echo() and sim_echo_error(), the one file that prints. Code built for
# the host, not the firmware, prints as it likes: ports/host/, ports/mps2/bridge/ and the
# runners' *_bottom.c; and so do the tests' programs, under tests/, and the tools but nandput.

import os
import re
import sys

DIRS = ('apps', 'datacenter', 'drivers', 'gui', 'jbm', 'main', 'osal', 'ports', 'runtime',
        'sdk', 'services', 'wm', 'tools/nandput', 'tools/nandrestore')
EXEMPT = ('ports/host/', 'ports/mps2/bridge/', 'ports/sim/sim_cmd.h')
CALL = re.compile(r'(?<![\w.>])(printf|vprintf|printk|vprintk|puts|fputs|putchar|fprintf|'
                  r'vfprintf)\s*\(')


def code(src):
    """src with its comments and strings blanked, lines kept"""
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'',
                  lambda m: re.sub(r'[^\n]', ' ', m.group(0)), src, flags=re.S)


def main():
    root = sys.argv[1]
    found = []
    for d in DIRS:
        for dirpath, _, names in os.walk(os.path.join(root, d)):
            for name in sorted(names):
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, root)
                if (not name.endswith(('.c', '.h')) or rel.startswith(EXEMPT) or
                        name.endswith('_bottom.c')):
                    continue
                with open(path, encoding='utf-8') as f:
                    text = code(f.read())
                for m in CALL.finditer(text):
                    found.append(f'{rel}:{text.count(chr(10), 0, m.start()) + 1}: '
                                 f'{m.group(1)}() prints a line that is not a log line')
    for line in found:
        print(line, file=sys.stderr)
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
