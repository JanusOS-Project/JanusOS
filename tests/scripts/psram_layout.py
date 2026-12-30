#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The watch's layout of the PSRAM (boards/hk/hk10promax/psram.ld), checked on a build of the
# JBM or of JanusOS for it:
#   JBM  linked at the bottom, where the boot loader starts it, at most its slot,
#              and at most 2 MB, linked at 0x10000000, which a JBM of before this layout
#              takes as a new JBM and starts; its data short of the room at the top
#   janus      linked at the top, its image ending where the PSRAM does, at most a code slot,
#              and placed there by JBM (boot/place.h); its data below its code
#
#   psram_layout.py --nm NM --elf zephyr.elf --bin zephyr.bin --psram SBUS,CBUS,SIZE
#                   --slots JBM,CODE JBM|janus
#
# Prints "psram layout: WHAT passed" and its numbers, or what is wrong, and exits 0 or 1.

import argparse
import struct
import subprocess
import sys

# What a JBM of before this layout starts a new JBM from: its stage in RAM, and
# where it copies it to (boot/trial.c of then)
OLD_STAGE = 2 << 20
OLD_RUN_AT = 0x10000000


def symbols(nm, elf):
    out = subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout
    syms = {}
    for line in out.splitlines():
        f = line.split()
        if len(f) == 3:
            syms[f[2]] = int(f[0], 16)
    return syms


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--nm', required=True)
    p.add_argument('--elf', required=True)
    p.add_argument('--prebuilt')
    p.add_argument('--bin', required=True)
    p.add_argument('--psram', required=True)
    p.add_argument('--slots', required=True)
    p.add_argument('what', choices=('jbm', 'janus'))
    a = p.parse_args()
    sbus, cbus, size = (int(x, 0) for x in a.psram.split(','))
    jbm_slot, code_slot = (int(x, 0) for x in a.slots.split(','))
    syms = symbols(a.nm, a.elf)
    with open(a.bin, 'rb') as f:
        image = f.read()
    at = syms['_vector_table']
    reset = struct.unpack_from('<I', image, 4)[0] & ~1
    ram_end = syms['__kernel_ram_end']
    bad = []

    def need(cond, what):
        if not cond:
            bad.append(what)

    if a.prebuilt:
        before = symbols(a.nm, a.prebuilt)
        for name, addr in before.items():
            if name.startswith('__device_dts_ord_') or name in ('_vector_table', '_sw_isr_table'):
                need(syms.get(name) == addr, f'{name} moved after ISR generation from {addr:#x}')
        need(syms['__janus_code_start'] == at, 'MPU region does not start at the image')

    need(at <= reset < at + len(image), f'reset vector 0x{reset:08x} outside the image')
    need(syms['_end'] <= ram_end, 'the data past the RAM')
    if a.what == 'jbm':
        need(at == cbus, f'linked at 0x{at:08x}, not the bottom 0x{cbus:08x}')
        need(len(image) <= jbm_slot, f'{len(image)} bytes, more than its slot {jbm_slot}')
        need(at == OLD_RUN_AT and len(image) <= OLD_STAGE,
             'not one a JBM of before this layout can start')
        need(ram_end <= sbus + size - code_slot,
             f'its data up to 0x{ram_end:08x}, into the room at the top')
    else:
        need(at + len(image) == cbus + size,
             f'the image ends at 0x{at + len(image):08x}, not the top 0x{cbus + size:08x}')
        need(len(image) <= code_slot, f'{len(image)} bytes, more than a code slot {code_slot}')
        need(ram_end <= at - cbus + sbus, f'its data up to 0x{ram_end:08x}, into its code')
    print(f'psram layout: {a.what} at 0x{at:08x}, {len(image)} bytes; its data to '
          f'0x{syms["_end"]:08x}, its heap to 0x{ram_end:08x}')
    for b in bad:
        print(f'psram layout: {a.what}: {b}')
    if bad:
        return 1
    print(f'psram layout: {a.what} passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
