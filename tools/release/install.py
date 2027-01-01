#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: install.py --jbm DIR [--janus DIR] [--firmware DIR] [--out DIR] [PACKAGE.zip]
#
# Installs JanusOS's packages in QEMU, through JBM: what the web page's own sender sends of a
# package is recorded (tools/webota/record.mjs), and played to a JBM built for
# mps2/an521/cpu0/janus, DIR its build directory, on a flash file of its own. JBM checks the
# signature and the images' hashes, erases, writes and reads back as on the watch, records the
# install and hands over. Then the flash is compared with what the package was made of.
#
# PACKAGE.zip is one given out, --firmware the directory of its zephyr.bin and sys.img. Its program
# is linked for the watch, and QEMU has no such machine: that it was put into the flash whole is
# shown, not that it runs.
#
# --janus DIR, main's build directory for the same QEMU board, shows the other half: a package is
# made of that build the way build.py's are (mkpkg.mjs, with the keys of $SIFLI02_KEYS), installed
# the same, and JanusOS then started on the flash JBM left, with the tables of a watch that JBM took
# over: it finds itself on trial in the boot record, confirms itself and takes /user. JBM has to
# start it again, confirmed, and JanusOS to draw the watch face from the /sys of the package.
#
# verify.py does the same with programs that were released, whose files partner.py leaves: a JBM
# from there installs by the script of its own tree, and a JanusOS comes in the package of its own.
# A new JBM also takes the place of the older one that installed JanusOS, and starts it again.
#
# Logs, the flash files and the picture go to --out, out/release/install by default. Prints a line
# for each install; exits 0 or 1.

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import partner
import release
from release import ROOT, Stop

WEBOTA = os.path.join(ROOT, 'tools', 'webota')
SIMNAND = os.path.join(ROOT, 'tools', 'simnand.py')
SCRIPT = os.path.join(release.HERE, 'install.bridge')
# Waits for JBM to start the JanusOS that is there
AGAIN = os.path.join(ROOT, 'jbm', 'tests', 'tried.bridge')
# What QEMU, and so the bridge, ends with where JBM hands over to JanusOS
# (boot/include/boot/boot.h)
EXIT_TRIAL = 77
# Of the machine's time: an install takes some 10 s, more on a busy machine
LIMIT_S = 600


def tail(text, n=30):
    return '\n'.join(text.split('\n')[-n:])


def call(args, what, log, limit=LIMIT_S, ends=0):
    """args' output, kept in log too; Stop unless it ends with this status."""
    try:
        r = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=limit)
        rc, out = r.returncode, r.stdout
    except subprocess.TimeoutExpired as e:
        rc, out = 'after %d s' % limit, e.stdout or b''
    out = out.decode('utf-8', 'replace')
    with open(log, 'w', encoding='utf-8') as f:
        f.write(out)
    if rc != ends:
        raise Stop('%s fails (%s), see %s:\n%s' % (what, rc, log, tail(out)))
    return out


def regions(log):
    """Where JBM says its regions are, by name: (offset, size)."""
    return {m[0]: (int(m[2], 16), int(m[1], 16)) for m in
            re.findall(r'region (\S+): (0x[0-9a-f]+) bytes at (0x[0-9a-f]+)', log)}


def flash_sha256(flash, off, length, scratch):
    subprocess.run([sys.executable, '-I', SIMNAND, flash, 'read', str(off), str(length), scratch],
                   check=True, stdout=subprocess.DEVNULL)
    with open(scratch, 'rb') as f:
        h = hashlib.sha256(f.read()).hexdigest()
    os.unlink(scratch)
    return h


def of_its_own(directory, name, other):
    """A file of a partner's, by its name there, or this tree's in its place."""
    path = os.path.join(directory, name)
    return path if os.path.exists(path) else other


