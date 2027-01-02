#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The first start after an install, as a user has it: for the CTests qemu_first_start_en and _zh.
#
#   first_start.py --bridge EXE --program ELF --tables DIR --out DIR --record OFF en|zh
#
# The flash is one that JBM has just put JanusOS on: slot A on trial, and no /user that is
# JanusOS's. With the watch face up the program confirms itself, then formats and mounts /user.
# From that line of the log on, and not from a time, the script opens each surface of the
# launcher, the last of them Settings with every page of it, each from the one it is on and back
# again, with the control center over each of them, its own pages over Settings, and the power
# menu over that. zh has the language changed first. Each page has to open, with nothing that
# could not be staged. In what is staged after each step (CONFIG_JANUS_PRELOAD_LEDGER) no font and
# no language pack may be there twice: what was loaded before the format is as good as it was, and
# there is no room for two of each.
#
# The settings changed on the new /user are there at the next start.
#
# Prints how much was staged, then "first_start: passed", or what went wrong; exits 0 or 1.
# The logs are in --out.

import argparse
import importlib.util
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SYSTEM = os.path.join(HERE, '..', '..', 'assets', 'system')
PAGES = os.path.join(SYSTEM, 'preferences')


def module(name, path):
    """A script of the tree's: run with -I, none is on the path."""
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


user_files = module('user_files', os.path.join(HERE, 'user_files.py'))
chain = user_files.chain
Fail, expect = chain.Fail, chain.expect

# Where the launcher has Settings, and the other surfaces, by their directories in assets/system and
# their names in the foreground: from the watch face's icon, in px
SETTINGS = (88, 0)
SURFACES = {'steps': (44, 76), 'breathe': (-44, 76), 'music': (-88, 0), 'heart': (-44, -76)}

# Settings' pages as a finger finds them: the page, where it taps the row, the pages it opens from
# there, and lines for the script before the tap. Without a phone Date & Time has the pages to set
# them by hand, and with one Phone has the page to forget it
ALONE = 'x dc set phone/link state=1 name=\nwait 300\n'
# The rows further down the root, with the list at its end
END = 'x crown 7\nwait 2600\n'
PAIRED = 'x dc set phone/link state=3 name=Pixel\nwait 300\n'
HEALTH, GENERAL = (205, 318), (205, 412)
ROWS = (('phone', (205, 126), (('forget', (205, 400), (), 'x crown 4\nwait 1500\n'),), PAIRED),
        ('quiet', (205, 220), (('quiet_for', (205, 132), (), ''), ('daytime', (205, 386), (), '')),
         ''),
        ('display', (205, 130), (('timeout', (205, 396), (), ''),), END),
        ('vibration', (205, 224), (), ''),
        ('health', HEALTH,
         (('sit', (205, 126), (('interval', (205, 274), (), ''), ('daytime', (205, 370), (), '')),
           ''),
          ('heart', (205, 220), (), '')), ''),
        ('general', GENERAL,
         (('about', (205, 126), (), ALONE),
          ('datetime', (205, 220), (('date', (205, 126), (), ''), ('time', (205, 220), (), '')),
           ''),
          ('language', (205, 314), (), '')), ''))
BACK = (60, 51)
# The control center, a directory of assets/system too, comes over any of them by the side key: its
# pages over the buttons, and where a finger taps for each
CENTER = {'quiet': (118, 136), 'brightness': (292, 364), 'light': (292, 250)}

READY = 'until 60000 boot: /user ready\n'
SAVED = (r'settings/display: brightness=30 ', r'settings/locale: language="?%s"? ')
READ = '''\
x dc get settings/display
until 15000 settings/display: brightness
x dc get settings/locale
until 15000 settings/locale: language
'''
SET = '''\
x dc call settings/display_set brightness=30
until 15000 settings/display_set: status=0
x dc call settings/locale_set language=%s
until 15000 settings/locale_set: status=0
x flush_user
until 15000 flush_user: written
wait 1000
'''
DONE = 'x echo bridge done\nuntil 15000 bridge done\n'
WRONG = ('ZEPHYR FATAL ERROR', 'recovery screen', 'did not come', 'cannot', 'preparation failed',
         'does not build', 'is in no face of', 'stopped answering', 'bridge: QEMU exited')


