#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: verify.py --program jbm|janusos [--version VERSION] [--out DIR] [--webota DIR]
#                  [--jbm DIR --janus DIR PROGRAM@TAG...]
#
# Whether what package.py made of a program in DIR/<program>/dist may be given out, against the
# firmware build.py left in DIR/firmware, out/release by default. It stops, exit status 1, with
# every reason found, unless
#   - dist/ has the program's files of variants.json and no others, and each has its sum in
#     SHA256SUMS;
#   - the browser tools' code (read.mjs) reads each package back as the kind, the version and the
#     model it is to be, its images, byte for byte, those that were built;
#   - with --webota, a checkout of Janus-WebOTA, the library of the page people install from reads
#     them as the same. It is kept apart from the browser tools, so neither speaks for the other;
#   - each image fits the partition it goes into, by the build's devicetree;
#   - each configuration is one to give out: of the board of the watch its package is for, and a
#     JanusOS that says so itself; no shell, no bench supply, no option for tests in any, of the
#     plain ones nothing that records or measures, every JBM loads a program into RAM, and the
#     JanusOS made to be loaded there is one, and nothing else is (rules());
#   - each program knows that watch: a JBM that does not installs nothing on it;
#   - the symbols are those of the programs in the packages, and NOTICE names every part;
#   - about.json says what the packages are: their program and version, the day of their commit, the
#     watches, every one of variants.json with all that the install page takes, the JBM that a
#     JanusOS needs, and what changes.json has of the number.
#
# With --jbm and --janus, which go with --webota, build directories of both for QEMU, it then installs each of JanusOS's
# packages through JBM in QEMU, and starts a JanusOS built for QEMU installed the same way
# (install.py, which says what that shows and what it does not). A watch has the other program from
# another release, so it does that with those too, as prepare.py names them and partner.py builds
# them. It stops without the one a release cannot do without: for JanusOS the JBM it needs at least,
# for JBM the last JanusOS and the JBM that installed it.

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tarfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import install
import partner
import release
from release import Stop

# Never in anything given out: a command line over Bluetooth, and a bench supply taken for a
# charger; an echo in place of the companion, and the resource editor; and the measuring of each
# frame, which slows what it measures (docs/architecture/performance.md)
NEVER = ('SHELL', 'JANUS_SHELL', 'JANUS_BENCH_SUPPLY', 'JANUS_COMPANION_ECHO',
         'JANUS_RESOURCE_EDITOR', 'JANUS_GUI_PROFILE', 'JANUS_EPIC_BENCHMARK',
         'JANUS_PULSE_RECORD')
# An option for tests, wherever the word stands in its name
TEST = re.compile(r'(^|_)Z?TEST(S|ING)?(_|$)')
# Not in the plain ones: what records or measures
PLAIN = ('JANUS_POWER_STATS', 'JANUS_POWER_TRACE', 'JANUS_POWER_MONITOR',
         'JANUS_USAGE', 'JANUS_USAGE_SAVE', 'JANUS_TRACE_REPORT', 'THREAD_ANALYZER')
# In no JBM and in no program for RAM, though on by default: it erases a part of a flash that has no
# backup yet
NO_WRITE_NOT = ('FLASH_NAND_BBM_MAKE_TABLE',)
# What makes each the firmware its name says
NEEDS = {
    'janus': {'JANUS_COMPANION': 'y'},
    'janus-trace': {'JANUS_COMPANION': 'y', 'JANUS_USAGE': 'y', 'JANUS_USAGE_SAVE': 'y'},
    'janus-ram': {'JANUS_COMPANION': 'y', release.RAM_IMAGE: 'y'},
    'jbm': {'JANUS_SCREEN_TOUCH': 'y', 'JBM_RAM_LOAD': 'y'},
    'jbm-debug': {'JANUS_SCREEN_TOUCH': 'y', 'JBM_RAM_LOAD': 'y', 'THREAD_ANALYZER': 'y'},
}
OFF = ('n', '0', '0x0', '""')


def config(text):
    """The options of a .config that are set, without CONFIG_."""
    return dict(re.findall(r'^CONFIG_(\w+)=(.*)$', text, re.M))


def rules(firmware, model, c):
    """What is wrong with a configuration to be given out as this firmware for this model."""
    on = {k: v for k, v in c.items() if v not in OFF}
    wrong = ['CONFIG_%s=%s' % (k, on[k]) for k in sorted(on) if k in NEVER or TEST.search(k)]
    if not firmware['variant']:
        wrong += ['CONFIG_%s=%s, in no plain release' % (k, on[k]) for k in PLAIN if k in on]
    if firmware['app'] == 'jbm' or release.for_ram(firmware):
        wrong += ['CONFIG_%s=%s, in no JBM and no program for RAM' % (k, on[k])
                  for k in NO_WRITE_NOT if k in on]
    # What is installed keeps what it learns on the flash
    if release.RAM_IMAGE in on and not release.for_ram(firmware):
        wrong.append('CONFIG_%s=%s, only in the program for RAM' % (release.RAM_IMAGE,
                                                                   on[release.RAM_IMAGE]))
    needs = dict(NEEDS[firmware['name']])
    needs['BOARD_TARGET'] = '"%s"' % model['board']
    # What it tells the web page and a phone that the watch is
    if firmware['app'] == 'main':
        needs['JANUS_MODEL'] = '"%s"' % model['name']
    needs['JANUS_VARIANT' if firmware['app'] == 'main' else 'JBM_VARIANT'] = \
        '"%s"' % firmware['variant']
    wrong += ['CONFIG_%s is %s, not %s' % (k, c.get(k, 'not set'), v)
              for k, v in needs.items() if c.get(k) != v]
    return wrong