def install(jbm, package, program, sys_img, out, say=print):
    """package through JBM into a new flash file, compared with program and sys_img; the file, and
    where JBM's regions are."""
    name = os.path.splitext(os.path.basename(package))[0]
    flash = os.path.join(out, name + '.flash.bin')
    log = os.path.join(out, name + '.log')
    for f in (flash, flash + '.rec', log):
        if os.path.exists(f):
            os.unlink(f)
    began = time.monotonic()
    call(['node', os.path.join(WEBOTA, 'record.mjs'), '--package', package, '-o', flash + '.rec'],
         'the recording of ' + name, log)
    text = call([os.path.join(jbm, 'bridge', 'janus_bridge'), '--no-sys',
                 '--script', of_its_own(jbm, partner.SCRIPT, SCRIPT),
                 '--flash', flash, os.path.join(jbm, 'zephyr', 'zephyr.elf')],
                'the install of ' + name, log, ends=EXIT_TRIAL)
    os.unlink(flash + '.rec')
    code, res = os.path.getsize(program), os.path.getsize(sys_img)
    if 'JanusOS is in, slot A, %d bytes and /sys %d bytes' % (code, res) not in text:
        raise Stop('JBM did not install %s, see %s:\n%s' % (name, log, tail(text)))
    at = regions(text)
    for what, region, length, want in (('the program', 'code-a', code, program),
                                       ('/sys', 'sys', res, sys_img)):
        if flash_sha256(flash, at[region][0], length, flash + '.read') != release.sha256(want):
            raise Stop('%s: %s in the flash is not the one it was made of' % (name, what))
    say('%s: installed by JBM in QEMU, %d bytes and /sys %d bytes in the flash as built, %d s'
        % (name, code, res, time.monotonic() - began), flush=True)
    return flash, at


def taken_over(jbm, flash, at):
    """The tables of a watch that JBM took over, on the flash. Without any, as QEMU's flash begins,
    JanusOS takes the board for a development board's and leaves the boot record alone
    (JANUS_BOOT_BLANK_IS_DEV)."""
    for region, name in zip(('ftab', 'ftab-backup'), partner.TABLES):
        subprocess.run([sys.executable, '-I', SIMNAND, flash, 'write', str(at[region][0]),
                        os.path.join(jbm, name)], check=True, stdout=subprocess.DEVNULL)


def janusos(janus, flash, how, log, wants):
    """What JanusOS's QEMU build says on the flash JBM left; Stop unless it is all that it wants."""
    text = call([os.path.join(janus, 'bridge', 'janus_bridge'), '--no-sys', *how,
                 '--flash', flash, os.path.join(janus, 'zephyr', 'zephyr.elf')],
                'JanusOS on what JBM installed', log, 300)
    # What qemu_hello asks of the same build on a /sys the host put there
    missing = [w for w in ('svc: ready at', 'gui: started at', *wants) if not re.search(w, text)]
    if missing or \
       re.search(r'cannot|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering', text):
        raise Stop('JanusOS does not come up on what JBM installed%s, see %s:\n%s' % (
            ', without "%s"' % '", "'.join(missing) if missing else '', log, tail(text)))
    return text


def first_start(janus, flash, out, say=print):
    """On trial, as JBM's record says, until JanusOS has confirmed itself there."""
    script = os.path.join(out, 'first.bridge')
    with open(script, 'w', encoding='utf-8') as f:
        f.write('until 60000 boot: /user ready\n')
    janusos(janus, flash, ('--script', script), os.path.join(out, 'first.log'),
            ('boot: on trial', 'boot: confirmed slot A in the boot record'))
    say('JanusOS for QEMU: started on what JBM installed, and confirmed itself', flush=True)


def start(janus, flash, out, say=print):
    """Confirmed, until it stands still on the watch face."""
    picture = os.path.join(out, 'installed.png')
    lit = r'shot: [^\n]*, ([1-9][0-9]+) lit pixels'
    text = janusos(janus, flash, ('--shot', picture), os.path.join(out, 'installed.log'),
                   ('boot: confirmed, slot A', lit))
    say('JanusOS for QEMU: started on the /sys JBM installed, %s pixels lit, %s'
        % (re.search(lit, text).group(1), picture), flush=True)


