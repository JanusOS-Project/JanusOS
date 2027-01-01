#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: gen_ftab.py --ftab OFF,SIZE --boot OFF,SIZE --code-a OFF,SIZE --code-b OFF,SIZE
#                    --block BYTES --main FILE [--backup FILE] [--page BYTES --sim-dir DIR]
#
# Makes the ftab of the SF32LB52's NAND boot, the table at the flash's 0x0 the boot ROM reads,
# from the partitions of the devicetree, which cmake/janus_ftab.cmake reads, so that the layout
# is only written there. The format is the SiFli SDK's struct sec_configuration
# (middleware/dfu/dfu.h):
#
#   0x0000  magic 0x53454346
#   0x0004  16 partitions, base, size, xip_base and flags, 16 bytes each
#   0x0104  the 294 bytes of the image signing key, then reserved up to 0x1000
#   0x1000  14 image headers of 512 bytes, the one of partition N at (N - 2)
#   0x2c00  running_imgs[4], the address of the image header each core boots, by core
#
# Addresses in the flash are written on MPI2's system bus, 0x62000000 and up, which is where the
# boot loader reads them from (SDK boot_flash.c, flash_cfg.base += 0x50000000). A slot's
# xip_base is where the boot loader copies its image to, the PSRAM on the system bus at
# 0x60000000, which the HCPU runs as 0x10000000.
#
# Only what Janus owns is filled in: the table itself (partition 0), where the boot loader is
# (partition 3, base and size), the code slots A and B (partitions 4 and 8, images 2 and 6, as
# the watch's own A/B update has them), which are JBM's own two slots, --code-a and
# --code-b, the boot loader starting JBM, which starts JanusOS; and running_imgs[HCPU]
# on A. What the ROM and the boot loader need of themselves (partition 3's xip_base,
# its image header, running_imgs[BL], the key and the NAND's geometry in partition 10) is the
# device's: JBM puts the slots of this table into the device's own, the one at 0x0, and writes
# that as the backup alone (boot/ftab.c); here it is 0xffffffff. The slots' image lengths are 0, no
# image: the boot loader copies as many bytes as the running slot's length says, which
# ftab_install() puts in with the slot it makes run. The rest is as
# the SDK's tables have it:
# unused partitions, the key and the reserved bytes 0, unused image headers 0 but for a length
# of 0xffffffff.
#
# --main is the table, --backup the same table with the backup's state at 0x3000 after it, as
# an update of the watch's own firmware keeps it at 0x20000: magic and running_target, 1 for A.
# Both are only rewritten when they changed.
#
# --sim-dir also writes the tables a simulator's flash starts with, each with its backup
# (<name>_backup.bin), filled in with a made up boot loader, as a watch has
# one: ftab_sim.bin and its backup, the Pro Max taken over, the table at 0x0 the original one for
# good and the backup's running JBM in slot A, and ftab_vendor.bin, the original, as on a watch
# before Janus: the same as ftab_vendor_promax.bin below. --page is the NAND's page size their
# geometry entry gives.
#
# It writes the original tables of each model too, ftab_vendor_<model>.bin and its backup, for
# JBM's tests of which watch it is on: promax as a Pro Max's NAND has them (0x0 runs A, the backup
# B, as after one update), promax_installed as the same watch has them once an update of its own
# firmware has written the JBM (0x0 and the backup both run A, where JBM now is; its own firmware
# stays in B; the image header keeps the slot's size, as the update leaves it unknown),
# promaxplus as far as a Pro Max+ is known (slot A's size guessed the same as B's), ultra3 as an
# ULTRA3's NAND has them after the same update (0x0 runs A, the backup B), its slots smaller than
# the others' and its B the lowest, its boot loader in the upper half of vendor-boot, unknown, a
# slot B no model has, on which JBM must install nothing, strange, a watch no more known whose
# slots are where a known one has the crash and the log, and JanusOS B, the boot record and /sys:
# its own firmware can be restored all the same, as JBM writes none of them there, and old_a and
# old_b, a Pro Max taken over by a JBM from before 0.0.1, which wrote the table at 0x0 too and had
# its slots at 0xa40000 and 0xc40000 (boot/layout.h), running A or B, the slot that has an image:
# old_a is one whose slots JBM leaves there, old_b one it does not know and installs nothing on.

import argparse
import os
import struct
import sys

