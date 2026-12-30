/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The raw NAND before its driver: a page read, written, a block erased, from PRE_KERNEL_1.
 *
 * For JBM's way back at its earliest (jbm/start/fallback.c): before the clocks, the regulators, the
 * raw NAND's driver and the bad-block manager start, any of which may hang. On the watch the chip
 * is driven in MPI2's registers as the boot loader left them, on one line, its timeouts by the
 * CPU's cycle counter, as if at the fastest clock (nand_sf32lb_early.c); on the simulator through
 * the fake NAND's own code and file (nand_sim.c), which its device then reads as changed.
 *
 * Pages are counted over the whole chip, blocks too: no bad block is skipped, nothing is mapped.
 * The blocks the node's protected-blocks names are never changed (-EACCES).
 *
 * A chip the raw NAND's driver does not know is driven only if it says, in its ONFI parameter
 * page, that its blocks are the board's, and it is only read but for the one block
 * nand_early_unlock() names (struct nand_early_geometry's read_only). A chip of other blocks, one
 * that does not say, or one that leaves any doubt is not driven at all (-ENODEV).
 *
 * One caller at a time, with no lock: PRE_KERNEL_1 has one context.
 */
#ifndef JANUS_DRIVERS_NAND_EARLY_H
#define JANUS_DRIVERS_NAND_EARLY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The chip, as the early operations drive it */
struct nand_early_geometry {
	uint32_t page_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/** A chip the driver does not know: only read, but for nand_early_unlock()'s block */
	bool read_only;
};

/**
 * @brief The chip's shape.
 *
 * @param g Where the shape goes.
 *
 * @return 0, -ENODEV for no chip, or one not driven; -EIO if it does not answer.
 */
int nand_early_geometry(struct nand_early_geometry *g);

/**
 * @brief The first @p len bytes of page @p page, after the chip's ECC.
 *
 * @param page The page, counted over the chip.
 * @param buf  Where the bytes go.
 * @param len  How many, a page at most.
 *
 * @return The bits the ECC corrected, 0 or more; -EBADMSG for more than it can, -ENODEV, -EINVAL
 *         or -EIO.
 */
int nand_early_read(uint32_t page, void *buf, size_t len);

/**
 * @brief Write page @p page: @p len bytes, the rest of it 0xff, its spare bytes left as they are.
 *
 * Once between two erases of its block, as NAND takes it.
 *
 * @param page The page, counted over the chip.
 * @param buf  The bytes.
 * @param len  How many, a page at most.
 *
 * @return 0, -EACCES for a protected block, or one not unlocked of a chip only read, -ENODEV,
 *         -EINVAL, or -EIO if the chip says so.
 */
int nand_early_write(uint32_t page, const void *buf, size_t len);

/**
 * @brief Erase block @p block.
 *
 * @param block The block.
 *
 * @return 0, -EACCES for a protected block, or one not unlocked of a chip only read, -ENODEV,
 *         -EINVAL, or -EIO if the chip says so.
 */
int nand_early_erase(uint32_t block);

/**
 * @brief On a chip the driver does not know (struct nand_early_geometry's read_only): let one block
 * of it be changed by the early operations, the rest still refused, as nand_unlock() does for the
 * device (janus/drivers/nand.h); #NAND_LOCKED to refuse it again. The node's protected-blocks
 * still hold. The device is not told: it unlocks its own.
 *
 * The chip's own block protection is cleared for each change, and put back after it.
 *
 * @param block The block, or #NAND_LOCKED.
 *
 * @return 0; -EINVAL for a chip the driver knows, or a block past the chip; -EACCES for a
 *         protected block; -ENODEV or -EIO for no chip.
 */
int nand_early_unlock(uint32_t block);

#endif /* JANUS_DRIVERS_NAND_EARLY_H */
