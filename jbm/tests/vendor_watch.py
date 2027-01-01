#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A watch an update of the watch's own firmware has just sent JBM to, in a simulator's flash file,
# for the tests of restoring the watch's own firmware, and what its boot loader starts afterwards:
#
# Each takes --geometry PAGE,SPARE,PAGES,BLOCKS for a chip of another shape (tools/simnand.py).
#
#   vendor_watch.py put SIMNAND FLASH MAIN BACKUP --jbm A|B --model MODEL
#                   [--other good|unnamed|farsp|farreset|erased|jbm] [--disagree]
#       MAIN (tools/gen_ftab.py's ftab_vendor_<model>.bin) at 0x0 and BACKUP a block after it,
#       but the backup running JBM's slot, as an update of the watch's own firmware leaves it: into
#       the slot that did not run, the backup pointed at it. JBM's slot gets a made up
#       JBM, the other one a made up own firmware of MODEL (vendor_image.py, none by
#       default), or with --other the same saying nothing of the watch, a program whose SP is
#       past the SRAM or whose reset vector is past the image, nothing (erased) or the
#       JBM again. With
#       --disagree the backup has the other slot elsewhere than the table at 0x0; with
#       --backup-at OFF the backup goes at OFF of the chip, where the boot loader's table of bad
#       blocks puts logical block 1.
#   vendor_watch.py flip SIMNAND FLASH OFF
#       one bit of the byte at OFF turned over, as a flash that lost it
#   vendor_watch.py boots SIMNAND FLASH MAIN
#       prints "boots: vendor|JBM|nothing (slot A|B)", what the boot loader starts as the
#       tables are now: the backup if its magic and its state's are right, else the table at
#       0x0. Fails unless the table at 0x0 is MAIN still, and
#       the backup's state names the slot the backup runs.

import argparse
import importlib.util
import os
import random
import struct
import subprocess
import sys
import tempfile

NAND_BASE = 0x62000000
BLOCK = 0x20000
FTAB_MAGIC = 0x53454346
FTAB_SIZE = 11280
RUNNING_HCPU = FTAB_SIZE - 16 + 2 * 4
INFO_OFFSET = 0x3000
PART_A, PART_B = 4, 8
# The original made up images, from beside this script: run with -I, it is not on the path
_spec = importlib.util.spec_from_file_location(
    'vendor_image', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'vendor_image.py'))
vendor_image = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(vendor_image)
VENDOR = vendor_image.VENDOR
# The made up JBM, with a version text as each JBM has in it (boot/version.h), as long as one gets
JBM = struct.pack('<II', 0x20040000, 0x10000401) + b'Janus Boot Manager 0.0.0-0123456-dirty+debug\0'


def old_data(nth):
    """A block of what the watch's own firmware has kept where JanusOS will be: a watch's flash is
    not an erased one. Each nth is another."""
    return random.Random(nth).randbytes(BLOCK)


def simnand(args, *words):
    geometry = ('--geometry', args.geometry) if args.geometry else ()
    r = subprocess.run([sys.executable, '-I', args.simnand, args.flash, *map(str, words),
                        *geometry], capture_output=True)
    if r.returncode != 0:
        sys.exit(f'vendor_watch: simnand {" ".join(map(str, words))}: {r.stderr.decode()}')
    return r.stdout


def write(args, off, data):
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(data + b'\xff' * (-len(data) % BLOCK))
    try:
        simnand(args, 'write', hex(off), f.name)
    finally:
        os.remove(f.name)


def read(args, off, length):
    with tempfile.NamedTemporaryFile(delete=False) as f:
        name = f.name
    try:
        simnand(args, 'read', hex(off), hex(length), name)
        with open(name, 'rb') as f:
            return f.read()
    finally:
        os.remove(name)


def img_addr(part):
    return NAND_BASE + 0x1000 + (part - 2) * 512


def part_off(table, part):
    return struct.unpack_from('<I', table, 4 + 16 * part)[0] - NAND_BASE


def effective(main, backup):
    """What the boot loader goes by, of the table at 0x0 and the backup's block, up to its state
    at least: (table, 'backup') if the backup's magic and its state's are right, else (table,
    '0x0'). It does not look at the ECC: a page a cut tore counts by what is in it."""
    if struct.unpack_from('<I', backup)[0] == FTAB_MAGIC and \
       struct.unpack_from('<I', backup, INFO_OFFSET)[0] == FTAB_MAGIC:
        return backup[:FTAB_SIZE], 'backup'
    return main[:FTAB_SIZE], '0x0'


