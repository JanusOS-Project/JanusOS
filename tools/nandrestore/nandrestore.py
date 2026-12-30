#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The whole chip put back as a backup of it has it, for development, through nandrestore
# (main.c) running on the watch, loaded over the debug UART (tools/ramboot/):
#
#   nandrestore.py BACKUP --port /dev/ttyUSB0 [--baud 1000000] [--write]
#
# BACKUP is JBM's backup of the chip, a .jnsbk of version 1 (tools/AGENTS.md, "Backup file
# format"), its pages' spare bytes past the chip's own all 0xff if it has more, the chip's data
# alone, a raw read of it with no spare bytes, or a simulator's flash file
# (tools/simnand.py). Each block of the chip is compared with the
# backup's by its CRC-32; only those that differ are sent and written, the others first, then
# block 0, the table at 0x0, and block 1, the backup table the boot loader goes by while it
# reads right, last: a cut leaves the boot loader on the table it went by. Blocks
# 2 to 5, the boot loader, are never written: if one differs, nothing is, and that is
# said. A block marked bad in the backup is left as it is, and so is one the backup has no right
# copy of, a page of it that did not read; then blocks 0 and 1 are not written either, as the
# tables they hold would point at what was not put back, and that is said. nandrestore itself
# erases no block the chip has marked bad. Without --write the blocks that differ are only
# listed, in the order they would be written, and nandrestore is sent none; with it they are
# written, and then the chip is compared with the backup again.
#
# A backup of the data alone is read and put back as its data, its pages' spare bytes 0xff: the
# chip makes its own as it writes, so they are not compared, neither as the blocks are looked
# for nor as the chip is compared after (nandrestore's "data only"). It has no bad mark of the
# chip's, so the chip's own stands, and its blocks are left as they are. Any other backup is
# compared by its pages' data and spare bytes.
#
# Exits 0 once the chip is as the backup has it (or, without --write, after the list), 1 if it
# is not, 2 if blocks 2 to 5 differ, 3 if the line went (as at a power cut).
#
# --damage B, for its test: block B's bytes sent wrong the first time, to be sent again.
# --sums FILE: the chip's blocks as they were before anything was written, a line each, the block
# and its CRC-32, or "bad", to compare two states of the chip by.
#
# Two other things, from the same backup and with no image made here, for trying a watch out on
# another of its slots:
#
#   --block-map SRC:DST:N[,SRC:DST:N...]  blocks copied: N of the backup's from SRC into the
#                                         chip's from DST, each read back as written
#   --run-slot A|B                        the backup's backup table (block 1) too, its
#                                         running_imgs[HCPU] to that slot's image header and its
#                                         state to that slot, as the watch's own update writes
#                                         it: the boot loader then runs that slot
#
# The blocks are written in the map's order but for block 0, if it is in the map, and block 1
# last, so that a cut leaves the boot loader on the table it went by. A map that writes inside the
# partition of the slot to run must start at the partition and cover it, else nothing is written.
#
#   --whole --run-slot A|B                the whole chip put back as the backup has it, but for
#                                         its backup table, set to run that slot as above: a
#                                         backup whose table runs a slot not to be started
# --sums is written before anything is, from either mode.

import argparse
import os
import re
import struct
import sys
import time
import zlib

# Where the flash is on MPI2's system bus (boot/include/boot/ftab.h), the table's magic, and
# the partitions of the two code slots in it
NAND_BASE = 0x62000000
FTAB_MAGIC = 0x53454346
FTAB_MAGIC_AT = 0x3000
IMG_OFFSET = 0x1000
IMG_SIZE = 512
RUNNING_AT = 0x2C00
CORE_HCPU = 2
PARTS = {'A': 4, 'B': 8}

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import simnand  # noqa: E402

PROTECTED = range(2, 6)
CHUNK = 4096
TRIES = 3
QUIET = 3


class Gone(Exception):
    pass


class Fail(Exception):
    pass