def knows(model, data):
    """Whether a program, its bytes, has the key of a model in it: a JanusOS that of the one it is
    for (CONFIG_JANUS_MODEL), a JBM those of all it can tell (jbm/watch/model.c)."""
    return model['name'].encode() + b'\0' in data


def sums(dist, want):
    """What is wrong with dist's files, want the names it is to have, and with their sums."""
    have, wrong, listed = set(os.listdir(dist)), [], {}
    want = set(want) | {release.SUMS}
    wrong += ['%s is missing' % n for n in sorted(want - have)]
    wrong += ['%s is none of the release\'s files' % n for n in sorted(have - want)]
    if release.SUMS in have:
        with open(os.path.join(dist, release.SUMS), encoding='utf-8') as f:
            for line in f:
                m = re.fullmatch(r'([0-9a-f]{64})  ([\w.+-]+)\n', line)
                if not m:
                    wrong.append('%s: not a line of it: %r' % (release.SUMS, line))
                else:
                    listed[m.group(2)] = m.group(1)
        wrong += ['%s is not in %s' % (n, release.SUMS)
                  for n in sorted(have - {release.SUMS} - set(listed))]
        for n in sorted(set(listed) & have):
            if release.sha256(os.path.join(dist, n)) != listed[n]:
                wrong.append('%s is not the file %s has the sum of' % (n, release.SUMS))
    return wrong