def running(table):
    """The code partition the table runs, PART_A or PART_B, None for neither."""
    return {img_addr(PART_A): PART_A, img_addr(PART_B): PART_B}.get(
        struct.unpack_from('<I', table, RUNNING_HCPU)[0])


def put(args):
    with open(args.main, 'rb') as f:
        main = f.read()
    with open(args.backup, 'rb') as f:
        backup = bytearray(f.read())
    mine = PART_A if args.jbm == 'A' else PART_B
    other = PART_B if mine == PART_A else PART_A
    struct.pack_into('<I', backup, RUNNING_HCPU, img_addr(mine))
    backup[INFO_OFFSET + 4] = 1 if mine == PART_A else 2
    if args.disagree:
        # The other slot a block further on in the backup only, as no update of the original
        # would leave it
        at = 4 + 16 * other
        struct.pack_into('<I', backup, at, struct.unpack_from('<I', backup, at)[0] + BLOCK)
    write(args, 0, main)
    write(args, args.backup_at if args.backup_at is not None else BLOCK, bytes(backup))
    write(args, part_off(main, mine), JBM)
    if args.other == 'good':
        write(args, part_off(main, other), vendor_image.image(args.model))
    elif args.other == 'unnamed':
        write(args, part_off(main, other), vendor_image.image('none'))
    elif args.other == 'farsp':
        write(args, part_off(main, other), struct.pack('<II', 0x20090000, 0x10005005))
    elif args.other == 'farreset':
        write(args, part_off(main, other), struct.pack('<II', 0x2004c9b0, 0x10400001))
    elif args.other == 'jbm':
        write(args, part_off(main, other), JBM)
    else:
        write(args, part_off(main, other), b'\xff')
    print(f'vendor watch: JBM in slot {args.jbm}, the other {args.other}')


def flip(args):
    at = args.off - args.off % BLOCK
    block = bytearray(read(args, at, BLOCK))
    block[args.off - at] ^= 0x01
    write(args, at, bytes(block))
    print(f'vendor watch: flipped a bit at {args.off:#x}')


def boots(args):
    with open(args.main, 'rb') as f:
        main = f.read()
    t = read(args, 0, FTAB_SIZE)
    if t != main[:FTAB_SIZE]:
        sys.exit('vendor_watch: the table at 0x0 changed')
    b = read(args, BLOCK, INFO_OFFSET + 8)
    t, which = effective(t, b)
    part = running(t)
    # An update of the watch's own firmware writes the slot that does not run by the state's
    # running_target: it must be the one the backup runs, or the next update overwrites the
    # firmware running
    if which == 'backup' and b[INFO_OFFSET + 4] != {PART_A: 1, PART_B: 2}.get(part):
        sys.exit(f'vendor_watch: the backup runs partition {part}, its state says '
                 f'{b[INFO_OFFSET + 4]}')
    what = 'nothing'
    if part is not None:
        start = read(args, part_off(t, part), 64)
        what = 'vendor' if start.startswith(VENDOR) else \
            'JBM' if start.startswith(JBM) else 'nothing'
    slot = {PART_A: 'A', PART_B: 'B'}.get(part, '?')
    print(f'boots: {what} (slot {slot}), by the {which} table')


def main():
    p = argparse.ArgumentParser(allow_abbrev=False)
    sub = p.add_subparsers(dest='cmd', required=True)
    s = sub.add_parser('flip')
    s.add_argument('simnand')
    s.add_argument('flash')
    s.add_argument('off', type=lambda v: int(v, 0))
    s.add_argument('--geometry')
    for name in ('put', 'boots'):
        s = sub.add_parser(name)
        s.add_argument('--geometry', help='a chip of another shape, as simnand.py takes it')
        s.add_argument('simnand')
        s.add_argument('flash')
        s.add_argument('main')
        if name == 'put':
            s.add_argument('backup')
            s.add_argument('--jbm', choices=('A', 'B'), required=True)
            s.add_argument('--model', choices=(*vendor_image.MODELS, 'none'), default='none')
            s.add_argument('--other', choices=('good', 'unnamed', 'farsp', 'farreset', 'erased',
                                                'jbm'),
                           default='good')
            s.add_argument('--disagree', action='store_true')
            s.add_argument('--backup-at', type=lambda v: int(v, 0),
                           help='where the backup goes in the chip, not 0x20000: the block the '
                                'boot loader reads it from, logical block 1 bad')
    args = p.parse_args()
    {'put': put, 'flip': flip, 'boots': boots}[args.cmd](args)


if __name__ == '__main__':
    main()
