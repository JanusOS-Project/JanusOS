#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The simulator's fake NAND file (drivers/include/drivers/sim_nand_file.h) from the host, for
# tests and scripts, with the board not running:
#
#   simnand.py FLASH new
#       FLASH made a new fake NAND, all erased, whatever it was: a chip as it leaves the factory,
#       before anything has made sifli_bbm's table on it
#   simnand.py FLASH table
#       sifli_bbm's table made on it, with no block swapped, as a board makes it on a chip with no
#       bad blocks: for a board that makes none (CONFIG_FLASH_NAND_BBM_MAKE_TABLE)
#   simnand.py FLASH bad B [B...]
#       blocks B bad from the factory, as the board's devicetree's factory-bad-blocks has them:
#       worn out and marked, so that the table made after is made with them
#   simnand.py FLASH wear B [B...]
#       blocks B worn out, not marked: their next erases and writes fail, as a block that goes
#       bad in use
#   simnand.py FLASH import BACKUP
#       the whole chip from JBM's backup of it, a .jnsbk of version 1
#       (tools/AGENTS.md, "Backup file format"): each page's data and spare bytes, the rest
#       of a smaller spare 0xff; a page all 0xff left erased, one that did not read cut off as
#       it was written, a block marked bad worn out
#   simnand.py FLASH chip KIND
#       the chip the fake NAND plays from its next start on, what the file holds staying: known,
#       the watch's; unlisted, one not in the watch's driver's table, only read but for the block
#       unlocked for the way back; unlisted-large, such a one with blocks twice the board's;
#       no-size, one that does not tell its size
#   simnand.py FLASH info
#       how it stands: pages written, blocks worn out and marked bad, odd pages, a cut armed
#   simnand.py FLASH read OFF LEN [OUT]
#       LEN bytes of the chip's data from OFF, as the chip holds them, a page not written 0xff
#       (no ECC: bits made wrong are not in the file); to OUT, or as hex
#   simnand.py FLASH write OFF IN
#       the bytes of IN at OFF, whole pages: each block they are in erased and its pages written,
#       but for those all 0xff, as the board would, the pages of it outside IN as they were;
#       what was odd about them goes
#   simnand.py FLASH tear OFF
#       the page of OFF does not read from now on, its bytes as they are: one whose write a cut
#       ended at the last of them
#   simnand.py FLASH cut N [write|erase] [at OFF LEN] [stop|wrong [BYTE]|fail]
#       arm a power cut for the board's next start: in the middle of the Nth write or erase from
#       its start, of those only, of the chip's bytes from OFF only; then the board starts over,
#       or with stop QEMU exits with status 1. The board takes it as it
#       starts and clears it, so it cuts once. "cut off" takes it back. With wrong, no cut: the
#       Nth write goes in wrong, the chip saying it is done, its page's byte BYTE, the first
#       without one, read back with its bits turned, and no error; with fail, the Nth write or
#       erase fails, its block worn out from then on
#
# OFF and LEN are bytes of the chip, 0x for hex. But for new, FLASH must be a fake NAND already:
# new, the simulator, or ports/host's sysflash tool, make it one.
#
# --geometry PAGE,SPARE,PAGES,BLOCKS, anywhere on the line, is for a chip of another shape than
# the watch's: bytes and spare bytes a page, pages a block, blocks. A file is only read by the geometry it was made with.

import struct
import sys
import zlib

MAGIC = b'JanusOS fakeNAND'
VERSION = 1
# magic, version, page, spare, pages a block, blocks, odd count
HEAD = struct.Struct('<16s6I')
# struct sim_nand_cut: n; filter: kind, pad[3], first, pages; stop, pad[3]
CUT = struct.Struct('<IB3xIIBxH')
ODD = struct.Struct('<I4BB3x')
ODD_PAGES = 128
KINDS = {'write': 1, 'erase': 2}
# enum sim_nand_chip
CHIPS = ('known', 'unlisted', 'unlisted-large', 'no-size')
# sifli_bbm.h, Sifli_NandBBM: magic; version, its top bit which of the two copies; blocks swapped,
# spare ones free, the first of them, the first spare block; the CRC of these, and of the table
BBM_HEAD = struct.Struct('<2I4H')
BBM_CRCS = struct.Struct('<2I')
BBM_MAGIC = 0x5366424d
BBM_ENTRY, BBM_ENTRIES = 4, 124