MAGIC = 0x53454346
NAND_BASE = 0x62000000
CODE_XIP = 0x60000000
UNINIT = 0xFFFFFFFF

PARTS = 16
IMG_SIZE = 512
IMG_OFFSET = 0x1000
CORES = 4
TABLE_SIZE = IMG_OFFSET + (PARTS - 2) * IMG_SIZE + CORES * 4
INFO_OFFSET = 0x3000

# Partition indices (SDK dfu.h, DFU_FLASH_*), and the cores of running_imgs (CORE_*)
PART_TABLE = 0
PART_BOOT = 3
PART_CODE_A = 4
PART_CODE_B = 8
CORE_HCPU = 2
RUNNING_A = 1
RUNNING_B = 2

# The header the SDK's own NAND tables give a plain image: blksize 512, DFU_FLAG_AUTO
IMG_BLKSIZE = 512
IMG_FLAG_AUTO = 2

# Not partitions: the NAND's page and block size (the SDK's DFU_FLASH_CONFIG), and the core
# of the boot loader
PART_NAND_CONFIG = 10
CORE_BL = 1

# The simulator's made up boot loader: 64 KB run from the SRAM at
# 0x20020000, where the SDK's boot loaders run
SIM_BL_LENGTH = 0x10000
SIM_BL_XIP = 0x20020000

# The models' own tables: slots A and B (offset, size), the slots' code address and, in the
# table at 0x0 and in the backup, the slot running_imgs[HCPU] points to, and the backup's
# running_target. The length of either image header is the slot's size, as the Pro Max's
# table has them, the ULTRA3's taken to be so too.
VENDOR_MODELS = {
    "promax": ((0x2C0000, 0x389000), (0x660000, 0x389000), PART_CODE_A, PART_CODE_B),
    "promax_installed": ((0x2C0000, 0x389000), (0x660000, 0x389000), PART_CODE_A, PART_CODE_A),
    "promaxplus": ((0x2C0000, 0x3B9000), (0x680000, 0x3B9000), PART_CODE_A, PART_CODE_A),
    "ultra3": ((0x2C0000, 0x360000), (0x620000, 0x360000), PART_CODE_A, PART_CODE_B),
    "unknown": ((0x2C0000, 0x389000), (0x700000, 0x389000), PART_CODE_A, PART_CODE_B),
    "strange": ((0xC0000, 0x200000), (0xC40000, 0x400000), PART_CODE_A, PART_CODE_B),
    "old_a": ((0xA40000, 0x200000), (0xC40000, 0x200000), PART_CODE_A, PART_CODE_A),
    "old_b": ((0xA40000, 0x200000), (0xC40000, 0x200000), PART_CODE_B, PART_CODE_B),
}

# The boot loader's partition of a model whose table does not give it all of vendor-boot
VENDOR_BOOT = {
    "ultra3": (0x60000, 0x10000),
}


def region(text):
    off, size = (int(v, 0) for v in text.split(","))
    return off, size


def image_header(used):
    if not used:
        return struct.pack("<I", UNINIT) + bytes(IMG_SIZE - 4)
    return struct.pack("<IHH", 0, IMG_BLKSIZE, IMG_FLAG_AUTO) + bytes(IMG_SIZE - 8)


def build(args):
    for name in ("ftab", "boot", "code_a", "code_b"):
        off, size = getattr(args, name)
        if off % args.block or size % args.block:
            sys.exit(f"gen_ftab.py: {name} is not in whole erase blocks of {args.block}")
    if args.code_a[1] != args.code_b[1]:
        sys.exit("gen_ftab.py: the code slots A and B are not the same size")

    parts = [(0, 0, 0, 0)] * PARTS
    parts[PART_TABLE] = (NAND_BASE + args.ftab[0], args.ftab[1], 0, 0)
    parts[PART_BOOT] = (NAND_BASE + args.boot[0], args.boot[1], UNINIT, UNINIT)
    parts[PART_CODE_A] = (NAND_BASE + args.code_a[0], args.code_a[1], CODE_XIP, 0)
    parts[PART_CODE_B] = (NAND_BASE + args.code_b[0], args.code_b[1], CODE_XIP, 0)

    blob = bytearray(struct.pack("<I", MAGIC))
    for part in parts:
        blob += struct.pack("<IIII", *part)
    blob += bytes(IMG_OFFSET - len(blob))
    for part in range(2, PARTS):
        blob += image_header(part in (PART_CODE_A, PART_CODE_B))

    running = [UNINIT] * CORES
    table = NAND_BASE + args.ftab[0]
    running[CORE_HCPU] = table + IMG_OFFSET + (PART_CODE_A - 2) * IMG_SIZE
    blob += struct.pack("<" + "I" * CORES, *running)
    assert len(blob) == TABLE_SIZE
    return bytes(blob)


