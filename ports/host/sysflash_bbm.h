/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * sifli_bbm over the simulator's flash file, on the host, for sysflash.c: the table the firmware
 * keeps in the chip's last 1/32 (drivers/flash/flash_nand_bbm.c) is there before the firmware first
 * starts, made by the same code, and /sys goes into the chip's blocks the table says.
 */
#ifndef PORTS_HOST_SYSFLASH_BBM_H
#define PORTS_HOST_SYSFLASH_BBM_H

#include <stdbool.h>
#include <stdint.h>

struct sim_nand_meta;

/*
 * Run sifli_bbm over the flash file fd, a fake NAND whose meta is *m: it reads its table from
 * the chip, or makes one on a chip that has none, as the firmware does as it starts. The pages
 * it writes go into the file, their bits into *m, and *changed is set; *m is the caller's to
 * write back. One flash file at a time: fd and m are used until the next call. Returns 0, or -1
 * having printed why.
 */
int sysflash_bbm_start(int fd, struct sim_nand_meta *m, bool *changed);

/*
 * The chip's block that the flash device's block blk is at, by the table sysflash_bbm_start() read
 */
uint32_t sysflash_bbm_block(uint32_t blk);

/* Make the next sysflash_bbm_start() read the table again (sifli_bbm_host.c) */
void sysflash_bbm_forget(void);

#endif /* PORTS_HOST_SYSFLASH_BBM_H */
