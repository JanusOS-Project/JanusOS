/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The flash before its drivers start, for the way back in PRE_KERNEL_1
 * (jbm/start/early_back.c), raw through the NAND's early operations (janus/drivers/nand_early.h):
 * read at the flash device's offsets, a block sifli_bbm swapped for a spare one read there, as the
 * boot loader reads it; and JBM's one write this early, the backup table. Nothing else of the flash
 * is written then, and nothing else ever of a chip that is only read: this block alone is unlocked
 * for it.
 */
#ifndef JBM_GUARD_EARLY_H
#define JBM_GUARD_EARLY_H

#include "boot/ftab.h"
#include "janus/drivers/nand_early.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Before the others here: the chip's shape, and its table of swapped blocks looked for. A
 *        chip without one has none swapped.
 *
 * @param g Where the shape goes.
 *
 * @return 0; -ENODEV with no NAND the early operations drive; their error.
 */
int early_start(struct nand_early_geometry *g);

/**
 * @brief Read from the flash, after the ECC.
 *
 * @param off Where, as the flash device counts.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0; nand_early_read()'s error, -EBADMSG for a page the ECC cannot correct.
 */
int early_read(uint32_t off, void *buf, size_t len);

/**
 * @brief The backup table's block erased and t written to it, to run slot, each page read back
 *        before the next, its state last. Where one fails, the block is erased again, so that the
 *        boot loader goes by the table at 0x0. A block that fails is not swapped, which only the
 *        flash device can.
 *
 * @param t    The table.
 * @param slot The slot it is to run.
 * @param left Set to whether a page failed and the block did not erase again after it.
 *
 * @return 0; -ENODEV without early_start(); the early operations' error; -EIO for a page that did
 *         not read back as written.
 */
int early_backup_write(const struct ftab *t, enum ftab_slot slot, bool *left);

#endif /* JBM_GUARD_EARLY_H */