def put_part(blob, part, base, size, xip, flags=0):
    struct.pack_into("<IIII", blob, 4 + part * 16, base, size, xip, flags)


def put_image(blob, part, length):
    struct.pack_into("<IHH", blob, IMG_OFFSET + (part - 2) * IMG_SIZE, length, IMG_BLKSIZE,
                     IMG_FLAG_AUTO)


def put_running(blob, args, core, part):
    addr = NAND_BASE + args.ftab[0] + IMG_OFFSET + (part - 2) * IMG_SIZE
    struct.pack_into("<I", blob, TABLE_SIZE - CORES * 4 + core * 4, addr)


def simulated(table, args):
    """The table with a made up boot loader, JBM in slot A: a backup, as ftab_install() makes it"""
    blob = bytearray(table)
    # What is the device's own
    put_part(blob, PART_BOOT, NAND_BASE + args.boot[0], args.boot[1], SIM_BL_XIP)
    put_image(blob, PART_BOOT, SIM_BL_LENGTH)
    put_running(blob, args, CORE_BL, PART_BOOT)
    put_part(blob, PART_NAND_CONFIG, args.page, args.block, 0)
    put_image(blob, PART_CODE_A, args.code_a[1])
    return bytes(blob)


def backup(table, running=RUNNING_A):
    # dfu_nand_info: a uint32_t and a uint8_t, padded to 8 bytes
    info = struct.pack("<IBxxx", MAGIC, running)
    return table + b"\xff" * (INFO_OFFSET - len(table)) + info


def vendor_model(table, args, model):
    """A model's original table at 0x0 and its backup, the made up boot loader as simulated()'s"""
    code_a, code_b, run_main, run_backup = VENDOR_MODELS[model]
    blob = bytearray(simulated(table, args))
    if model in VENDOR_BOOT:
        off, size = VENDOR_BOOT[model]
        put_part(blob, PART_BOOT, NAND_BASE + off, size, SIM_BL_XIP)
    for part, (off, size) in ((PART_CODE_A, code_a), (PART_CODE_B, code_b)):
        put_part(blob, part, NAND_BASE + off, size, CODE_XIP)
        put_image(blob, part, 0 if model.startswith("old_") and part != run_main else size)
    put_running(blob, args, CORE_HCPU, run_main)
    main = bytes(blob)
    put_running(blob, args, CORE_HCPU, run_backup)
    target = RUNNING_A if run_backup == PART_CODE_A else RUNNING_B
    return main, backup(bytes(blob), target)


def write(path, data):
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return
    except FileNotFoundError:
        pass
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def main():
    parser = argparse.ArgumentParser(allow_abbrev=False)
    for name in ("ftab", "boot", "code-a", "code-b"):
        parser.add_argument(f"--{name}", type=region, required=True, metavar="OFF,SIZE")
    parser.add_argument("--block", type=lambda v: int(v, 0), required=True)
    parser.add_argument("--main", required=True)
    parser.add_argument("--backup")
    parser.add_argument("--page", type=lambda v: int(v, 0), default=2048)
    parser.add_argument("--sim-dir")
    args = parser.parse_args()

    table = build(args)
    write(args.main, table)
    if args.backup:
        write(args.backup, backup(table))
    if args.sim_dir:
        sim = simulated(table, args)
        write(os.path.join(args.sim_dir, "ftab_sim.bin"), vendor_model(table, args, "promax")[0])
        write(os.path.join(args.sim_dir, "ftab_sim_backup.bin"), backup(sim))
        for model in VENDOR_MODELS:
            main, back = vendor_model(table, args, model)
            names = [f"ftab_vendor_{model}"] + (["ftab_vendor"] if model == "promax" else [])
            for name in names:
                write(os.path.join(args.sim_dir, f"{name}.bin"), main)
                write(os.path.join(args.sim_dir, f"{name}_backup.bin"), back)


if __name__ == "__main__":
    main()