class Line:
    """nandrestore's line: its answers, the text after "nandrestore: " of its log lines"""

    def __init__(self, a):
        self.buf = b''
        import serial
        self.port = serial.Serial(a.port, a.baud, timeout=0.05, exclusive=True)

    def answer(self, timeout=60):
        end = time.monotonic() + timeout
        while True:
            while b'\n' in self.buf:
                line, self.buf = self.buf.split(b'\n', 1)
                m = re.search(r'nandrestore: (.*)$', line.decode(errors='replace').rstrip('\r'))
                if m:
                    return m.group(1)
            if time.monotonic() > end:
                raise Gone()
            self.buf += self.port.read(4096)

    def send(self, data):
        try:
            self.port.write(data)
            self.port.flush()
        except (BrokenPipeError, OSError):
            raise Gone()

    def close(self):
        self.port.close()


# What backup_blocks() has for a block it does not give
UNREAD = 'unread'
BAD = 'bad'


def backup_blocks(path, ppb, page, spare, blocks):
    """Each block's bytes, its pages' data and spare bytes in turn, and whether the backup is the
    chip's data alone, its spare bytes to be made by the chip; UNREAD for one the backup has no
    right copy of, BAD for one marked bad in it"""
    with open(path, 'rb') as f:
        magic = f.read(16)
    if magic.startswith(b'JNSBKUP1'):
        return from_jnsbk(path, ppb, page, spare, blocks), False
    # A raw read of the chip's data has no spare bytes: a page is its data, the file the whole chip
    if os.path.getsize(path) == blocks * ppb * page:
        return from_raw(path, ppb, page, spare, blocks), True
    return from_flash(path, ppb, page, spare, blocks), False


def from_raw(path, ppb, page, spare, blocks):
    """The chip's data as a raw read of it holds it: pages' data one after another, no spare"""
    out = []
    with open(path, 'rb') as f:
        for b in range(blocks):
            data = []
            for i in range(ppb):
                d = f.read(page)
                if len(d) != page:
                    raise Fail(f'{path} stops at block {b}, page {i}')
                data.append(d + b'\xff' * spare)
            out.append(b''.join(data))
    return out


def from_jnsbk(path, ppb, page, spare, blocks):
    head = struct.Struct('<8sI4I')
    rec = struct.Struct('<IBBHHHI')
    out = []
    with open(path, 'rb') as f:
        magic, version, bpage, bspare, bppb, bblocks = head.unpack(f.read(head.size))
        # A JBM before the driver read only the chip's own spare bytes took 128 of them,
        # the rest 0xff: those are let by
        if version != 1 or (bpage, bppb, bblocks) != (page, ppb, blocks) or bspare < spare:
            raise Fail(f'{path} is not a backup of this chip: pages of {bpage}+{bspare}, '
                       f'{bppb} a block, {bblocks} blocks')
        # The pages one after the other, each as long as its own lengths say: one that did not
        # read has none
        f.seek(64)
        for b in range(blocks):
            data, state = [], None
            for i in range(ppb):
                n = b * ppb + i
                r = f.read(rec.size)
                if len(r) != rec.size:
                    raise Fail(f'{path} stops at page {n}')
                no, flags, _, dlen, slen, _, crc = rec.unpack(r)
                d, s = f.read(dlen), f.read(slen)
                if no != n or len(d) != dlen or len(s) != slen or zlib.crc32(d + s) != crc:
                    raise Fail(f'{path}: page {n} is damaged')
                if slen == bspare and s[spare:] != b'\xff' * (bspare - spare):
                    raise Fail(f'{path}: page {n} has spare bytes past the chip\'s {spare}')
                if flags & 1:
                    state = BAD
                elif (dlen, slen) != (page, bspare) or flags & 6:
                    state = state or UNREAD
                data.append(d + s[:spare])
            out.append(state or b''.join(data))
    return out


def from_flash(path, ppb, page, spare, blocks):
    out = []
    simnand.geometry(page, spare, ppb, blocks)
    with open(path, 'rb') as f:
        nand = simnand.Nand(f, path)
        odd = {o[0] for o in nand.odd[:nand.odd_count]}
        for b in range(blocks):
            if nand.mark(b) != 0xff:
                out.append(BAD)
                continue
            data, good = [], True
            for i in range(ppb):
                n = b * ppb + i
                sp = b'\xff' * spare
                if nand.is_written(n):
                    f.seek(simnand.SPARE_OFF + n * spare)
                    sp = f.read(spare)
                good &= n not in odd
                data.append(nand.page(n) + sp)
            out.append(b''.join(data) if good else UNREAD)
    return out


