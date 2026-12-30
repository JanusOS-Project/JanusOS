#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: package.py [--version VERSION] [--out DIR]
#
# Makes what is given out from the firmware build.py left in DIR/firmware, all of variants.json,
# in DIR/dist, out/release by default:
#
#   janus-<model>-v<version>[-trace].zip             JanusOS with its /sys, which JBM installs
#   janus-<model>-v<version>-ram.zip                 JanusOS for JBM to load into RAM
#   jbm-<model>-v<version>[-debug]-install.zip       JBM as the watch's own firmware takes it
#   jbm-<model>-v<version>[-debug]-update.zip        JBM as the JBM on the watch takes it
#   jbm-<model>-v<version>-ram.zip                   JBM for the JBM on the watch to load into RAM
#   symbols-v<version>.tar.xz                        each program's ELF, map and configuration
#   NOTICE                                           whose work is in them, with the licenses
#   release.json                                     what the release is and what is new in it, for
#                                                    the install page (janus-webota)
#   SHA256SUMS                                       the sums of all of these
#
# and beside it, in DIR/notes.md, the text of the release's page: what is new (changes.json), where
# it is installed from, and which file is for which watch.
# All the firmware is of one commit and one version, --version's if that is given, or it stops.
# The packages are signed with the keys of $SIFLI02_KEYS (keys.py). The same firmware gives the
# same files again, byte for byte.

import argparse
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from release import ROOT, Stop

NOTICES = os.path.join(release.HERE, 'notices.json')
MKPKG = os.path.join(ROOT, 'tools', 'webota', 'mkpkg.mjs')


def notice(version, commit, used, notices, root=ROOT):
    """The text of NOTICE; used are the places under third_party/ the builds compile from."""
    known = {n['path'] for n in notices if 'path' in n}
    missing = sorted(set(used) - known)
    if missing:
        raise Stop('tools/release/notices.json says nothing of %s' % ', '.join(missing))
    texts, parts = [], []
    for n in notices:
        at = []
        for path in n['text']:
            try:
                with open(os.path.join(root, path), encoding='utf-8') as f:
                    text = f.read().strip('\n')
            except OSError as e:
                raise Stop('the license of %s: %s' % (n['name'], e))
            if text not in texts:
                texts.append(text)
            at.append(str(texts.index(text) + 1))
        parts.append('%s\n  %s.\n  %s\n  Copyright: %s\n  License: %s (text %s)\n' % (
            n['name'], n['what'], n['source'], '; '.join(n['copyright']), n['license'],
            ', '.join(at)))
    head = '''JanusOS and Janus Boot Manager %s

Copyright (c) 2026 Troy Mitchell
License: GPL-3.0-only (LICENSE in their repository, and text %d below)

Their source is their repository at commit %s: with
manifest/west.yml, which has the version of each outside repository, and zephyr/patches, the
changes made to them. The programs hold work of others, under the licenses named here, whose texts
follow.
''' % (version, len(texts) + 1, commit or 'unknown')
    with open(os.path.join(root, 'LICENSE'), encoding='utf-8') as f:
        own = f.read().strip('\n')
    if own in texts:
        head = head.replace('text %d below' % (len(texts) + 1),
                            'text %d below' % (texts.index(own) + 1))
    else:
        texts.append(own)
    rule = '=' * 80
    return '\n'.join([head, *parts] + ['%s\nText %d\n%s\n\n%s\n' % (rule, i + 1, rule, t)
                                       for i, t in enumerate(texts)])


def symbols(path, members, when):
    """A .tar.xz of members, (name, file) each, that depends on nothing but them and when."""
    with tarfile.open(path, 'w:xz', format=tarfile.PAX_FORMAT, preset=6) as t:
        for name, file in sorted(members):
            with open(file, 'rb') as f:
                data = f.read()
            i = tarfile.TarInfo(name)
            i.size, i.mtime, i.mode = len(data), when, 0o644
            t.addfile(i, io.BytesIO(data))


def watches(t):
    """The models with a package of each kind the install page takes, of the plain firmware."""
    kinds = {m['name']: set() for m in t['models']}
    for k in release.packages(t, ''):
        if not k['firmware']['variant']:
            kinds[k['model']['name']].add(k['kind'])
    return [name for name, have in kinds.items() if have >= release.PAGE_KINDS]