def start_again(jbm, flash, out, say=print):
    """JBM on the flash with the JanusOS that confirmed itself: it has to read that in the record,
    find the images as they are in it, and start it."""
    log = os.path.join(out, 'again.log')
    text = call([os.path.join(jbm, 'bridge', 'janus_bridge'), '--no-sys', '--script', AGAIN,
                 '--flash', flash, os.path.join(jbm, 'zephyr', 'zephyr.elf')],
                'JBM beside JanusOS', log, ends=EXIT_TRIAL)
    if not re.search(r'jbm: record: A confirmed\b[\s\S]*jbm: starting JanusOS A\b', text):
        raise Stop('JBM does not start the JanusOS that is there, see %s:\n%s' % (log, tail(text)))
    say('%s: starts the JanusOS that is there'
        % re.search(r'Janus Boot Manager \S+|$', text).group(0), flush=True)


def install_and_start(jbm, janus, out, then=None, say=print):
    """A package made of main's QEMU build, or a partner's own, installed by jbm and started, and
    again by the JBM then, jbm itself without one: a newer one that has come into its place."""
    z = os.path.join(janus, 'zephyr', 'zephyr.bin')
    s = os.path.join(janus, 'sys.img')
    package = of_its_own(janus, partner.PACKAGE, os.path.join(out, partner.PACKAGE))
    if not package.startswith(janus):
        call(['node', os.path.join(WEBOTA, 'mkpkg.mjs'), '--hcpu', z, '--res', s, '-o', package],
             'the package of the QEMU build', os.path.join(out, 'janus-qemu.mkpkg.log'))
    flash, at = install(jbm, package, z, s, out, say)
    taken_over(jbm, flash, at)
    first_start(janus, flash, out, say)
    start_again(then or jbm, flash, out, say)
    start(janus, flash, out, say)
    os.unlink(flash)


def install_each(jbm, given, out, say=print):
    """Each package of given, with the directory of its build, through JBM, all at once: each has a
    flash and a log of its own, and a watch more need not take longer. What each says comes in the
    order of given."""
    def one(row):
        (package, build), said = row, []
        flash, _ = install(jbm, package, os.path.join(build, 'zephyr.bin'),
                           os.path.join(build, 'sys.img'), out,
                           lambda *text, **_: said.append(text))
        os.unlink(flash)
        return said

    with ThreadPoolExecutor(max(len(given), 1)) as pool:
        for said in pool.map(one, given):
            for text in said:
                say(*text, flush=True)


def with_partners(program, jbm, janus, given, partners, out, say=print):
    """Everything a release of program is tried with. jbm and janus are the builds of its own commit
    for QEMU, given the packages of JanusOS it gives out, each with the directory of its build, and
    partners what was released, by its name (partner.py), each with its directory."""
    def of(which):
        return [(n, d) for n, d in partners.items() if n.startswith(which + '@')]

    def to(name):
        d = os.path.join(out, name)
        os.makedirs(d, exist_ok=True)
        say('%s:' % d, flush=True)
        return d

    # The programs of one commit with each other; then JanusOS through each JBM that a watch may
    # have, or the new JBM with the JanusOS that a watch has
    for name, d in [('this-commit', jbm)] + (of('jbm') if program == 'janusos' else []):
        logs = to(name)
        install_each(d, given, logs, say)
        install_and_start(d, janus, logs, say=say)
    if program == 'jbm':
        for name, d in of('janusos'):
            install_and_start(jbm, d, to(name), say=say)
            for older, o in of('jbm'):
                install_and_start(o, d, to('%s-after-%s' % (name, older)), jbm, say)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--jbm', required=True)
    p.add_argument('--janus')
    p.add_argument('--firmware')
    p.add_argument('--out', default=os.path.join(release.OUT, 'install'))
    p.add_argument('package', nargs='?')
    a = p.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if a.package:
        if not a.firmware:
            raise Stop('--firmware: what the package was made of')
        with open(os.path.join(a.firmware, 'build.json'), encoding='utf-8') as f:
            print('%s: %s' % (a.package, json.load(f)['version']))
        os.unlink(install(a.jbm, a.package, os.path.join(a.firmware, 'zephyr.bin'),
                          os.path.join(a.firmware, 'sys.img'), out)[0])
    if a.janus:
        install_and_start(a.jbm, a.janus, out)


if __name__ == '__main__':
    release.main(main)
