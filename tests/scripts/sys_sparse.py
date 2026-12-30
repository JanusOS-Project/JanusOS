#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Generate the littlefs fixture for tools/webota/record.mjs or verify an
# installation against the recorded sparse pages in QEMU's NAND file.
#
#   sys_sparse.py make --mksys TOOL --out IMG LITTLEFS-ARGS...
#   sys_sparse.py check --simnand TOOL --flash FILE --offset OFF --size SIZE --form FILE

import argparse
import os
import random
import struct
import subprocess
import sys
import tempfile

MAGIC, END = 0x3150534a, 0xffffffff


def files():
    """The test /sys: path, bytes. A file with pages of 0xff in its middle, one of noise over
    a block, three in one directory, and some small ones kept in their directory's metadata"""
    r = random.Random(44)
    holes = bytes(i & 0xff for i in range(2000)) + b'\xff' * 10000 + bytes(
        (i * 7) & 0xff for i in range(8000))
    return [
        ('a/b/1', b'one\n' * 10),
        ('a/b/2', b'two\n' * 10),
        ('a/b/3', bytes((i * 3) & 0xff for i in range(3000))),
        ('faces/list.txt', b'watchface\nanalog\ndigital\n'),
        ('data/noise.bin', bytes(r.getrandbits(8) for _ in range(150000))),
        ('data/holes.bin', holes),
    ]


def make(argv):
    p = argparse.ArgumentParser()
    p.add_argument('--mksys', required=True)
    p.add_argument('--out', required=True)
    a, rest = p.parse_known_args(argv)
    with tempfile.TemporaryDirectory() as src:
        specs = []
        for path, data in files():
            f = os.path.join(src, path)
            os.makedirs(os.path.dirname(f), exist_ok=True)
            with open(f, 'wb') as g:
                g.write(data)
            specs.append(f'{path}={f}')
        subprocess.run([sys.executable, a.mksys, '--out', a.out, *rest, *specs], check=True)


def check(argv):
    p = argparse.ArgumentParser()
    for key in ('simnand', 'flash', 'form'):
        p.add_argument('--' + key, required=True)
    for key in ('offset', 'size'):
        p.add_argument('--' + key, type=lambda x: int(x, 0), required=True)
    a = p.parse_args(argv)
    sys.path.insert(0, os.path.dirname(os.path.abspath(a.simnand)))
    import simnand

    with open(a.form, 'rb') as form, open(a.flash, 'rb') as flash:
        nand = simnand.Nand(flash, a.flash)
        magic, size, page, zero = struct.unpack('<4I', form.read(16))
        if (magic, size, page, zero) != (MAGIC, a.size, simnand.PAGE, 0) or a.offset % page:
            sys.exit('sparse image does not match the partition')
        sent, = struct.unpack('<I', form.read(4))
        for offset in range(0, size, page):
            index = (a.offset + offset) // page
            if bool(nand.is_written(index)) != (offset == sent):
                sys.exit(f'unexpected page state at {offset:#x}')
            if offset == sent:
                if nand.page(index) != form.read(page):
                    sys.exit(f'wrong data at {offset:#x}')
                sent, = struct.unpack('<I', form.read(4))
        if sent != END or form.read(1):
            sys.exit('unexpected data after the last page')


if __name__ == '__main__':
    if sys.argv[1:2] == ['make']:
        make(sys.argv[2:])
    elif sys.argv[1:2] == ['check']:
        check(sys.argv[2:])
    else:
        sys.exit('expected make or check')