def read(paths, webota=None):
    """What the browser tools make of the packages, or the library in a checkout of Janus-WebOTA."""
    lib = []
    if webota is not None:
        lib = ['--lib', os.path.join(webota, 'lib')]
        if not os.path.isdir(lib[1]):
            raise Stop('there is no library of the page in %s' % webota)
    r = subprocess.run(['node', os.path.join(release.HERE, 'read.mjs'), *lib, *paths],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise Stop(('the page that is out does not read a package: ' if lib else
                    'a package does not read: ') + r.stderr.strip())
    return json.loads(r.stdout)


def package(k, got, b, version):
    """What is wrong with one package: k its row, got what the page reads, b its build.json."""
    f, m, wrong = k['firmware'], k['model'], []
    want = {'kind': k['kind'], 'model': m['name'],
            'program': 'janus' if f['app'] == 'main' else 'jbm',
            'version': release.with_variant(version, f['variant'])}
    for key, v in want.items():
        if got[key] != v:
            wrong.append('its %s reads as %s, not %s' % (key, got[key], v))
    images = {'sys.img' if i['sys'] else 'zephyr.bin': i for i in got['images']}
    if set(images) != ({'zephyr.bin', 'sys.img'} if k['kind'] == 'janus' else {'zephyr.bin'}):
        wrong.append('it has the images %s' % ', '.join(sorted(images)))
    for name, i in images.items():
        if i['sha256'] != b['sha256'].get(name):
            wrong.append('its %s is not the one built' % name)
        if i['why']:
            wrong.append('its program: ' + i['why'])
        # JBM's slot is smaller than the one of the watch's own firmware -install goes into first,
        # and the room of a program in RAM is that of its slot (boot/place.h)
        slot = b['slots']['sys' if i['sys'] else 'code']
        if i['length'] > slot:
            wrong.append('its %s of %d bytes does not fit its partition of %d'
                         % (name, i['length'], slot))
    return wrong


def symbols(path, program, version, builds):
    """What is wrong with the symbols archive, against each build's sums."""
    want = {}
    for (m, f), b in builds.items():
        for n in ('zephyr.elf', 'zephyr.map', 'config'):
            want['symbols-%s/%s/%s/%s' % (release.tag_of(program, version), m, f, n)] = \
                b['sha256'][n]
    wrong = []
    with tarfile.open(path, 'r:xz') as t:
        for i in t:
            if i.isfile() and i.name in want:
                h = hashlib.sha256(t.extractfile(i).read()).hexdigest()
                if h != want.pop(i.name):
                    wrong.append('%s is not the one built' % i.name)
    return wrong + ['%s is missing' % n for n in sorted(want)]


def about(path, t, program, version, builds, packages):
    """What is wrong with what the release says of itself, against the packages as the page reads
    them and the time of the commit they were built of."""
    kinds = {}
    for p in packages:
        if p['version'] == version:
            kinds.setdefault(p['model'], set()).add(p['kind'])
    page = release.PROGRAMS[program]['page']
    wrong = ['%s lacks the %s that the install page takes' % (m['name'], ' and the '.join(
        sorted(page - kinds.get(m['name'], set())))) for m in t['models']
        if not kinds.get(m['name'], set()) >= page]
    want = release.about(t, program, version, max(b['time'] for b in builds.values()),
                         sorted(m['name'] for m in t['models']))
    try:
        with open(path, encoding='utf-8') as f:
            got = dict(json.load(f))
        got['watches'] = sorted(got.get('watches') or [])
    except (ValueError, TypeError) as e:
        return wrong + ['%s does not read: %s' % (release.ABOUT, e)]
    return wrong + [
        '%s: its %s is %s, not %s' % (release.ABOUT, key, json.dumps(got.get(key)),
                                      json.dumps(want.get(key)))
        for key in sorted(set(want) | set(got)) if got.get(key) != want.get(key)]


def verify(out, program, version=None, t=None, say=print, webota=None):
    """Everything that needs no QEMU; the packages of JanusOS and what they were made of."""
    t = release.only(t or release.table(), program)
    dist = os.path.join(out, program, 'dist')
    if not os.path.isdir(dist):
        raise Stop('nothing packaged: there is no %s' % dist)
    builds = release.all_built(out, t)
    if version is None:
        version = next(iter(builds.values()))['version'].split('+')[0]
    packages = release.packages(t, version)
    others = [release.symbols_name(program, version), release.NOTICE, release.ABOUT]
    wrong = sums(dist, [k['file'] for k in packages] + others)
    if any('is missing' in w for w in wrong):
        raise Stop('not to be given out:\n  - ' + '\n  - '.join(wrong))
    for m in t['models']:
        for f in t['firmware']:
            d = release.firmware_dir(out, m, f)
            with open(os.path.join(d, 'config'), encoding='utf-8') as c:
                found = rules(f, m, config(c.read()))
            with open(os.path.join(d, 'zephyr.bin'), 'rb') as z:
                if not knows(m, z.read()):
                    found.append('the program does not know this watch')
            wrong += ['%s for %s: %s' % (f['name'], m['name'], w) for w in found]
    paths = [os.path.join(dist, k['file']) for k in packages]
    have = read(paths)
    page = read(paths, webota) if webota is not None else []
    for by, read_as in (('', have), ('to the page that is out, ', page)):
        for k, got in zip(packages, read_as):
            b = builds[k['model']['name'], k['firmware']['name']]
            wrong += ['%s: %s%s' % (k['file'], by, w) for w in package(k, got, b, version)]
    wrong += symbols(os.path.join(dist, others[0]), program, version, builds)
    wrong += about(os.path.join(dist, release.ABOUT), t, program, version, builds, have)
    with open(os.path.join(dist, release.NOTICE), encoding='utf-8') as f:
        text = f.read()
    with open(os.path.join(release.HERE, 'notices.json'), encoding='utf-8') as f:
        wrong += ['%s does not name %s' % (release.NOTICE, n['name'])
                  for n in json.load(f) if n['name'] not in text]
    if wrong:
        raise Stop('not to be given out:\n  - ' + '\n  - '.join(wrong))
    say('%d packages of %s %s: each what it is to be, %s read by the page that is out'
        % (len(packages), program, version, 'not' if webota is None else 'also'), flush=True)
    return [(os.path.join(dist, k['file']),
             release.firmware_dir(out, k['model'], k['firmware']))
            for k in packages if k['kind'] == 'janus']


def partners(program, names, t):
    """Stop if a release of program is to be tried without what it has to work with."""
    have = {partner.parse(n)[:2] for n in names}
    if program == 'jbm':
        missing = [p for p in ('janusos', 'jbm') if p not in {p for p, _ in have}]
    else:
        # This commit's own JBM is tried in any case
        n = release.needs_jbm(t)
        missing = [] if ('jbm', n) in have or n == release.number('jbm') else ['jbm ' + n]
    if missing:
        raise Stop('a release of %s is to be tried with a released %s: see what prepare.py names, '
                   'and partner.py' % (program, ' and '.join(missing)))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--program', required=True, choices=release.PROGRAMS)
    p.add_argument('--version')
    p.add_argument('--out', default=release.OUT)
    p.add_argument('--webota')
    p.add_argument('--jbm')
    p.add_argument('--janus')
    p.add_argument('partners', nargs='*', metavar='PROGRAM@TAG')
    a = p.parse_args()
    if (a.jbm is None) != (a.janus is None) or a.partners and not a.jbm:
        p.error('--jbm, --janus and what was released go together')
    if a.jbm and a.webota is None:
        p.error('a release is to be read by the page that is out too: --webota, a checkout of the '
                'commit that deployed.py names')
    out = os.path.abspath(a.out)
    if a.jbm:
        partners(a.program, a.partners, release.table())
    given = verify(out, a.program, a.version, webota=a.webota)
    if a.jbm:
        logs = os.path.join(out, 'install', a.program)
        os.makedirs(logs, exist_ok=True)
        released = {n: partner.opened(out, n, os.path.join(logs, 'partners')) for n in a.partners}
        install.with_partners(a.program, a.jbm, a.janus, given, released, logs)


if __name__ == '__main__':
    release.main(main)