def tap(at):
    return 'p %d %d\nwait 60\nr\n' % at


def tap_icon(at, left=(0, 0)):
    """A tap on an icon of the launcher, which has the one of what was left last in the middle. One
    at the edge of the screen is drawn farther in."""
    return tap((205 + max(-166, min(166, at[0] - left[0])), 247 + at[1] - left[1]))


def shows(name, depth):
    """What "wm" says with that step's page, or the menu, on top."""
    # A page's own name may have a "_" too
    name, over = next(((name[:-len(end) - 1], end) for end in ('center', *CENTER)
                       if name.endswith('_' + end)), (name, ''))
    # The heart rate has a page in Settings too, and no surface has one below another
    front = name if name in SURFACES and int(depth) == 0 else 'preferences'
    over = ''.join([' power' if name == 'power' else '' if name in ('root', front) else ' app',
                    ' control' if over else '',
                    f' control_{over}' if over in CENTER else ''])
    return (rf'^layers: root launcher launched{over}\n(?:.*\n)*?foreground: {front}\n'
            rf'(?:.*\n)*?pm: depth {depth}$')


def look(name, depth):
    """What is on top after a step, and what is staged for it."""
    return (f'x echo step {name} {depth}\nuntil 3000 step {name} {depth}\n'
            'x wm\nuntil 3000 pm: depth\nx gui staging\nuntil 15000 staging totals:\n')


def center(name, depth):
    """The control center over that page, and back to it."""
    return ('x side press\nuntil 5000 control center opens\nwait 700\n'
            + look(name + '_center', depth)
            + 'x side press\nuntil 3000 control center closed\n')


def visit(rows, depth):
    """The script that opens each of the rows' pages, and those it opens from there, and goes back."""
    script = ''
    for name, at, inner, before in rows:
        script += (before + tap(at) + 'wait 1000\n' + look(name, depth) + center(name, depth)
                   + visit(inner, depth + 1))
        script += (tap(BACK) + f'until 3000 pm: close S:system/preferences/{name}.xml\n'
                   'wait 700\n')
    return script


def places(rows, depth):
    """The rows' pages, and those they open, each with how deep it is."""
    return [place for name, _, inner, _ in rows
            for place in ((name, depth), *places(inner, depth + 1))]


def names(rows):
    return [name for name, _ in places(rows, 1)]


def tour():
    """The launcher's surfaces, then Settings, all its pages, those of the control center and the
    power menu over it."""
    script = 'x monitors hide\nwait 100\nx crown press\nuntil 3000 crown press: root taken\nwait 500\n'
    left = (0, 0)
    for name, at in SURFACES.items():
        script += (tap_icon(at, left) + 'wait 1000\n' + look(name, 0) + center(name, 0)
                   + 'x crown press\nuntil 3000 crown press: launched taken\nwait 1000\n')
        left = at
    script += tap_icon(SETTINGS, left) + 'wait 1000\n' + look('root', 0) + visit(ROWS, 1)
    script += 'x side press\nuntil 5000 control center opens\nwait 700\n'
    for name, at in CENTER.items():
        script += (tap(at) + 'wait 1000\n' + look('root_' + name, 0)
                   + f'x crown press\nuntil 3000 crown press: control_{name} taken\nwait 800\n')
    return (script + 'x side press\nuntil 3000 control center closed\n'
            + 'x power_menu\nuntil 3000 power: menu open\nwait 700\n' + look('power', 0) + DONE)


def run(a, name, script):
    """One start with the bridge's script: what it printed."""
    path, log = (os.path.join(a.out, f'{a.language}-{name}{end}') for end in ('.bridge', '.log'))
    with open(path, 'w') as f:
        f.write(script)
    with open(log, 'w') as f:
        subprocess.run([a.bridge, '--no-reboot', '--script', path, '--flash', a.flash.path,
                        a.program],
                       stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT, timeout=240)
    with open(log, errors='replace') as f:
        text = f.read()
    print(f'{name}: {log}', flush=True)
    return text


