#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: build.py [--model NAME]... [--firmware NAME]... [--out DIR] [--jobs N] [--ctest]
#        build.py --matrix
#
# Builds the firmware of variants.json, both programs' or what is named, in the activated
# workspace (docs/development/getting-started.md), each from nothing and outside the source tree:
# DIR/build/<model>/<firmware>, DIR out/release by default. Any warning stops it, but for
# those of the configuration step named below (KNOWN). What a package is made of is then in
# DIR/firmware/<model>/<firmware>: zephyr.bin, zephyr.elf, zephyr.map, config, sys.img of JanusOS,
# the log, and build.json, which says what they are.
#
# --ctest runs the build's own tests, the image's layout among them. --matrix prints the models'
# names as a list in JSON, for a workflow to build each in a job of its own.

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from release import Stop

# A compiler's, the linker's, the devicetree compiler's, Kconfig's and CMake's own words for one
WARNING = re.compile(r'\bwarning\b ?[:(\[]|\bCMake (Deprecation )?Warning\b', re.I)
# What Zephyr's CMake says of a configuration that is as it is on purpose, by the text after its
# "CMake Warning at": the heap grown to what its users add up to (main/prj.conf, jbm/prj.conf); a
# driver class whose driver is one of ours, in drivers/; and JBM's libraries, which are the
# application's own. And of the devicetree compiler 1.7.0, Ubuntu 24.04's, where 1.8.1 has nothing
# to say: that nobody needs the flash's address cells, which its partitions' ranges go by
KNOWN = ('CONFIG_HEAP_MEM_POOL_SIZE is less than requested minimum',
         'No SOURCES given to Zephyr library',
         'will not be treated as a Zephyr',
         '(avoid_unnecessary_addr_size): /nand-flash-controller/flash@0:')
# The partition each program goes into, by its label in the devicetree, and JanusOS's /sys
SLOTS = {'main': {'code': 'code_a_partition', 'sys': 'sys_partition'},
         'jbm': {'code': 'jbm_a_partition'}}


def warnings(log, known=KNOWN):
    """The warnings in a build's log, each with the lines after it that say what it is, but for
    those with one of known's texts."""
    lines, out = log.split('\n'), []
    for i, line in enumerate(lines):
        if not WARNING.search(line):
            continue
        text = [line]
        if 'CMake' in line:
            # Its message is indented below it, with empty lines in it
            for after in lines[i + 1:i + 12]:
                if after and not after.startswith(' '):
                    break
                text.append(after)
        if not any(k in '\n'.join(text) for k in known):
            out.append('\n'.join(t for t in text if t.strip()))
    return out


def partition_size(header, label):
    """The size of the partition with this label, from the devicetree's generated header."""
    node = re.search(r'^#define DT_N_NODELABEL_%s\s+(\S+)$' % label, header, re.M)
    size = node and re.search(r'^#define %s_REG_IDX_0_VAL_SIZE (\d+)\b' % re.escape(node.group(1)),
                              header, re.M)
    if not size:
        raise Stop('the devicetree has no size of %s' % label)
    return int(size.group(1))


def third_party(commands):
    """The outside repositories whose sources the build compiles, by their place under
    third_party/: the directory with the .git above each source."""
    seen, out = {}, set()

    def repository(d):
        if d not in seen:
            up = os.path.dirname(d)
            seen[d] = d if os.path.exists(os.path.join(d, '.git')) else repository(up) \
                if up != d else None
        return seen[d]

    for c in commands:
        path = os.path.normpath(os.path.join(c['directory'], c['file']))
        at = path.find('/third_party/')
        if at >= 0:
            r = repository(os.path.dirname(path)) or path
            out.add(r[at + len('/third_party/'):])
    return sorted(out)


def run(args, log, cwd=release.ROOT, env=None):
    """args with its output to log, a file, added to; the exit status."""
    with open(log, 'a', encoding='utf-8') as f:
        f.write('$ %s\n' % ' '.join(args))
        f.flush()
        return subprocess.run(args, stdout=f, stderr=subprocess.STDOUT, cwd=cwd,
                              env=env).returncode


def tail(log, n=40):
    with open(log, encoding='utf-8', errors='replace') as f:
        return ''.join(f.readlines()[-n:])


