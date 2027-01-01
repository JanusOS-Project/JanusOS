#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What it costs to open a page, in pages of the NAND: for the CTest qemu_page_reads.
#
#   page_reads.py --bridge EXE --program ELF --out DIR
#
# Reading the outlines of the Chinese pack from the flash takes over a second on the watch, so they
# are read once, in the background, after the start and after a change of the language. The script
# waits for that, then opens the launcher's surfaces, pages of Settings and those of the control
# center twice each, in English, then in Chinese on the same start. No opening may read an outline
# but the first of a page with characters of its own that no pack has, and no opening after that
# costs more of the flash than the page's own files do.
#
# Prints the pages of the NAND each opening read, then "page_reads: passed", or what went wrong;
# exits 0 or 1. The log is in --out.

import argparse
import importlib.util
import os
import re
import subprocess
import sys
import types

HERE = os.path.dirname(os.path.abspath(__file__))


def module(name, path):
    """A script of the tree's: run with -I, none is on the path."""
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


first_start = module('first_start', os.path.join(HERE, 'first_start.py'))
Fail, expect, tap = first_start.Fail, first_start.expect, first_start.tap
tap_icon = first_start.tap_icon

# A page's second opening, in pages of the NAND, at most: its own files and what little of the
# file system's index leads there. An outline read again would come on top, 2300 of them in Chinese
AGAIN = 170
WEIGHTS = 3
# The characters of a page that are in no pack, at most: the languages' own names
OWN = 20


def count(what):
    return f'x echo {what}\nuntil 3000 {what}\nx nand\nuntil 3000 nand: pages written\n' \
           'x gui staging\nuntil 15000 staging totals:\n'


def opening(name, how):
    return count(f'before {name}') + how + 'wait 1500\n' + count(f'after {name}')


def crown(taken):
    return f'x crown press\nuntil 3000 crown press: {taken} taken\nwait 900\n'


def back(name):
    return (tap(first_start.BACK)
            + f'until 3000 pm: close S:system/preferences/{name}.xml\nwait 700\n')


def tour(language, again):
    """Open every page once, from the watch face and back to it."""
    def page(name, how):
        return opening(f'{language} {name} {again}', how)

    script = page('launcher', 'x crown press\nuntil 3000 crown press: root taken\n')
    left = (0, 0)
    for name, at in first_start.SURFACES.items():
        script += page(name, tap_icon(at, left)) + crown('launched')
        left = at
    script += page('settings', tap_icon(first_start.SETTINGS, left))
    script += first_start.END
    script += page('health', tap(first_start.HEALTH)) + back('health')
    script += page('general', tap(first_start.GENERAL))
    for name, at in (('about', (205, 126)), ('datetime', (205, 220)), ('language', (205, 314))):
        script += page(name, tap(at)) + back(name)
    script += back('general') + crown('launched')
    script += page('center', 'x side press\nuntil 5000 control center opens\n')
    for name, at in first_start.CENTER.items():
        script += page(name, tap(at)) + crown(f'control_{name}')
    return script + 'x side press\nuntil 3000 control center closed\nwait 700\n' + crown('launcher')


def check(text):
    wrong = [line.strip() for line in text.splitlines()
             if any(w in line for w in first_start.WRONG)]
    parts = re.split(r'^(before|after|ahead) (\w+)(?: (\w+) (\d))?$', text, flags=re.M)
    seen, cost, before = {}, {}, 0
    for when, language, name, again, said in zip(*(parts[i::5] for i in range(1, 6))):
        nand = re.search(r'since the start (\d+) reads', said)
        read = re.search(r'outlines=(\d+) read, (\d+) for other text, (\d+) times ahead', said)
        expect(nand and read, f'{when} {language} {name}: nothing counted')
        now = tuple(map(int, (nand[1], read[1], read[2])))
        if when == 'ahead':
            if int(read[3]) <= before:
                wrong.append(f'{language}: nothing was read ahead')
            before = int(read[3])
            sets = re.findall(r'^ +\d+ +\S+/NotoSansSC\S+ .* \d+: *(\d+)\( *(\d+)\) ', said, re.M)
            if len(sets) != WEIGHTS:
                wrong.append(f'{language}: there are {sets}, not {WEIGHTS} weights')
            print(f'{language}: there before the first page, outlines and bytes: '
                  + ', '.join(f'{n} ({b})' for n, b in sets))
        elif when == 'before':
            seen[language, name, again] = now
        else:
            cost[language, name, again] = [b - a for a, b in
                                           zip(seen[language, name, again], now)]
    print(f'{"pages of the NAND":<20}{"en first":>10}{"again":>10}{"zh first":>10}{"again":>10}')
    for name in dict.fromkeys(name for _, name, _ in cost):
        row = [cost.get((language, name, again)) for language in ('en', 'zh') for again in '12']
        if None in row:
            wrong.append(f'{name} was not opened each time')
            continue
        print(f'{name:<20}' + ''.join(f'{pages:>10}' for pages, _, _ in row))
        for what, (pages, outlines, other) in zip(('en 1', 'en 2', 'zh 1', 'zh 2'), row):
            if other or outlines > (0 if what.endswith('2') else OWN):
                wrong.append(f'{name} {what}: {outlines} outlines read, {other} for other text')
            if what.endswith('2') and pages > AGAIN:
                wrong.append(f'{name} {what}: {pages} pages of the NAND, not {AGAIN} at most')
    if not cost:
        wrong.append('no page was opened')
    return wrong


def main():
    p = argparse.ArgumentParser()
    for name in ('bridge', 'program', 'out'):
        p.add_argument('--' + name, required=True)
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    a.language = 'both'
    a.flash = types.SimpleNamespace(path=os.path.join(a.out, 'flash.bin'))
    if os.path.exists(a.flash.path):
        os.remove(a.flash.path)
    script = 'wait 550\nx monitors hide\nwait 3000\n' + count('ahead en')
    script += tour('en', 1) + tour('en', 2)
    script += ('x dc call settings/locale_set language=zh\nuntil 3000 settings/locale_set: status=0\n'
               'wait 4000\n' + count('ahead zh'))
    script += tour('zh', 1) + tour('zh', 2) + first_start.DONE
    try:
        wrong = check(first_start.run(a, 'pages', script))
        for line in wrong:
            print(line)
        expect(not wrong, wrong[0] if wrong else '')
    except Fail as e:
        print(f'page_reads: FAILED: {e}')
        return 1
    except subprocess.TimeoutExpired as e:
        print(f'page_reads: FAILED: it did not end in {e.timeout:.0f} s')
        return 1
    print('page_reads: passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
