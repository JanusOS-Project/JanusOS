/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The NAND chip under the flash, as its raw driver has it (janus/drivers/nand.h), for JBM's
 * layers above the guard, which do not see Zephyr: what the chip is, for the model and the web
 * page, and its pages read raw, for the backup of the whole chip. Nothing is written through here.
 */
#ifndef JBM_GUARD_CHIP_H
#define JBM_GUARD_CHIP_H

#include "boot/ftab.h"

#include <stdbool.h>
#include <stdint.h>

/** The raw NAND chip, as its driver gives it. */
struct chip {
	/* Its ID, as READ ID gives it */
	uint8_t id[3];
	uint32_t page_size;
	uint32_t spare_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/* A chip its driver does not know: only read */
	bool read_only;
};

/**
 * @brief The chip, or NULL on a board with no raw NAND, or one that did not start.
 *
 * @return The chip, the guard's, or NULL.
 */
const struct chip *chip_get(void);

/**
 * @brief Page page of block raw, its data and its spare bytes, as many as the chip has: as
 * nand_read()
 *
 * @param block The block.
 * @param page  The page, in its block.
 * @param data  Where its data goes, page_size bytes.
 * @param spare Where its spare bytes go, spare_size bytes.
 *
 * @return As nand_read(); -ENODEV without a chip.
 */
int chip_read(uint32_t block, uint32_t page, void *data, void *spare);

/**
 * @brief Read from the chip itself, for a flash with no flash device over it, whose regions have no
 * place (region.h): at the devicetree's offsets, no bad block skipped.
 *
 * @param off Where on the chip.
 * @param buf Where the bytes go.
 * @param len How many.
 *
 * @return 0; a negative errno as nand_read(), one for a page its ECC cannot correct too; -ENODEV
 *         without a chip.
 */
int chip_read_at(uint32_t off, void *buf, size_t len);

/**
 * @brief Read a partition table so (chip_read_at()).
 *
 * @param which The table.
 * @param t Where it goes.
 *
 * @return 0; -EBADMSG for no table; chip_read_at()'s error.
 */
int chip_read_table(enum ftab_copy which, struct ftab *t);

/**
 * @brief Whether block is marked bad: 1, 0, or an error, as nand_is_bad()
 *
 * @param block The block.
 *
 * @return 1 bad, 0 good, or a negative errno; -ENODEV without a chip.
 */
int chip_is_bad(uint32_t block);

#endif /* JBM_GUARD_CHIP_H */
