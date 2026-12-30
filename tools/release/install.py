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
# the same, and JanusOS then started on the flash JBM left, until it draws the watch face from the
# /sys that came in the package.
#
# Logs, the flash files and the picture go to --out, out/release/install by default. Prints a line
# for each install; exits 0 or 1.

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from release import ROOT, Stop

WEBOTA = os.path.join(ROOT, 'tools', 'webota')
SIMNAND = os.path.join(ROOT, 'tools', 'simnand.py')
SCRIPT = os.path.join(release.HERE, 'install.bridge')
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


def install(jbm, package, program, sys_img, out, say=print):
    """package through JBM into a new flash file, compared with program and sys_img; the file."""
    name = os.path.splitext(os.path.basename(package))[0]
    flash = os.path.join(out, name + '.flash.bin')
    log = os.path.join(out, name + '.log')
    for f in (flash, flash + '.rec', log):
        if os.path.exists(f):
            os.unlink(f)
    began = time.monotonic()
    call(['node', os.path.join(WEBOTA, 'record.mjs'), '--package', package, '-o', flash + '.rec'],
         'the recording of ' + name, log)
    text = call([os.path.join(jbm, 'bridge', 'janus_bridge'), '--no-sys', '--script', SCRIPT,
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
    return flash


def start(janus, flash, out, say=print):
    """JanusOS's QEMU build on the flash JBM left, until it stands still on the watch face."""
    picture, log = os.path.join(out, 'installed.png'), os.path.join(out, 'installed.log')
    text = call([os.path.join(janus, 'bridge', 'janus_bridge'), '--no-sys', '--shot', picture,
                 '--flash', flash, os.path.join(janus, 'zephyr', 'zephyr.elf')],
                'JanusOS on what JBM installed', log, 300)
    lit = re.search(r'shot: [^\n]*, ([1-9][0-9]+) lit pixels', text)
    # What qemu_hello asks of the same build on a /sys the host put there
    if not lit or 'svc: ready at' not in text or 'gui: started at' not in text or \
       re.search(r'cannot|ZEPHYR FATAL ERROR|bridge: QEMU exited|stopped answering', text):
        raise Stop('JanusOS does not come up on what JBM installed, see %s:\n%s'
                   % (log, tail(text)))
    say('JanusOS for QEMU: started on the /sys JBM installed, %s pixels lit, %s'
        % (lit.group(1), picture), flush=True)


def install_and_start(jbm, janus, out, say=print):
    """A package made of main's QEMU build, installed and started."""
    z = os.path.join(janus, 'zephyr', 'zephyr.bin')
    s = os.path.join(janus, 'sys.img')
    package = os.path.join(out, 'janus-qemu.zip')
    call(['node', os.path.join(WEBOTA, 'mkpkg.mjs'), '--hcpu', z, '--res', s, '-o', package],
         'the package of the QEMU build', os.path.join(out, 'janus-qemu.mkpkg.log'))
    flash = install(jbm, package, z, s, out, say)
    start(janus, flash, out, say)
    os.unlink(flash)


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
        flash = install(a.jbm, a.package, os.path.join(a.firmware, 'zephyr.bin'),
                        os.path.join(a.firmware, 'sys.img'), out)
        os.unlink(flash)
    if a.janus:
        install_and_start(a.jbm, a.janus, out)


if __name__ == '__main__':
    release.main(main)