def geometry(page, spare, ppb, blocks):
    """The chip's shape, and the file's layout by it (sim_nand_file.h)."""
    global PAGE, SPARE, PAGES_PER_BLOCK, BLOCKS, PAGES, SIZE, SPARE_OFF, META_OFF, CUT_OFF
    global CHIP_OFF, WORN_OFF, WRITTEN_OFF, ODD_OFF, META_SIZE
    PAGE, SPARE, PAGES_PER_BLOCK, BLOCKS = page, spare, ppb, blocks
    PAGES = PAGES_PER_BLOCK * BLOCKS
    SIZE = PAGES * PAGE
    SPARE_OFF = SIZE
    META_OFF = SPARE_OFF + PAGES * SPARE
    CUT_OFF = META_OFF + HEAD.size
    CHIP_OFF = CUT_OFF + CUT.size
    WORN_OFF = META_OFF + 64
    WRITTEN_OFF = WORN_OFF + BLOCKS // 8
    ODD_OFF = WRITTEN_OFF + PAGES // 8
    META_SIZE = 64 + BLOCKS // 8 + PAGES // 8 + ODD_PAGES * ODD.size


# The watch's
geometry(2048, 128, 64, 1024)


def die(msg):
    sys.exit(f'simnand: {msg}')


def number(s):
    try:
        return int(s, 0)
    except ValueError:
        die(f'{s} is not a number')


