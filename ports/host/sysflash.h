/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's flash file, the fake NAND's, before the firmware starts: the /sys image of this
 * build goes into it, as if this build had just been flashed onto the watch. Runs on the host, see
 * sysflash.c: in the mps2 bridge, and as the build's own small tool for
 * the flash file twister's QEMU runs on.
 */
#ifndef PORTS_HOST_SYSFLASH_H
#define PORTS_HOST_SYSFLASH_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Get the flash file flash, the fake NAND's (janus/drivers/sim_nand_file.h), of a flash of size
 * bytes, ready:
 *  - missing, empty, or a flash file of before the fake NAND: made a fake NAND
 *    (sysflash_extend()), and sifli_bbm's table made in its last 1/32 if it has none;
 *  - broken false: each block of /sys, sys_size bytes from off in the flash device over the
 *    NAND, at the chip's block sifli_bbm's table has it at, is compared with the image file
 *    img, 0xff past its end, and erased and written only if it differs;
 *  - broken true: the blocks of /sys are erased instead, as a damaged /sys that cannot be
 *    mounted ("sys partition broken"); img is not read;
 *  - the rest of the file, /user among it, is left as it is.
 * Returns 0; -1 having printed why (a file that cannot be opened, read or written, an image
 * larger than the partition, or a partition not of whole blocks).
 */
int sysflash_prepare(const char *flash, size_t size, const char *img, size_t off, size_t sys_size,
		     bool broken);

/*
 * Make the flash file flash the fake NAND of a flash of size bytes, if it is not one yet,
 * leaving what it has: a missing or empty file becomes one all erased, whose holes take no
 * disk, rather than 136 MB of it for every build's and every test's flash; a flash file of
 * before keeps what it has, its pages then written ones; and sifli_bbm's table made in the last
 * 1/32 of either, as the firmware would. A fake NAND already is left as it is, a chip with no
 * table too (tools/simnand.py's new). Returns 0, or -1 having printed why.
 */
int sysflash_extend(const char *flash, size_t size);

/* Writes sysflash_prepare() made to the flash file since the program started, for the tests */
extern unsigned long sysflash_writes;

#endif /* PORTS_HOST_SYSFLASH_H */
