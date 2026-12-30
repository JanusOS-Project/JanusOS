#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: partner.py [--out DIR] [--jobs N] PROGRAM@TAG...
#
# Builds programs that were released, for QEMU, for verify.py to try a new release of the other one
# with: jbm@v0.0.1 is the JBM of the tree that has the tag v0.0.1. prepare.py says which ones a
# release is tried with. The released packages themselves are linked for a watch, which QEMU is not.
#
# The tree of the tag is checked out in DIR/build/partners/<tag>, DIR out/release by default, and is
# built there in a west workspace of its own. Where it pins what this tree does (PINS), that has
# this workspace's third_party/, as hard links. Else its own tools/setup.sh fetches it, which needs
# the network and some minutes. The toolchain is this machine's.
#
# What install.py needs of a build is then in DIR/partners/<program>@<tag>.tar, one file as the
# workflows' artifacts keep no permissions: the bridge and the program; of a JBM the script of its
# own tree that installs with it, and the tables of a watch that it took over; of a JanusOS its /sys
# and the package made of them by its own tree's mkpkg.mjs, signed with the keys of $SIFLI02_KEYS
# (keys.py).

import argparse
import os
import shutil
import subprocess
import sys
import tarfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from build import run, tail
from prepare import git, must
from release import ROOT, Stop

BOARD = 'mps2/an521/cpu0/janus'
# What a west workspace is made of: the same files, the same workspace (.github/actions/setup)
PINS = ('manifest/west.yml', 'zephyr/patches.yml', 'zephyr/patches', 'tools/setup.sh')
# In seconds, before each further try of tools/setup.sh, which goes on from where it stopped
PAUSES = (10, 30, 60, 120)
# What a build's files are called in the archive
PACKAGE = 'janus-qemu.zip'
SCRIPT = 'install.bridge'
# tools/gen_ftab.py's, in the build directory of each JBM
TABLES = ('ftab_sim.bin', 'ftab_sim_backup.bin')


def parse(name):
    """The program, the number and the tag of a partner's name, jbm@v0.0.1."""
    program, _, tag = name.partition('@')
    number = tag[1:] if tag == release.JOINT else (release.release_of(tag) or (None, None))[1]
    if program not in release.PROGRAMS or not number or \
       tag != release.JOINT and release.release_of(tag)[0] != program:
        raise Stop('%s is no program and its release, as jbm@jbm-v0.0.2 and jbm@v0.0.1 are' % name)
    return program, number, tag


def archive(out, name):
    return os.path.join(out, 'partners', name + '.tar')


def link(src, dst):
    """A file in two places, or a copy of it where that cannot be."""
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def checkout(tag, tree, root=ROOT):
    """The tree of a tag, with git's own word for its version."""
    shutil.rmtree(tree, ignore_errors=True)
    must(root, 'clone', '-q', '--no-checkout', root, tree)
    must(tree, 'checkout', '-q', '--detach', 'refs/tags/' + tag)


def same_pins(tag, root=ROOT):
    return git(root, 'diff', '--quiet', 'refs/tags/' + tag, '--', *PINS)[0] == 0


def workspace(tag, tree, log, root=ROOT, pauses=PAUSES, say=print):
    """The environment to build the checked out tree in."""
    env = dict(os.environ, ZEPHYR_BASE=os.path.join(tree, 'third_party', 'zephyr'))
    for d in ('.west', 'third_party'):
        if not os.path.isdir(os.path.join(root, d)):
            raise Stop('there is no workspace here, no %s (tools/setup.sh)' % os.path.join(root, d))
    # In any case: west begins no workspace inside another, which the tree is in
    shutil.copytree(os.path.join(root, '.west'), os.path.join(tree, '.west'))
    if same_pins(tag, root):
        shutil.copytree(os.path.join(root, 'third_party'), os.path.join(tree, 'third_party'),
                        symlinks=True, copy_function=link)
        return env
    say('%s pins other sources than this tree: they are fetched' % tag, flush=True)
    fresh = {k: v for k, v in os.environ.items() if k not in ('ZEPHYR_BASE', 'VIRTUAL_ENV')}
    fresh.setdefault('WEST_UPDATE_OPTIONS', '--narrow -o=--depth=1')
    for pause in (*pauses, None):
        if run(['tools/setup.sh'], log, tree, fresh) == 0:
            break
        if pause is None:
            raise Stop('the workspace of %s is not to be had:\n%s' % (tag, tail(log)))
        time.sleep(pause)
    env['VIRTUAL_ENV'] = os.path.join(tree, '.venv')
    env['PATH'] = os.path.join(tree, '.venv', 'bin') + os.pathsep + env['PATH']
    return env