def notes(t, plain, archive):
    """The release's page, in Markdown."""
    have = {(p['model']['name'], p['firmware']['name'], p['image']): p['file']
            for p in release.packages(t, plain)}
    new = release.changes(release.number_in(plain))
    out = []
    for language, title in (('en', "What's new"), ('zh', '更新内容')):
        out += ['### ' + title, '', *('- ' + line for line in new[language]), '']
    out += ['### Install', '',
            'Install or update with the page at %s, in Chrome or Edge. It brings the files itself, '
            'and has a new release within a day.' % (release.page(t) or '(%s)' % t['page']), '',
            'To have the files yourself, take those of your watch:', '']
    for m in t['models']:
        n = m['name']
        out += ['#### ' + m['title'], '', '| To | File |', '| --- | --- |',
                '| Install JBM on a watch with its own firmware | `%s` |' % have[n, 'jbm', 'hcpu'],
                '| Update the JBM on the watch | `%s` |' % have[n, 'jbm', 'jbm'],
                '| Install or update JanusOS, from JBM | `%s` |' % have[n, 'janus', 'hcpu'], '']
    out += ['The files with `trace` are JanusOS that keeps a diary of what the watch did with its '
            'battery. Those with `debug` are a JBM that logs more. Those with `ram` are for '
            'developers: JBM loads them into RAM and starts them there, and they write nothing by '
            'themselves. None of them is needed to use the watch.', '',
            '`%s` holds the programs\' symbols, `%s` the licenses and `%s` the sums: '
            '`sha256sum --check --ignore-missing %s`.'
            % (archive, release.NOTICE, release.SUMS, release.SUMS), '']
    return '\n'.join(out)


def write_sums(dist):
    names = sorted(n for n in os.listdir(dist) if n != release.SUMS)
    with open(os.path.join(dist, release.SUMS), 'w', encoding='utf-8') as f:
        for n in names:
            f.write('%s  %s\n' % (release.sha256(os.path.join(dist, n)), n))
    return names


def make(out, want=None, t=None, say=print):
    """dist/ and notes.md in out, from the firmware there; the version."""
    t = t or release.table()
    builds = {(m['name'], f['name']): release.built(out, m, f)
              for m in t['models'] for f in t['firmware']}
    plain = {b['version'].split('+')[0] for b in builds.values()}
    commits = {b['commit'] for b in builds.values()}
    if len(plain) != 1 or len(commits) != 1:
        raise Stop('the firmware is of more than one version or commit: %s'
                   % ', '.join(sorted(plain | commits)))
    version, commit = plain.pop(), commits.pop()
    # The same of all, as they are of one commit
    when = max(b['time'] for b in builds.values())
    if want and want != version:
        raise Stop('the firmware is %s, not %s' % (version, want))
    if not when:
        raise Stop('the firmware does not know its commit, and %s needs its date: build it in a '
                   'clone' % release.ABOUT)
    if not os.environ.get('SIFLI02_KEYS'):
        raise Stop('no keys to sign with: SIFLI02_KEYS is not set (tools/release/keys.py)')

    dist = os.path.join(out, 'dist')
    shutil.rmtree(dist, ignore_errors=True)
    os.makedirs(dist)
    for k in release.packages(t, version):
        d = release.firmware_dir(out, k['model'], k['firmware'])
        args = ['node', MKPKG, '--' + k['image'], os.path.join(d, 'zephyr.bin'),
                '--model', k['model']['name'], '-o', os.path.join(dist, k['file'])]
        if k['kind'] == 'janus':
            args += ['--res', os.path.join(d, 'sys.img')]
        r = subprocess.run(args, capture_output=True, text=True)
        if r.returncode != 0:
            raise Stop('%s is not made: %s' % (k['file'], r.stderr.strip()))
    members = []
    for m in t['models']:
        for f in t['firmware']:
            d = release.firmware_dir(out, m, f)
            top = 'symbols-v%s/%s/%s/' % (version, m['name'], f['name'])
            members += [(top + n, os.path.join(d, n))
                        for n in ('zephyr.elf', 'zephyr.map', 'config', 'build.json')]
    name = release.symbols_name(version)
    symbols(os.path.join(dist, name), members, when)
    with open(NOTICES, encoding='utf-8') as f:
        notices = json.load(f)
    used = {u for b in builds.values() for u in b['third_party']}
    with open(os.path.join(dist, release.NOTICE), 'w', encoding='utf-8') as f:
        f.write(notice(version, commit, used, notices))
    with open(os.path.join(dist, release.ABOUT), 'w', encoding='utf-8') as f:
        json.dump(release.about(version, when, watches(t)), f, ensure_ascii=False, indent=2)
        f.write('\n')
    names = write_sums(dist)
    with open(os.path.join(out, 'notes.md'), 'w', encoding='utf-8') as f:
        f.write(notes(t, version, name))
    for n in names + [release.SUMS]:
        say('%10d  %s' % (os.path.getsize(os.path.join(dist, n)), n))
    return version


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--version')
    p.add_argument('--out', default=release.OUT)
    a = p.parse_args()
    make(os.path.abspath(a.out), a.version)


if __name__ == '__main__':
    release.main(main)