def sums(line, blocks):
    line.send(f'sums 0 {blocks}\n'.encode())
    out = {}
    while len(out) < blocks:
        m = re.fullmatch(r'sum (\d+) ([0-9a-f]{8}|bad)', line.answer())
        if m:
            out[int(m.group(1))] = None if m.group(2) == 'bad' else int(m.group(2), 16)
    return out


def chip_marks(line, blocks):
    """The blocks the chip has marked bad"""
    line.send(f'marks 0 {blocks}\n'.encode())
    bad, seen = set(), set()
    while len(seen) < blocks:
        m = re.fullmatch(r'mark (\d+) (bad|ok|unread)', line.answer())
        if m:
            b = int(m.group(1))
            seen.add(b)
            if m.group(2) == 'bad':
                bad.add(b)
            elif m.group(2) == 'unread':
                raise Fail(f'block {b}: its bad mark does not read')
    return bad


def block_crc(data, page, spare, ppb, data_only):
    """The CRC-32 nandrestore answers for the block with: its pages' data and spare bytes, or
    its data alone for a backup of the data alone"""
    if not data_only:
        return zlib.crc32(data)
    crc, stride = 0, page + spare
    for i in range(ppb):
        crc = zlib.crc32(data[i * stride:i * stride + page], crc)
    return crc


def differing(want, have, page, spare, ppb, data_only):
    return [b for b, data in enumerate(want)
            if isinstance(data, bytes)
            and have.get(b) != block_crc(data, page, spare, ppb, data_only)]


def set_data_only(line, on):
    """nandrestore told to compare the data alone, or data and spare bytes again"""
    line.send(b'data only\n' if on else b'data all\n')
    want = 'data only' if on else 'data all'
    a = line.answer()
    if a != want:
        raise Fail(f'nandrestore did not take "{want}": {a}')


def drain(line):
    """What the line still has, a block's bytes cut short or nandrestore's answers to them,
    read away, and a line end sent, so that the next command is a line of its own"""
    line.send(b'\n')
    # Longer than nandrestore waits for a block's bytes before it says they stopped
    end = time.monotonic() + QUIET
    while time.monotonic() < end:
        if line._read():
            end = time.monotonic() + QUIET
    line.buf = b''


def put(line, b, data, damage=False):
    """Block b written, or found as the backup has it. With damage, its bytes sent wrong the
    first time"""
    for _ in range(TRIES):
        line.send(f'put {b} {zlib.crc32(data):08x}\n'.encode())
        a = line.answer()
        if a.startswith(f'put {b} refused'):
            raise Fail(a)
        if a != f'put {b} send':
            raise Fail(f'block {b}: {a}')
        for off in range(0, len(data), CHUNK):
            chunk = data[off:off + CHUNK]
            if damage and off == 0:
                chunk = bytes([chunk[0] ^ 1]) + chunk[1:]
                damage = False
            line.send(chunk)
            got = line.answer()
            if got != f'got {min(off + CHUNK, len(data))}':
                break
        else:
            got = line.answer()
        if got in (f'put {b} written', f'put {b} same'):
            return
        if got.startswith(f'put {b} failed'):
            raise Fail(got)
        print(f'nandrestore: block {b}: {got}, sent again')
        drain(line)
    raise Fail(f'block {b} did not come across in {TRIES} tries')