def commit(root):
    """The commit checked out and when it was committed, in seconds; '' and 0 without git."""
    r = subprocess.run(['git', '-C', root, 'show', '-s', '--format=%H %ct', 'HEAD'],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return '', 0
    name, when = r.stdout.split()
    return name, int(when)


def west(model, firmware, build_dir, jobs):
    """The command that builds a row's firmware for a model: its fragments, then its options of
    CMake's."""
    more = ['-D%s=%s' % o for o in sorted(firmware.get('cmake', {}).items())]
    if firmware['conf']:
        more.insert(0, '-DEXTRA_CONF_FILE=' + ';'.join(
            os.path.join(release.ROOT, c) for c in firmware['conf']))
    return ['west', 'build', '-o=-j%d' % jobs, '-d', build_dir, '-b', model['board'],
            firmware['app']] + (['--', *more] if more else [])


def build(model, firmware, out, jobs, ctest, say=print):
    app = firmware['app']
    build_dir = os.path.join(out, 'build', model['name'], firmware['name'])
    to = release.firmware_dir(out, model, firmware)
    name = '%s for the %s' % (firmware['name'], model['title'])
    for d in (build_dir, to):
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
    log = os.path.join(to, 'build.log')
    began = time.monotonic()
    if run(west(model, firmware, build_dir, jobs), log) != 0:
        raise Stop('%s does not build:\n%s' % (name, tail(log)))
    with open(log, encoding='utf-8', errors='replace') as f:
        found = warnings(f.read())
    if found:
        raise Stop('%s builds with %d warnings:\n%s' % (name, len(found), '\n'.join(found)))
    took = time.monotonic() - began
    if ctest and run(['ctest', '--test-dir', build_dir, '--output-on-failure'], log) != 0:
        raise Stop('%s: a test of the build fails:\n%s' % (name, tail(log)))

    z = os.path.join(build_dir, 'zephyr')
    files = {'zephyr.bin': 'zephyr.bin', 'zephyr.elf': 'zephyr.elf', 'zephyr.map': 'zephyr.map',
             '.config': 'config'}
    for have, want in files.items():
        shutil.copyfile(os.path.join(z, have), os.path.join(to, want))
    if app == 'main':
        shutil.copyfile(os.path.join(build_dir, 'sys.img'), os.path.join(to, 'sys.img'))
    with open(os.path.join(z, 'include', 'generated', 'zephyr', 'devicetree_generated.h'),
              encoding='utf-8') as f:
        header = f.read()
    with open(os.path.join(build_dir, 'compile_commands.json'), encoding='utf-8') as f:
        used = third_party(json.load(f))
    version = release.version(release.program_of(firmware), variant=firmware['variant'])
    head, when = commit(release.ROOT)
    with open(os.path.join(to, 'zephyr.bin'), 'rb') as f:
        if version.encode() + b'\0' not in f.read():
            raise Stop('%s does not carry its version, %s' % (name, version))
    b = {
        'model': model['name'], 'board': model['board'], 'firmware': firmware['name'],
        'version': version, 'commit': head, 'time': when,
        'slots': {k: partition_size(header, v) for k, v in SLOTS[app].items()},
        'third_party': used,
        'sha256': {n: release.sha256(os.path.join(to, n))
                   for n in sorted(os.listdir(to)) if n != 'build.log'},
    }
    with open(os.path.join(to, 'build.json'), 'w', encoding='utf-8') as f:
        json.dump(b, f, indent=2)
        f.write('\n')
    say('%s: %s, %d of %d bytes, no warnings, %d s' % (
        name, version, os.path.getsize(os.path.join(to, 'zephyr.bin')), b['slots']['code'], took),
        flush=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--model', action='append')
    p.add_argument('--firmware', action='append')
    p.add_argument('--out', default=release.OUT)
    p.add_argument('--jobs', type=int, default=os.cpu_count())
    p.add_argument('--ctest', action='store_true')
    p.add_argument('--matrix', action='store_true')
    a = p.parse_args()
    t = release.table()
    if a.matrix:
        print(json.dumps([m['name'] for m in t['models']]))
        return
    # Said before the first build: a number that is none
    for program in release.PROGRAMS:
        release.number(program)
    for m in release.pick(t['models'], a.model, 'model'):
        for f in release.pick(t['firmware'], a.firmware, 'firmware'):
            build(m, f, os.path.abspath(a.out), a.jobs, a.ctest)


if __name__ == '__main__':
    release.main(main)
