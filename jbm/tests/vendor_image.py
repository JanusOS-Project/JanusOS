#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A made up image of the watch's own firmware for a model, as jbm/watch/vendor.h reads it: the
# start the original images have (an initial SP and a reset vector), the device info's code and
# literal pool, its three keys, and the RT-Thread FAL partition table:
#
#   vendor_image.py MODEL OUT
#
# MODEL is promax (the Pro Max's name and table), promaxplus (the Pro Max+'s), ultra3 (the
# ULTRA3's), stranger (a name JBM does not know), padded (the Pro Max's name, padded as its firmware pads it, with a
# number no watch has: the number is only logged) or none, the start only. vendor_watch.py
# imports image() from here.

import struct
import sys

# What the images start with, then a line telling them apart
VENDOR = struct.pack('<II', 0x2004c9b0, 0x10005005) + b'vendor firmware, '
CODE_ALIAS = 0x10000000
CODE, POOL, KEYS, FAL = 0x100, 0x140, 0x200, 0x400
FAL_ENTRY = 0x74

PROMAX_FAL = [('secure_data', 0x80000, 0x20000), ('upay_safety', 0xa0000, 0x20000),
              ('sys', 0xc0000, 0x200000), ('solution_code_Y', 0x660000, 0x389000),
              ('root', 0xa00000, 0x3c20000), ('dyn', 0x4620000, 0x1d20000),
              ('music', 0x6340000, 0x18c0000)]
PLUS_FAL = [('secure_data', 0x80000, 0x20000), ('upay_safety', 0xa0000, 0x20000),
            ('sys', 0xc0000, 0x200000), ('solution_code_Y', 0x680000, 0x3b9000),
            ('root', 0xa40000, 0x3d40000), ('dyn', 0x4780000, 0x1bc0000),
            ('music', 0x6340000, 0x18c0000)]
# As far as it is known: what its firmware has after slot B is left out
ULTRA3_FAL = [('secure_data', 0x80000, 0x20000), ('upay_safety', 0xa0000, 0x20000),
              ('sys', 0xc0000, 0x200000), ('solution_code_Y', 0x620000, 0x360000)]

# The original name, number and version of each, and its partition table
MODELS = {
    'promax': ('HK10 PRO MAX ', 6248, '3.03', PROMAX_FAL),
    'promaxplus': ('HK10 PRO MAX+', 6529, '3.02', PLUS_FAL),
    'ultra3': ('HK10 ULTRA3', 5657, '2.03', ULTRA3_FAL),
    'stranger': ('HK10 STRANGER', 7001, '1.05', PROMAX_FAL),
    'padded': ('HK10 PRO MAX ', 7002, '3.03', PROMAX_FAL),
}


def movw(rd, imm):
    h = 0xf240 | (imm >> 12) & 0xf | ((imm >> 11) & 1) << 10
    h2 = ((imm >> 8) & 7) << 12 | rd << 8 | imm & 0xff
    return struct.pack('<HH', h, h2)


def fal_entry(name, flash, off, size):
    e = bytearray(FAL_ENTRY)
    e[0:4] = b'01PE'
    e[4:4 + len(name)] = name.encode()
    e[0x1c:0x1c + len(flash)] = flash.encode()
    struct.pack_into('<II', e, 0x68, off, size)
    return bytes(e)


def image(model):
    """The image of the model, the start only for none."""
    if model == 'none':
        return VENDOR + b'Call\0'
    name, type_id, version, parts = MODELS[model]
    img = bytearray(VENDOR + b'\0' * (FAL + FAL_ENTRY * (len(parts) + 4) - len(VENDOR)))
    keys = {}
    at = KEYS
    for key in ('device_name', 'device_type_id', 'sw_verno'):
        keys[key] = CODE_ALIAS + at
        img[at:at + len(key) + 1] = key.encode() + b'\0'
        at += len(key) + 1
    # ldr r0, [pc, #n] to the pool; movw r1, #id; strh r1, [r0]; nops
    ldr = 0x4800 | (POOL - ((CODE + 4) & ~3)) // 4
    code = struct.pack('<H', ldr) + movw(1, type_id) + struct.pack('<H', 0x8001)
    code += struct.pack('<H', 0xbf00) * ((POOL - CODE - len(code)) // 2)
    img[CODE:POOL] = code
    pool = struct.pack('<I', keys['device_name']) + name.encode() + b'\0'
    pool += b'\0' * (-len(pool) % 4)
    pool += struct.pack('<II', keys['device_type_id'], keys['sw_verno']) + version.encode() + b'\0'
    img[POOL:POOL + len(pool)] = pool
    # An entry placed as the firmware runs and one of another flash: not partitions of the NAND
    rows = [fal_entry('font', 'nand', 0, 0)]
    rows += [fal_entry(n, 'nand', off, size) for n, off, size in parts]
    rows += [fal_entry('psram_cache', 'psram', 0x100000, 0x80000)]
    img[FAL:FAL + FAL_ENTRY * len(rows)] = b''.join(rows)
    return bytes(img)


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in (*MODELS, 'none'):
        sys.exit(f'usage: vendor_image.py {"|".join(MODELS)}|none OUT')
    with open(sys.argv[2], 'wb') as f:
        f.write(image(sys.argv[1]))


if __name__ == '__main__':
    main()