def restore(a, line):
    # On the serial line nandrestore may have started before this opened it: asked again
    line.send(b'\ninfo\n')
    m = re.fullmatch(r'ready (\d+) (\d+) (\d+) (\d+)', line.answer())
    if not m:
        raise Fail('nandrestore did not start')
    blocks, ppb, page, spare = map(int, m.groups())
    want, only_data = backup_blocks(a.backup, ppb, page, spare, blocks)
    chip_bad = set()
    if only_data:
        set_data_only(line, True)
        # A backup of the data alone has no bad mark: the chip's stands, and its blocks are
        # left as they are
        chip_bad = chip_marks(line, blocks)
        for b in chip_bad:
            want[b] = BAD
    if a.run_slot:
        if not isinstance(want[1], bytes):
            raise Fail('block 1 of the backup cannot be set to run a slot: it has no right copy')
        want[1] = run_slot_table(want, a.run_slot, page, spare)
    for b, data in enumerate(want):
        if data == UNREAD:
            print(f'nandrestore: block {b}: the backup has no right copy of it, left as it is')
        elif data == BAD:
            where = 'on the chip' if b in chip_bad else 'in the backup'
            print(f'nandrestore: block {b}: marked bad {where}, left as it is')
    unread = [b for b, data in enumerate(want) if data == UNREAD]
    have = sums(line, blocks)
    if a.sums:
        with open(a.sums, 'w') as f:
            f.writelines(f'{b} {"bad" if c is None else f"{c:08x}"}\n' for b, c in sorted(have.items()))
    diff = differing(want, have, page, spare, ppb, only_data)
    print(f'nandrestore: {len(diff)} blocks differ from the backup'
          f'{": " + ",".join(map(str, diff)) if diff else ""}')
    bad = [b for b in diff if b in PROTECTED]
    if bad:
        print(f'nandrestore: blocks {",".join(map(str, bad))} of the vendor\'s boot loader differ '
              f'from the backup: nothing written')
        return 2
    order = [b for b in diff if b > 1]
    tables = [b for b in (0, 1) if b in diff]
    if unread and tables:
        print(f'nandrestore: blocks {",".join(map(str, tables))}, the tables, not to be written: '
              f'the backup has no right copy of blocks {",".join(map(str, unread))}')
    else:
        order += tables
    if not a.write:
        print(f'nandrestore: would write, in this order: {",".join(map(str, order)) or "none"}')
        return 0
    for b in order:
        put(line, b, want[b], b == a.damage)
        print(f'nandrestore: block {b} written')
    left = differing(want, sums(line, blocks), page, spare, ppb, only_data)
    if unread and tables:
        return 1
    if left:
        print(f'nandrestore: blocks {",".join(map(str, left))} still differ')
        return 1
    print('nandrestore: the chip is as the backup has it')
    return 0


def block_map(text):
    """SRC:DST:N, comma separated: N blocks of the backup's from SRC into the chip's from DST"""
    out = []
    for part in text.split(','):
        m = re.fullmatch(r'\s*(\d+):(\d+):(\d+)\s*', part)
        if not m:
            raise argparse.ArgumentTypeError(f'{part}: a map is SRC:DST:N')
        src, dst, n = map(int, m.groups())
        if n < 1:
            raise argparse.ArgumentTypeError(f'{part}: no blocks')
        out.append((src, dst, n))
    return out


def image_addr(part):
    """The flash address of partition part's image header, as running_imgs has it"""
    return NAND_BASE + IMG_OFFSET + (part - 2) * IMG_SIZE


def page_read(block, page, spare, off, size):
    """size bytes of a block's data at off, the block as backup_blocks() has it: its pages'
    data, each followed by the chip's spare bytes"""
    p, at = divmod(off, page)
    start = p * (page + spare) + at
    return block[start:start + size]


def page_write(block, page, spare, off, data):
    """The same, written into a block's bytes, off a page's start as any is"""
    b = bytearray(block)
    p, at = divmod(off, page)
    start = p * (page + spare) + at
    b[start:start + len(data)] = data
    return bytes(b)


def run_slot_table(want, slot, page, spare):
    """The backup's block 1, its backup table, with running_imgs[HCPU] and its state set to
    slot"""
    t = want[1]
    magic = struct.pack('<I', FTAB_MAGIC)
    if page_read(t, page, spare, 0, 4) != magic or \
            page_read(t, page, spare, FTAB_MAGIC_AT, 4) != magic:
        raise Fail('block 1 of the backup is no table, or has no state')
    t = page_write(t, page, spare, RUNNING_AT + 4 * CORE_HCPU,
                   struct.pack('<I', image_addr(PARTS[slot])))
    return page_write(t, page, spare, FTAB_MAGIC_AT + 4, bytes([1 if slot == 'A' else 2]))


