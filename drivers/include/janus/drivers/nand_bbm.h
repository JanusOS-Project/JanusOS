/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The flash device over a NAND (janus,nand-bbm): its partitions kept read only, and its
 * table of swapped blocks.
 *
 * A partition of the device marked read-only in the devicetree is not erased nor written, by
 * anyone: an erase or a write that touches it fails, -EACCES, and changes nothing. A program
 * that has a reason to change one, as JBM taking the watch over, unlocks it first,
 * for as long as the board runs.
 */
#ifndef DRIVERS_NAND_BBM_H
#define DRIVERS_NAND_BBM_H

#include <zephyr/device.h>

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Let the read-only partitions that lie wholly in [off, off + len) be changed, until
 * the board starts again.
 *
 * @param dev The flash device over the NAND.
 * @param off Where the range starts, in the device.
 * @param len Its bytes.
 *
 * @retval >0      How many were unlocked, those unlocked already among them.
 * @retval -EINVAL None lies there.
 */
int nand_bbm_unlock(const struct device *dev, off_t off, size_t len);

/**
 * @brief How many blocks are swapped for spare ones, by the table on the chip.
 *
 * With none, each block of the device is the chip's block of the same number.
 *
 * @param dev The flash device over the NAND.
 *
 * @return How many.
 */
unsigned int nand_bbm_swapped(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* DRIVERS_NAND_BBM_H */