def staged(text):
    """The fonts and language packs of one "gui staging", and the bytes in use then and at most."""
    files = re.findall(r'^ +\d+ +(\S+\.(?:ttf|txt)) +\d+ +\d+ +\d+ +\d+ ', text, re.M)
    used = re.search(r'^staging: used=(\d+) peak=(\d+) budget=(\d+) ', text, re.M)
    return files, tuple(map(int, used.groups())) if used else (0, 0, 0)


def check_tour(text):
    """Everything wrong with the first start: all of it is told, as one thing brings the others."""
    wrong = [line.strip() for line in text.splitlines() if any(w in line for w in WRONG)]
    steps = re.split(r'^step (\w+) (\d+)$', text, flags=re.M)
    seen, most, peak, budget = {}, (0, ''), 0, 0
    for name, depth, said in zip(steps[1::3], steps[2::3], steps[3::3]):
        files, (used, peak, budget) = staged(said)
        seen[name, int(depth)] = said
        if not re.search(shows(name, depth), said, re.M):
            wrong.append(f'{name} did not open')
        if not files:
            wrong.append(f'{name}: nothing is staged')
        for path in sorted({f for f in files if files.count(f) > 1}):
            wrong.append(f'{name}: {path} is there {files.count(path)} times')
        most = max(most, (used, name))
    under = (*((name, 0) for name in SURFACES), *places(ROWS, 1))
    for name, depth in (*under, *((f'{name}_center', depth) for name, depth in under), ('root', 0),
                        *((f'root_{name}', 0) for name in CENTER), ('power', 0)):
        if (name, depth) not in seen:
            wrong.append(f'{name} was not come to, {depth} deep')
    return wrong, f'{most[0]} of {budget} bytes staged with {most[1]}, {peak} at most'


def test(a):
    # A page that comes to Settings gets its row above
    pages = {name[:-len('.xml')] for name in os.listdir(PAGES)}
    expect(pages == {'root', *names(ROWS)}, f'the pages are {sorted(pages)}')
    # And one that comes to the launcher its place there
    surfaces = {entry.name for entry in os.scandir(SYSTEM) if entry.is_dir()}
    expect(surfaces == {'preferences', 'control', *SURFACES},
           f'the surfaces are {sorted(surfaces)}')
    center = {name[:-len('.xml')] for name in os.listdir(os.path.join(SYSTEM, 'control'))}
    expect(center == {'home', *CENTER}, f'the pages of the control center are {sorted(center)}')
    user_files.installed(a)
    saved = [what % a.language if '%' in what else what for what in SAVED]

    text = run(a, 'first', READY + SET % a.language + READ + tour())
    wrong, most = check_tour(text)
    for what in (r'boot: on trial, /user left alone', r'boot: confirmed slot A in',
                 r'svc_storage: /user formatted and mounted', *saved):
        if not re.search(what, text):
            wrong.append(f'not said: {what}')
    for line in wrong:
        print(f'{a.language}: {line}')
    expect(not wrong, wrong[0] if wrong else '')
    print(f'{a.language}: {most}')

    text = run(a, 'second', 'wait 1000\n' + READ + DONE)
    for what in (r'boot: confirmed, slot A\b', *saved):
        expect(re.search(what, text), f'at the second start, not said: {what}')
    for what in ('formatted', *WRONG):
        expect(what not in text, f'at the second start: {what}')


def main():
    p = argparse.ArgumentParser()
    for name in ('bridge', 'program', 'tables', 'out'):
        p.add_argument('--' + name, required=True)
    p.add_argument('--record', required=True, type=lambda s: int(s, 0))
    p.add_argument('language', choices=['en', 'zh'])
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    a.flash = chain.Flash(os.path.join(a.out, f'{a.language}.bin'), a.record)
    try:
        test(a)
    except Fail as e:
        print(f'first_start: FAILED: {e}')
        return 1
    except subprocess.TimeoutExpired as e:
        print(f'first_start: FAILED: a start did not end in {e.timeout:.0f} s')
        return 1
    print('first_start: passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
