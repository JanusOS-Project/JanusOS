#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The blocks nandput puts back (main.c), from a backup of the whole chip:
#
#   nandput.py SOURCE BLOCKS -o OUT
#
# SOURCE is JBM's backup of the chip, a .jnsbk of version 1 (tools/AGENTS.md, "Backup file
# format"), or a simulator's flash file (tools/simnand.py); BLOCKS the chip's blocks, as
# 992-995,1015.
# Each block's pages that hold anything, data or spare bytes, go into OUT with their spare bytes;
# a block all erased in SOURCE goes in to be erased. A block SOURCE has marked bad, or a page it
# could not read, is refused: there is nothing right to put back there.

import argparse
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import simnand  # noqa: E402

PAGE, PAGES_PER_BLOCK, BLOCKS = 2048, 64, 1024
ERASE_ONLY = 0xffff


def die(msg):
    sys.exit(f'nandput: {msg}')


def blocks_arg(text):
    out = []
    for part in text.split(','):
        first, _, last = part.partition('-')
        first, last = int(first, 0), int(last or first, 0)
        if not 0 <= first <= last < BLOCKS:
            die(f'{part}: not blocks of the chip')
        out.extend(range(first, last + 1))
    return sorted(set(out))


def from_backup(path, want):
    """The pages of the blocks want, {page number: (data, spare)}, and the spare bytes a page."""
    head = struct.Struct('<8sI4I')
    rec = struct.Struct('<IBBHHHI')
    pages = {}
    with open(path, 'rb') as f:
        magic, version, page, spare, ppb, blocks = head.unpack(f.read(head.size))
        if magic != b'JNSBKUP1' or version != 1 or (page, ppb, blocks) != \
                (PAGE, PAGES_PER_BLOCK, BLOCKS):
            die(f'{path} is not a backup of a whole chip of the watch\'s')
        size = rec.size + PAGE + spare
        for b in want:
            for i in range(PAGES_PER_BLOCK):
                n = b * PAGES_PER_BLOCK + i
                f.seek(64 + n * size)
                no, flags, _, dlen, slen, _, crc = rec.unpack(f.read(rec.size))
                data, sp = f.read(dlen), f.read(slen)
                if no != n or (dlen, slen) != (PAGE, spare) or zlib.crc32(data + sp) != crc \
                        or flags & 6:
                    die(f'{path}: page {i} of block {b} did not read')
                pages[n] = (data, sp)
    return pages, spare


def from_flash(path, want):
    with open(path, 'rb') as f:
        nand = simnand.Nand(f, path)
        pages = {}
        for b in want:
            for i in range(PAGES_PER_BLOCK):
                n = b * PAGES_PER_BLOCK + i
                if any(o[0] == n for o in nand.odd[:nand.odd_count]):
                    die(f'{path}: page {i} of block {b} does not read')
                sp = b'\xff' * simnand.SPARE
                if nand.is_written(n):
                    f.seek(simnand.SPARE_OFF + n * simnand.SPARE)
                    sp = f.read(simnand.SPARE)
                pages[n] = (nand.page(n), sp)
    return pages, simnand.SPARE


def main():
    p = argparse.ArgumentParser(allow_abbrev=False)
    p.add_argument('source')
    p.add_argument('blocks', type=blocks_arg)
    p.add_argument('-o', required=True)
    a = p.parse_args()
    with open(a.source, 'rb') as f:
        backup = f.read(8) == b'JNSBKUP1'
    pages, spare = (from_backup if backup else from_flash)(a.source, a.blocks)
    out = bytearray()
    entries = 0
    for b in a.blocks:
        if pages[b * PAGES_PER_BLOCK][1][0] != 0xff:
            die(f'block {b} is marked bad in {a.source}')
        held = 0
        for i in range(PAGES_PER_BLOCK):
            data, sp = pages[b * PAGES_PER_BLOCK + i]
            if data == b'\xff' * PAGE and sp == b'\xff' * spare:
                continue
            out += struct.pack('<HH', b, i) + data + sp
            held += 1
        if not held:
            out += struct.pack('<HH', b, ERASE_ONLY)
        entries += max(held, 1)
        print(f'nandput: block {b}: {held} pages' if held else f'nandput: block {b}: erased')
    with open(a.o, 'wb') as f:
        f.write(b'JNSPUT01' + struct.pack('<III', PAGE, spare, entries) + out)
    print(f'nandput: {len(a.blocks)} blocks, {entries} entries, into {a.o}')


if __name__ == '__main__':
    main()