class Nand:
    def __init__(self, f, path):
        self.f = f
        self.f.seek(META_OFF)
        head = HEAD.unpack(self.f.read(HEAD.size))
        if head[0] != MAGIC or head[1:6] != (VERSION, PAGE, SPARE, PAGES_PER_BLOCK, BLOCKS):
            die(f'{path} is not a fake NAND')
        self.odd_count = head[6]
        self.f.seek(WORN_OFF)
        self.worn = bytearray(self.f.read(BLOCKS // 8))
        self.written = bytearray(self.f.read(PAGES // 8))
        self.odd = [ODD.unpack(self.f.read(ODD.size)) for _ in range(ODD_PAGES)]

    def reads(self, n):
        """Whether the ECC gives page n: not one a cut tore, or a write that failed."""
        return not any(o[0] == n and o[5] for o in self.odd[:self.odd_count])

    def is_written(self, n):
        return self.written[n // 8] >> (n % 8) & 1

    def page(self, n):
        if not self.is_written(n):
            return b'\xff' * PAGE
        self.f.seek(n * PAGE)
        return self.f.read(PAGE).ljust(PAGE, b'\0')

    def mark(self, b):
        n = b * PAGES_PER_BLOCK
        if not self.is_written(n):
            return 0xff
        self.f.seek(SPARE_OFF + n * SPARE)
        return self.f.read(1)[0]


def new(path):
    with open(path, 'wb') as f:
        f.truncate(META_OFF + META_SIZE)
        f.seek(META_OFF)
        f.write(HEAD.pack(MAGIC, VERSION, PAGE, SPARE, PAGES_PER_BLOCK, BLOCKS, 0))


def table(nand):
    if any(nand.mark(b) != 0xff for b in range(BLOCKS)):
        die('the table of a chip with bad blocks is the board\'s to make')
    spare = BLOCKS // 32
    for copy in range(2):
        head = BBM_HEAD.pack(BBM_MAGIC, copy << 31 | 1, 0, spare - 4, BLOCKS - 1, BLOCKS - spare)
        crcs = BBM_CRCS.pack(zlib.crc32(head), zlib.crc32(bytes(BBM_ENTRY * (spare - 4))))
        put(nand, (BLOCKS - spare + copy) * PAGES_PER_BLOCK * PAGE,
            head + crcs + bytes(BBM_ENTRY * BBM_ENTRIES))


def swaps(nand):
    """sifli_bbm's table: its version, and the spare block each block swapped is at, as sifli_bbm
    finds it when it starts, the newer of the two copies; None on a chip it would make one on."""
    first = BLOCKS - BLOCKS // 32
    looked = [b for b in range(first, BLOCKS)
              if nand.mark(b) == 0xff and nand.reads(b * PAGES_PER_BLOCK)][:4]
    found, copies = (0, {}), set()
    for b in looked:
        for n in range(b * PAGES_PER_BLOCK, (b + 1) * PAGES_PER_BLOCK):
            page = nand.page(n)
            if not nand.reads(n):
                continue
            head = BBM_HEAD.unpack_from(page)
            if head[0] != BBM_MAGIC:
                break
            if n % PAGES_PER_BLOCK == 0:
                copies.add(head[1] >> 31)
            version = head[1] & 0x7fffffff
            if BBM_CRCS.unpack_from(page, BBM_HEAD.size)[0] == \
                    zlib.crc32(page[:BBM_HEAD.size]) and version > found[0]:
                pairs = struct.unpack_from(f'<{2 * BBM_ENTRIES}H', page,
                                           BBM_HEAD.size + BBM_CRCS.size)
                found = version, {a: b for a, b in zip(pairs[::2], pairs[1::2]) if a}
    return found if len(looked) == 4 and copies == {0, 1} else None


def wear(nand, blocks):
    for b in blocks:
        if not 0 <= b < BLOCKS:
            die(f'block {b} is not in the chip')
        nand.worn[b // 8] |= 1 << (b % 8)
    nand.f.seek(WORN_OFF)
    nand.f.write(nand.worn)


def bad(nand, blocks):
    f = nand.f
    wear(nand, blocks)
    for b in blocks:
        # The mark, the first spare byte of the block's first page; the page all 0xff if it
        # was not written
        n = b * PAGES_PER_BLOCK
        if not nand.is_written(n):
            nand.written[n // 8] |= 1 << (n % 8)
            f.seek(n * PAGE)
            f.write(b'\xff' * PAGE)
            f.seek(SPARE_OFF + n * SPARE)
            f.write(b'\xff' * SPARE)
        f.seek(SPARE_OFF + n * SPARE)
        f.write(b'\0')
    f.seek(WORN_OFF)
    f.write(nand.worn)
    f.write(nand.written)


def import_backup(nand, path):
    head = struct.Struct('<8sI4I')
    rec = struct.Struct('<IBBHHHI')
    with open(path, 'rb') as b:
        magic, version, page, spare, ppb, blocks = head.unpack(b.read(head.size))
        if magic != b'JNSBKUP1' or version != 1 or (page, ppb, blocks) != \
                (PAGE, PAGES_PER_BLOCK, BLOCKS) or spare > SPARE:
            die(f'{path} is not a backup of a whole chip of this one\'s')
        b.seek(64)
        f = nand.f
        odd = []
        worn = bytearray(BLOCKS // 8)
        for n in range(PAGES):
            no, flags, _, dlen, slen, _, crc = rec.unpack(b.read(rec.size))
            data, sp = b.read(dlen), b.read(slen)
            if no != n or (dlen, slen) not in ((0, 0), (PAGE, spare)) or \
                    zlib.crc32(data + sp) != crc:
                die(f'{path}: page {n} is not as it should be')
            if flags & 6 or dlen == 0:
                odd.append(n)
            if flags & 1:
                worn[n // PAGES_PER_BLOCK // 8] |= 1 << (n // PAGES_PER_BLOCK % 8)
            if data == b'\xff' * PAGE and sp == b'\xff' * slen and not flags & 6:
                nand.written[n // 8] &= ~(1 << (n % 8)) & 0xff
                continue
            nand.written[n // 8] |= 1 << (n % 8)
            f.seek(n * PAGE)
            f.write(data.ljust(PAGE, b'\xff'))
            f.seek(SPARE_OFF + n * SPARE)
            f.write(sp.ljust(SPARE, b'\xff'))
    if len(odd) > ODD_PAGES:
        die(f'{path}: {len(odd)} pages did not read, more than the file keeps')
    nand.odd_count = len(odd)
    nand.odd = [(n, 0, 0, 0, 0, 1) for n in odd] + [(0, 0, 0, 0, 0, 0)] * (ODD_PAGES - len(odd))
    nand.worn = worn
    f.seek(WORN_OFF)
    f.write(nand.worn)
    f.write(nand.written)
    for o in nand.odd:
        f.write(ODD.pack(*o))
    f.seek(META_OFF + HEAD.size - 4)
    f.write(struct.pack('<I', nand.odd_count))
    print(f'{PAGES} pages, {len(odd)} that did not read')


def chip(nand, kind):
    if kind not in CHIPS:
        die('chip ' + '|'.join(CHIPS))
    nand.f.seek(CHIP_OFF)
    nand.f.write(bytes([CHIPS.index(kind)]))


def info(nand):
    f = nand.f
    f.seek(CHIP_OFF)
    kind = f.read(1)[0]
    if kind:
        print(f'plays a chip {CHIPS[kind]}')
    f.seek(CUT_OFF)
    n, kind, first, pages, stop, wrong = CUT.unpack(f.read(CUT.size))
    written = sum(x.bit_count() for x in nand.written)
    worn = sum(x.bit_count() for x in nand.worn)
    marked = sum(nand.mark(b) != 0xff for b in range(BLOCKS))
    print(f'pages written {written}, blocks worn out {worn}, marked bad {marked}, '
          f'odd pages {nand.odd_count}')
    if n:
        what = {1: 'write', 2: 'erase'}.get(kind, 'write or erase')
        where = f' of pages {first} to {first + pages - 1}' if pages else ''
        if stop == 2:
            print(f'a write gone wrong armed: write {n}{where}, its byte {wrong}')
        elif stop == 3:
            print(f'a block gone bad armed: {what} {n}{where}')
        else:
            print(f'a power cut armed: {what} {n}{where}, then the board '
                  f'{"stops" if stop else "starts over"}')
    else:
        print('no power cut armed')


def read(nand, off, length, out):
    data = bytearray()
    for n in range(off // PAGE, (off + length + PAGE - 1) // PAGE):
        data += nand.page(n)
    data = bytes(data[off % PAGE:off % PAGE + length])
    if out:
        with open(out, 'wb') as f:
            f.write(data)
    else:
        for i in range(0, len(data), 32):
            print(f'{off + i:08x} {data[i:i + 32].hex(" ")}')


def write(nand, off, path):
    with open(path, 'rb') as f:
        put(nand, off, f.read())


def put(nand, off, data):
    block = PAGE * PAGES_PER_BLOCK
    if off % PAGE or off + len(data) > SIZE:
        die('the bytes go at the start of a page, and inside the chip')
    data += b'\xff' * (-len(data) % PAGE)
    # The rest of the blocks as they are
    head = b''.join(nand.page(n) for n in range(off // block * PAGES_PER_BLOCK, off // PAGE))
    end = off + len(data)
    tail = b''.join(nand.page(n) for n in range(end // PAGE, -(-end // block) * PAGES_PER_BLOCK))
    data = head + data + tail
    off -= len(head)
    f = nand.f
    for b0 in range(off // block, (off + len(data)) // block):
        part = data[b0 * block - off:(b0 + 1) * block - off]
        for i in range(PAGES_PER_BLOCK):
            n = b0 * PAGES_PER_BLOCK + i
            page = part[i * PAGE:(i + 1) * PAGE]
            on = page != b'\xff' * PAGE
            if on:
                nand.written[n // 8] |= 1 << (n % 8)
                f.seek(n * PAGE)
                f.write(page)
                f.seek(SPARE_OFF + n * SPARE)
                f.write(b'\xff' * SPARE)
            else:
                nand.written[n // 8] &= ~(1 << (n % 8)) & 0xff
        set_odd(nand, [o for o in nand.odd[:nand.odd_count]
                       if not b0 * PAGES_PER_BLOCK <= o[0] < (b0 + 1) * PAGES_PER_BLOCK])
    f.seek(WRITTEN_OFF)
    f.write(nand.written)


def tear(nand, off):
    n = off // PAGE
    if not 0 <= n < PAGES or not nand.is_written(n):
        die(f'no page is written at {off:#x}')
    odd = [o for o in nand.odd[:nand.odd_count] if o[0] != n]
    if len(odd) == ODD_PAGES:
        die('more odd pages than the file keeps')
    odd.append((n, 0, 0, 0, 0, 1))
    set_odd(nand, odd)


def set_odd(nand, odd):
    f = nand.f
    nand.odd_count = len(odd)
    nand.odd = odd + [(0, 0, 0, 0, 0, 0)] * (ODD_PAGES - len(odd))
    f.seek(ODD_OFF)
    for o in nand.odd:
        f.write(ODD.pack(*o))
    f.seek(META_OFF + HEAD.size - 4)
    f.write(struct.pack('<I', nand.odd_count))


def cut(nand, args):
    if not args:
        die('cut N|off [write|erase] [at OFF LEN] [stop|wrong [BYTE]|fail]')
    n = 0 if args[0] == 'off' else number(args[0])
    if args[0] != 'off' and n <= 0:
        die('N is from 1')
    kind = first = pages = stop = wrong = 0
    rest = args[1:]
    while rest:
        w = rest.pop(0)
        if w in KINDS:
            kind = KINDS[w]
        elif w == 'stop':
            stop = 1
        elif w == 'wrong':
            stop = 2
            if rest and rest[0][0].isdigit():
                wrong = number(rest.pop(0))
                if wrong >= PAGE:
                    die(f'BYTE is of a page of {PAGE}')
        elif w == 'fail':
            stop = 3
        elif w == 'at' and len(rest) >= 2:
            o, length = number(rest.pop(0)), number(rest.pop(0))
            if length <= 0:
                die('LEN is from 1')
            first = o // PAGE
            pages = (o + length + PAGE - 1) // PAGE - first
        else:
            die(f'{w}: expected write, erase, at OFF LEN, stop, wrong, wrong BYTE or fail')
    nand.f.seek(CUT_OFF)
    nand.f.write(CUT.pack(n, kind, first, pages, stop, wrong))


def main(argv):
    if '--geometry' in argv:
        i = argv.index('--geometry')
        if i + 1 >= len(argv):
            die('--geometry PAGE,SPARE,PAGES,BLOCKS')
        g = [number(v) for v in argv[i + 1].split(',')]
        if len(g) != 4 or min(g) <= 0 or g[3] % 8:
            die('--geometry PAGE,SPARE,PAGES,BLOCKS, BLOCKS a multiple of 8')
        geometry(*g)
        argv = argv[:i] + argv[i + 2:]
    if len(argv) < 3:
        die('usage: simnand.py FLASH new|table|bad B...|wear B...|import BACKUP|info|read OFF LEN [OUT]|write OFF IN|chip KIND|tear OFF|cut N ...')
    try:
        if argv[2] == 'new' and len(argv) == 3:
            new(argv[1])
            return
        with open(argv[1], 'r+b') as f:
            run(Nand(f, argv[1]), argv[2], argv[3:])
    except OSError as e:
        die(str(e))


def run(nand, cmd, args):
    if cmd == 'table' and not args:
        table(nand)
    elif cmd == 'bad' and args:
        bad(nand, [number(a) for a in args])
    elif cmd == 'wear' and args:
        wear(nand, [number(a) for a in args])
    elif cmd == 'import' and len(args) == 1:
        import_backup(nand, args[0])
    elif cmd == 'info' and not args:
        info(nand)
    elif cmd == 'read' and len(args) in (2, 3):
        off, length = number(args[0]), number(args[1])
        if off < 0 or length <= 0 or off + length > SIZE:
            die('past the chip')
        read(nand, off, length, args[2] if len(args) == 3 else None)
    elif cmd == 'write' and len(args) == 2:
        write(nand, number(args[0]), args[1])
    elif cmd == 'cut':
        cut(nand, args)
    elif cmd == 'tear' and len(args) == 1:
        tear(nand, number(args[0]))
    elif cmd == 'chip' and len(args) == 1:
        chip(nand, args[0])
    else:
        die(f'{cmd}: unknown, or the wrong arguments')


if __name__ == '__main__':
    main(sys.argv)