def build(name, tree, env, out, jobs, say=print):
    """One program of the tree, and its archive."""
    program, number, tag = parse(name)
    began = time.monotonic()
    d, log = os.path.join(tree, 'build', program), os.path.join(tree, 'build', program + '.log')
    if run(['west', 'build', '-o=-j%d' % jobs, '-b', BOARD, '-d', d,
            release.PROGRAMS[program]['app']], log, tree, env) != 0:
        raise Stop('%s does not build for QEMU:\n%s' % (name, tail(log)))
    with open(os.path.join(d, 'zephyr', 'zephyr.bin'), 'rb') as f:
        # Any commit but the release's own, or a changed tree, has more after the number
        if number.encode() + b'\0' not in f.read():
            raise Stop('%s does not call itself %s: it is not what was released' % (name, number))
    files = {'bridge/janus_bridge': None, 'zephyr/zephyr.elf': None}
    if program == 'jbm':
        files.update({SCRIPT: os.path.join(tree, 'tools', 'release', SCRIPT),
                      **dict.fromkeys(TABLES)})
    else:
        files.update({'zephyr/zephyr.bin': None, 'sys.img': None, PACKAGE: None})
        if run(['node', os.path.join('tools', 'webota', 'mkpkg.mjs'),
                '--hcpu', os.path.join(d, 'zephyr', 'zephyr.bin'),
                '--res', os.path.join(d, 'sys.img'), '-o', os.path.join(d, PACKAGE)],
               log, tree, env) != 0:
            raise Stop('%s: its package is not made:\n%s' % (name, tail(log)))
    os.makedirs(os.path.dirname(archive(out, name)), exist_ok=True)
    with tarfile.open(archive(out, name), 'w') as t:
        for inside, path in files.items():
            t.add(path or os.path.join(d, inside), inside)
    say('%s: built for QEMU at %s, %d s' % (name, must(tree, 'rev-parse', '--short=7', 'HEAD'),
                                          time.monotonic() - began), flush=True)


def opened(out, name, to):
    """Where a partner's files are, taken out of its archive to a directory of its name in to."""
    parse(name)
    if not os.path.exists(archive(out, name)):
        raise Stop('there is no %s to try it with: build it, tools/release/partner.py %s'
                   % (archive(out, name), name))
    d = os.path.join(to, name)
    shutil.rmtree(d, ignore_errors=True)
    with tarfile.open(archive(out, name)) as t:
        t.extractall(d, filter='data')
    return d


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--out', default=release.OUT)
    p.add_argument('--jobs', type=int, default=os.cpu_count())
    p.add_argument('names', nargs='+', metavar='PROGRAM@TAG')
    a = p.parse_args()
    out, trees = os.path.abspath(a.out), {}
    for name in a.names:
        trees.setdefault(parse(name)[2], []).append(name)
    if any(n.startswith('janusos@') for n in a.names) and not os.environ.get('SIFLI02_KEYS'):
        raise Stop('no keys to sign with: SIFLI02_KEYS is not set (tools/release/keys.py)')
    for tag, names in trees.items():
        tree = os.path.join(out, 'build', 'partners', tag)
        checkout(tag, tree)
        os.makedirs(os.path.join(tree, 'build'))
        began = time.monotonic()
        env = workspace(tag, tree, os.path.join(tree, 'build', 'setup.log'))
        print('%s: checked out, its workspace is there after %d s'
              % (tag, time.monotonic() - began), flush=True)
        for name in names:
            build(name, tree, env, out, a.jobs)


if __name__ == '__main__':
    release.main(main)
