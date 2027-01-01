/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The simulator's fake NAND (janus,sim-nand): what goes wrong with a NAND, on demand.
 *
 * The fake NAND is a raw NAND (janus/drivers/nand.h) kept in a file of the host, and behaves as the
 * watch's does: these make it misbehave as the watch's may. For the tests, and for the debug
 * command "nand" (main/sim/sim_cmd.c) on the web page and in scripts. What they do is kept in
 * the file, as the chip would keep it, until the block is erased; a power cut armed is not.
 */
#ifndef DRIVERS_SIM_NAND_H
#define DRIVERS_SIM_NAND_H

#include "janus/drivers/sim_nand_file.h"

#include <zephyr/device.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Let every block be changed, the devicetree's protected-blocks among them, as an image
 * without them could, and of a chip only read too: for a test to make what the chip holds before
 * what it tests.
 *
 * @param dev  The fake NAND.
 * @param open False to have them protected again.
 */
void sim_nand_open(const struct device *dev, bool open);

/**
 * @brief Play another chip from now on, kept in the file: the device's nand_info() and what it
 * lets be changed, and the early operations'. The devices over it, which looked at the chip as they
 * started, do not see it until the board starts again.
 *
 * @param dev  The fake NAND.
 * @param chip The chip; #SIM_NAND_CHIP_NO_SIZE only from the next start on, which has no device.
 *
 * @retval 0 Done.
 * @retval <0 The file could not be written.
 */
int sim_nand_play(const struct device *dev, enum sim_nand_chip chip);

/**
 * @brief The block wears out: from now on its erases and writes fail (-EIO), as the chip says
 * of a block gone bad. Reads still work. For good, as the file keeps it.
 *
 * @param dev   The fake NAND.
 * @param block The block.
 *
 * @retval 0 Done.
 * @retval -EINVAL Past the chip.
 */
int sim_nand_wear_out(const struct device *dev, uint32_t block);

/**
 * @brief The block is bad from the factory: marked so (nand_is_bad()), and worn out.
 *
 * @param dev   The fake NAND.
 * @param block The block.
 *
 * @retval 0 Done.
 * @retval <0 As sim_nand_wear_out(), or the file could not be written.
 */
int sim_nand_factory_bad(const struct device *dev, uint32_t block);

/**
 * @brief The page reads with bits wrong, until its block is erased: that many in the ECC step
 * given (0 to 3, 512 bytes each). Up to 8, the ECC corrects them and nand_read() says how many;
 * more, nand_read() gives the data with them wrong and -EBADMSG. 0 makes the step read right.
 *
 * @param dev   The fake NAND.
 * @param block The page's block.
 * @param page  The page, in its block.
 * @param step  The ECC step, 0 to 3.
 * @param bits  Bits wrong in it.
 *
 * @retval 0 Done.
 * @retval -EINVAL Past the chip, or past the steps.
 * @retval -ENOMEM Too many odd pages already (SIM_NAND_ODD_PAGES).
 */
int sim_nand_flip(const struct device *dev, uint32_t block, uint32_t page, uint32_t step,
		  uint8_t bits);

/**
 * @brief The block as new, which no NAND does: not worn out, not marked bad, erased, with
 * nothing odd about its pages. For the tests, whose file keeps what their last run did to it.
 *
 * @param dev   The fake NAND.
 * @param block The block.
 *
 * @retval 0 Done.
 * @retval -EINVAL Past the chip.
 */
int sim_nand_renew(const struct device *dev, uint32_t block);

/**
 * @brief Cut the power in the middle of the nth write or erase from now, 1 the next one, 0 for
 * none: a write leaves the first half of the page written and the page reading wrong
 * (-EBADMSG) until its block is erased; an erase leaves the first half of the block's pages
 * erased and the rest as they were. Then sim_nand_power_lost() is called, before anything else
 * reaches the chip.
 *
 * @param dev   The fake NAND.
 * @param n     Which write or erase, 1 the next one, 0 for none.
 * @param stop  When true, exit QEMU with status 1. Otherwise reset the board.
 */
void sim_nand_cut(const struct device *dev, uint32_t n, bool stop);

/**
 * @brief Cut the power as sim_nand_cut() does, in the middle of the c->n th write or erase from
 * now that c->filter takes in: writes only, or erases only, or either, of the pages from
 * c->filter.first, c->filter.pages of them (block * 64 + page; pages 0 for the whole chip), an
 * erase taken in if its block has a page there. c->n 0 for none.
 *
 * The host may arm one before the board starts (tools/simnand.py), in the file: the fake NAND
 * takes it as it starts, and clears it from the file, so that the board starting over after it
 * does not cut again.
 *
 * @param dev The fake NAND.
 * @param c   The power cut.
 */
void sim_nand_cut_at(const struct device *dev, const struct sim_nand_cut *c);

/**
 * @brief Count from now the writes or erases f takes in, as sim_nand_cut_at() would: for a test
 * to know how many there are to cut in. sim_nand_stats() says how many so far.
 *
 * @param dev The fake NAND.
 * @param f   What to count.
 */
void sim_nand_count(const struct device *dev, const struct sim_nand_filter *f);

/**
 * @brief The power cut, once the chip has been left as it is: what sim_nand_cut() was told.
 * Weak, for the tests.
 *
 * @param dev The fake NAND.
 */
void sim_nand_power_lost(const struct device *dev);

/** How the fake NAND stands. */
struct sim_nand_stats {
	/** Pages written since their block was last erased. */
	uint32_t written;
	/** Blocks worn out. */
	uint32_t worn;
	/** Blocks marked bad (nand_is_bad()). */
	uint32_t marked;
	/** Pages that read with bits wrong, or were cut off as they were written. */
	uint32_t odd;
	/** Pages read, or parts of them, and writes and erases since the board started. */
	uint32_t reads;
	uint32_t writes;
	uint32_t erases;
	/** Writes and erases from now to the power cut, 0 for none. */
	uint32_t cut_in;
	/** Whether the simulator stops at the power cut, rather than starting over. */
	bool cut_stops;
	/** Writes and erases sim_nand_count() took in since it was called. */
	uint32_t counted;
	/**
	 * NAND's rules broken since the board started, each refused: a page written again
	 * before its block was erased, or before a page after it in the block.
	 */
	uint32_t broken_rules;
};

/**
 * @brief How the fake NAND stands.
 *
 * @param dev The fake NAND.
 * @param st  Where it goes.
 *
 * @return 0.
 */
int sim_nand_stats(const struct device *dev, struct sim_nand_stats *st);

#ifdef __cplusplus
}
#endif

#endif /* DRIVERS_SIM_NAND_H */