def check_map(want, maps, slot, block, page, spare):
    """A map that writes inside slot's partition must write all of it, and from its start: a
    part of one image is none"""
    base, size = struct.unpack('<II', page_read(want[1], page, spare, 4 + 16 * PARTS[slot], 8))
    for _src, dst, n in maps:
        start, end = NAND_BASE + dst * block, NAND_BASE + (dst + n) * block
        if start == base:
            if end < base + size:
                raise Fail(f'{_src}:{dst}:{n}: does not cover slot {slot}\'s partition at '
                           f'0x{base:08x}, 0x{size:x} bytes')
        elif start < base + size and base < end:
            raise Fail(f'{_src}:{dst}:{n}: writes part of slot {slot}\'s partition at '
                       f'0x{base:08x}, not all of it')


def move(a, line):
    line.send(b'\ninfo\n')
    m = re.fullmatch(r'ready (\d+) (\d+) (\d+) (\d+)', line.answer())
    if not m:
        raise Fail('nandrestore did not start')
    blocks, ppb, page, spare = map(int, m.groups())
    block = ppb * page
    want, only_data = backup_blocks(a.backup, ppb, page, spare, blocks)
    if only_data:
        set_data_only(line, True)
    writes, taken = [], set()
    for src, dst, n in a.block_map or []:
        if src + n > blocks or dst + n > blocks:
            raise Fail(f'{src}:{dst}:{n}: past the chip\'s {blocks} blocks')
        for i in range(n):
            b = dst + i
            if b in PROTECTED:
                raise Fail(f'block {b}: the vendor\'s boot loader, never written')
            if b in taken:
                raise Fail(f'block {b}: in the map twice')
            data = want[src + i]
            if not isinstance(data, bytes):
                raise Fail(f'block {src + i}: the backup has no right copy of it')
            taken.add(b)
            writes.append((b, data))
    if a.run_slot:
        if 1 in taken:
            raise Fail('block 1 is in the map and named by --run-slot: give one of them')
        check_map(want, a.block_map or [], a.run_slot, block, page, spare)
        writes.append((1, run_slot_table(want, a.run_slot, page, spare)))
    # Block 0 after the code and block 1, the table the boot loader goes by, last: a cut leaves
    # it on the table it went by
    writes.sort(key=lambda w: (w[0] == 0, w[0] == 1))
    have = sums(line, blocks)
    if a.sums:
        with open(a.sums, 'w') as f:
            f.writelines(f'{b} {"bad" if c is None else f"{c:08x}"}\n'
                         for b, c in sorted(have.items()))
    todo = [(b, d) for b, d in writes
            if have.get(b) != block_crc(d, page, spare, ppb, only_data)]
    print(f'nandrestore: {len(todo)} of {len(writes)} blocks differ'
          f'{": " + ",".join(str(b) for b, _ in todo) if todo else ""}')
    if not a.write:
        print(f'nandrestore: would write, in this order: '
              f'{",".join(str(b) for b, _ in todo) or "none"}')
        return 0
    for b, data in todo:
        put(line, b, data)
        print(f'nandrestore: block {b} written')
    after = sums(line, blocks)
    wrong = [b for b, data in writes
             if after.get(b) != block_crc(data, page, spare, ppb, only_data)]
    if wrong:
        print(f'nandrestore: blocks {",".join(map(str, wrong))} do not read back as sent')
        return 1
    print('nandrestore: the blocks read back as sent')
    return 0


def main():
    p = argparse.ArgumentParser()
    p.add_argument('backup')
    p.add_argument('--port', required=True)
    p.add_argument('--baud', type=int, default=1000000)
    p.add_argument('--write', action='store_true')
    p.add_argument('--damage', type=int)
    p.add_argument('--sums')
    p.add_argument('--block-map', type=block_map)
    p.add_argument('--run-slot', choices=('A', 'B'))
    p.add_argument('--whole', action='store_true')
    a = p.parse_args()
    if a.whole and (a.block_map or not a.run_slot):
        p.error('--whole goes with --run-slot, and without --block-map')
    line = Line(a)
    try:
        rc = move(a, line) if a.block_map or (a.run_slot and not a.whole) else restore(a, line)
        line.send(b'end\n')
        try:
            line.answer(10)
        except Gone:
            pass
    except Gone:
        print('nandrestore: the line went')
        rc = 3
    except Fail as e:
        print(f'nandrestore: {e}')
        rc = 1
    line.close()
    return rc


if __name__ == '__main__':
    sys.exit(main())
