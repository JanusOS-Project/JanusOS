#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A backup of the whole chip with the length of a code slot's image changed in the table at 0x0,
# for nandrestore.py to put back: on a watch a JBM of before 0.0.1 took over, which wrote that
# table, before JBM's slot was 2 MB, the table made to have the boot loader copy the whole slot. No
# JBM writes it now (docs/architecture/boot-manager.md):
#
#   setlen.py BACKUP OUT --slot A|B --length BYTES
#
# BACKUP and OUT are .jnsbk files of version 1 (tools/AGENTS.md, "Backup file format"). Only
# the page of block 0 with the slot's image header changes, its CRC with it; the slot is
# partition 4 (A) or 8 (B), its image header at 0x1000 + 512 * (partition - 2), its length that
# header's first word (tools/gen_ftab.py). Refused if the table is not there, the length is
# more than the slot's partition, or BYTES is the length it already has.

import argparse
import struct
import sys
import zlib

HEAD = struct.Struct('<8sI4I')
REC = struct.Struct('<IBBHHHI')
MAGIC = 0x53454346
PARTS = {'A': 4, 'B': 8}


def main():
    p = argparse.ArgumentParser()
    p.add_argument('backup')
    p.add_argument('out')
    p.add_argument('--slot', choices=PARTS, required=True)
    p.add_argument('--length', type=lambda s: int(s, 0), required=True)
    a = p.parse_args()
    with open(a.backup, 'rb') as f:
        data = bytearray(f.read())
    magic, version, page, spare, _, _ = HEAD.unpack_from(data)
    if magic != b'JNSBKUP1' or version != 1:
        sys.exit(f'setlen: {a.backup} is not a backup of a whole chip')
    part = PARTS[a.slot]
    header = 0x1000 + 512 * (part - 2)
    # The records of block 0's first pages, one after the other, each as long as its lengths
    off, pages = 64, []
    while len(pages) <= header // page:
        no, flags, _, dlen, slen, _, crc = REC.unpack_from(data, off)
        if no != len(pages) or (dlen, slen) != (page, spare) or flags & 7 or \
                zlib.crc32(data[off + REC.size:off + REC.size + dlen + slen]) != crc:
            sys.exit(f'setlen: page {len(pages)} of the table is not in the backup as read')
        pages.append(off)
        off += REC.size + dlen + slen
    body = lambda n: pages[n] + REC.size
    if struct.unpack_from('<I', data, body(0))[0] != MAGIC:
        sys.exit('setlen: no table at 0x0')
    size = struct.unpack_from('<I', data, body(0) + 4 + 16 * part + 4)[0]
    if a.length > size:
        sys.exit(f'setlen: {a.length} bytes, more than partition {part} holds, {size}')
    at = body(header // page) + header % page
    was = struct.unpack_from('<I', data, at)[0]
    if was == a.length:
        sys.exit(f'setlen: slot {a.slot}\'s image is {was} bytes already')
    struct.pack_into('<I', data, at, a.length)
    n = header // page
    struct.pack_into('<I', data, pages[n] + REC.size - 4,
                     zlib.crc32(data[body(n):body(n) + page + spare]))
    with open(a.out, 'wb') as f:
        f.write(data)
    print(f'setlen: slot {a.slot}, partition {part}: {was} bytes, now {a.length}')


if __name__ == '__main__':
    main()
