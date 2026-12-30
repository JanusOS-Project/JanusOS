#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A RAM image (-DJANUS_RAM_IMAGE=ON, main/ram_image.cmake) loaded by a JBM on a flash that holds
# nothing it could use, or a JanusOS it must leave alone. For the CTests qemu_ram_image_*:
#
#   ram_image.py --bridge EXE --jbm ELF --image ELF --out DIR --record OFF [--at OFF ...] CASE
#
# JBM is one that starts programs from RAM (CONFIG_JBM_RAM_LOAD), built for mps2/an521/cpu0/janus
# with jbm/boards/mps2_chain.conf and .overlay. It gets a RAM package in its menu (ram.bridge) and
# ends QEMU to start it. In its place this starts the image, with the handoff that its trampoline
# leaves (boot/trial.c), which says that the program is no slot's. The image shows its root and goes
# on for longer than a trial takes (ram_image.bridge). Then the flash file is byte for byte what it
# was before JBM started, and the boot state, the watch's RTC register, what JBM left. CASE is
#
#   blank      a chip as it leaves the factory, without a table of bad blocks: none is made
#   foreign    another vendor's data all over it, where the partitions are too (--at): no /sys
#   read_only  the same on a chip the driver does not know, which gets no flash device
#   no_size    the same on a chip that does not even tell its size
#   installed  a JanusOS on trial in slot A, its image complete, two starts of it counted. The image
#              neither confirms it nor clears the count, not even one told that it is slot A's
#
# Prints "ram_image: CASE passed", or what went wrong; exits 0 or 1. The logs are in --out.

import argparse
import filecmp
import importlib.util
import os
import random
import re
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CHAIN = os.path.join(HERE, '..', '..', 'jbm', 'tests')


def module(name, path):
    """A script of the tree's: run with -I, none is on the path."""
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


chain = module('boot_chain', os.path.join(CHAIN, 'boot_chain.py'))
simnand = chain.simnand
Fail, expect = chain.Fail, chain.expect

# boot/include/boot/boot.h: what JBM ends QEMU with to start JanusOS
EXIT_JANUS = 77
# enum boot_target (boot/include/boot/record.h), and the boot state's bits (boot/state.h)
JANUS_A, NONE = 0, 0xff
RECOVERY = 1 << 8
STARTS = 2
# What no run of the image may say, on whatever flash
WRONG = ('ZEPHYR FATAL ERROR', 'recovery screen', 'System files damaged', 'did not come',
         'stopped answering', 'volatile resources unavailable', 'confirmed', 'crash record and',
         'failed boots', 'formatted', 'bridge: QEMU exited')


def run(a, name, program, script):
    """One start with the bridge's script: what it printed."""
    log = os.path.join(a.out, f'{a.case}-{name}.log')
    with open(log, 'w') as f:
        subprocess.run([a.bridge, '--no-sys', '--no-reboot', '--script', script,
                        '--flash', a.flash.path, program],
                       stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT, timeout=120)
    with open(log, errors='replace') as f:
        text = f.read()
    print(f'{name}: {log}', flush=True)
    return text


def install(flash):
    """A JanusOS in slot A, on trial: prepared and complete, as JBM records it."""
    flash.begin(JANUS_A)
    page = chain.RECORD.pack(chain.RECORD_MAGIC, chain.RECORD_VERSION, chain.IMAGE_OK, 2, JANUS_A,
                             0, 0, 1, 4096, 0x1234, 0, 0, 0, b'0.0.1', 0)
    flash.write(flash.record_off + chain.PAGE, page[:-4] + struct.pack('<I', zlib.crc32(page[:-4])))
    slot = flash.record({'A': JANUS_A})['A']
    expect(slot['ok'] and not slot['confirmed'], 'no such record')


def scatter(flash, at):
    """Made up data over two blocks at each of at, and at places all over the chip."""
    rng = random.Random(1)
    end = simnand.PAGES * chain.PAGE * 31 // 32
    for off in sorted(set(at) | set(range(0x100000, end, 0x1000000))):
        flash.write(off, rng.randbytes(2 * chain.BLOCK))


def make(a):
    """The flash of the case, as nothing has started on it yet."""
    flash = a.flash
    simnand.new(flash.path)
    flash.retain(0, 0, 0, 0)
    if a.case == 'blank':
        return
    with flash.nand() as n:
        simnand.table(n)
    if a.case == 'installed':
        install(flash)
        # Asked for the menu, where JBM stays, by the JanusOS before
        flash.retain(chain.STATE_MAGIC << 16 | JANUS_A << chain.TRYING_SHIFT | RECOVERY | STARTS,
                     0, 0, 0)
        return
    scatter(flash, a.at)
    flash.play({'foreign': 'known', 'read_only': 'unlisted', 'no_size': 'no-size'}[a.case])


def image(a, name, slot, before, state):
    """One start of the image, told that it is slot's, and what it left."""
    a.flash.retain(state, chain.HANDOFF_MAGIC, slot, 0)
    text = run(a, name, a.image, os.path.join(HERE, 'ram_image.bridge'))
    expect('bridge done' in text, f'{name}: the script did not come to its end')
    expect('runs from RAM, confirming nothing' in text, f'{name}: not a RAM image')
    ready = re.findall(r'volatile user volume ready \((\d+) files\)', text)
    expect(len(ready) == 2 and ready[0] == ready[1] != '0', f'{name}: /user without its files')
    for wrong in WRONG:
        expect(wrong not in text, f'{name}: said "{wrong}"')
    expect(filecmp.cmp(a.flash.path, before, shallow=False), f'{name}: the flash was written')
    now, magic, *_ = a.flash.retained()
    expect(now == state, f'{name}: the boot state was {state:#x} and is {now:#x}')
    expect(magic != chain.HANDOFF_MAGIC, f'{name}: its handoff is left to the next program')


def test(a):
    make(a)
    before = a.flash.path + '.before'
    chain.copy_sparse(a.flash.path, before)
    text = run(a, 'jbm', a.jbm, os.path.join(CHAIN, 'ram.bridge'))
    expect(f'bridge: QEMU exited, status {EXIT_JANUS}' in text and
           'jbm_ram: starting the program from RAM' in text, 'JBM did not start the program')
    expect(filecmp.cmp(a.flash.path, before, shallow=False), 'JBM wrote the flash')
    state, *_ = a.flash.retained()
    if a.case == 'installed':
        expect(state & 0xff == STARTS and not state & RECOVERY, f'JBM left the state {state:#x}')
    image(a, 'image', NONE, before, state)
    if a.case == 'installed':
        image(a, 'slot-a', JANUS_A, before, state)
        slot = a.flash.record({'A': JANUS_A})['A']
        expect(slot['ok'] and not slot['confirmed'], 'slot A was confirmed')
    os.remove(before)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--bridge', required=True)
    p.add_argument('--jbm', required=True)
    p.add_argument('--image', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--record', required=True, type=lambda s: int(s, 0))
    p.add_argument('--at', type=lambda s: int(s, 0), nargs='*', default=[])
    p.add_argument('case', choices=['blank', 'foreign', 'read_only', 'no_size', 'installed'])
    a = p.parse_args()
    os.makedirs(a.out, exist_ok=True)
    a.flash = chain.Flash(os.path.join(a.out, f'{a.case}.bin'), a.record)
    try:
        test(a)
    except Fail as e:
        print(f'ram_image: {a.case} FAILED: {e}')
        return 1
    except subprocess.TimeoutExpired as e:
        print(f'ram_image: {a.case} FAILED: a start did not end in {e.timeout:.0f} s')
        return 1
    print(f'ram_image: {a.case} passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
