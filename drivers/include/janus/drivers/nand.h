/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Raw NAND: a NAND chip as it is, pages, blocks, spare bytes and bad blocks.
 *
 * What a NAND driver gives the layer above it, which manages the bad blocks and makes a Zephyr
 * flash device of what is left (sifli_bbm's port_read_page(), port_write_page(),
 * port_erase_block(), bbm_get_bb() and bbm_mark_bb() map onto these one to one). The
 * simulator's fake NAND (janus,sim-nand) and, later, the watch's MPI NAND driver implement it.
 *
 * Nothing here hides what a NAND does: a page is written once between two erases of its block,
 * whole, and after the pages before it in the block that are written at all; an erase is of a
 * whole block; reads come back through the chip's ECC, which may
 * have corrected bits or failed to; a block may be bad from the factory, marked so in the first
 * spare byte of its first page, or go bad as it is used, when an erase or a write of it fails.
 *
 * Blocks and pages are counted from 0, pages within their block. A driver keeps calls on its
 * chip from overlapping: the bad block layer and JBM's backup read the same chip.
 *
 * A driver never changes the blocks its node's protected-blocks has (janus,nand-common.yaml):
 * a write, an erase or a bad block mark of one is refused, -EACCES, which says nothing of the
 * block, whose caller is not to take it for bad (nand_protected()).
 */
#ifndef DRIVERS_NAND_H
#define DRIVERS_NAND_H

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util_macro.h>

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The chip's geometry. */
struct nand_info {
	/** Bytes of data a page, 2048 on the watch. */
	uint32_t page_size;
	/** Spare bytes a page, past its data, 128 on the watch. */
	uint32_t spare_size;
	/** Pages a block, 64 on the watch. */
	uint32_t pages_per_block;
	/** Blocks of the chip, 1024 on the watch (128 MB). */
	uint32_t blocks;
	/** Bits the ECC corrects in each ecc_step bytes of a page. */
	uint16_t ecc_bits;
	/** The bytes of a page each ecc_bits are for. */
	uint16_t ecc_step;
	/**
	 * The chip's READ ID bytes, in the order of hal_sifli's FLASH_RDID_TYPE_T: maker, memory
	 * type, density; 3c d1 d1 for the watch's HSESYHDSW1G.
	 */
	uint8_t id[3];
	/**
	 * The chip's READ ID as each of hal_sifli's ways read it, in the order they are tried:
	 * straight after the command, after 8 dummy cycles, after an address byte of 0; tried until
	 * one is in the table, those not tried all zero. Of a chip the driver does not know, id is
	 * the first; which of them the boot loader knows the chip by is not for the driver
	 * to tell.
	 */
	uint8_t id_reads[3][3];
	/**
	 * The driver changes nothing of the chip, which it does not know: its writes, erases and
	 * bad block marks are all refused, -EACCES, as nand_may_change() says of every block.
	 */
	bool read_only;
};

/** @cond INTERNAL_HIDDEN */
__subsystem struct nand_driver_api {
	const struct nand_info *(*info)(const struct device *dev);
	int (*read)(const struct device *dev, uint32_t block, uint32_t page, uint32_t offset,
		    void *data, size_t len, void *spare, size_t spare_len);
	int (*write)(const struct device *dev, uint32_t block, uint32_t page, const void *data,
		     const void *spare, size_t spare_len);
	int (*erase)(const struct device *dev, uint32_t block);
	int (*is_bad)(const struct device *dev, uint32_t block);
	int (*mark_bad)(const struct device *dev, uint32_t block);
	bool (*may_change)(const struct device *dev, uint32_t block);
	int (*unlock)(const struct device *dev, uint32_t block);
};
/** @endcond */

/**
 * @brief The chip's geometry; it does not change.
 *
 * @param dev The NAND.
 *
 * @return The driver's, kept as long as the device.
 */
static inline const struct nand_info *nand_info(const struct device *dev)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->info(dev);
}

/**
 * @brief Read a page.
 *
 * @param dev       The NAND.
 * @param block     The page's block.
 * @param page      The page, in its block.
 * @param offset    The first byte of the page's data to read.
 * @param data      len bytes of the data from @p offset, or NULL for none, len 0.
 * @param len       Bytes of data to read.
 * @param spare     The first spare_len spare bytes of the page, or NULL for none.
 * @param spare_len Spare bytes to read.
 *
 * @retval 0        Read, nothing for the ECC to correct.
 * @retval >0       Read, with that many bits corrected in the ecc_step bytes that had most.
 * @retval -EBADMSG More bits wrong than the ECC corrects: the data as it is, wrong.
 * @retval -EINVAL  Past the chip, or past the page.
 * @retval -EIO     The chip did not answer.
 */
static inline int nand_read(const struct device *dev, uint32_t block, uint32_t page,
			    uint32_t offset, void *data, size_t len, void *spare, size_t spare_len)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->read(dev, block, page, offset, data, len, spare, spare_len);
}

/**
 * @brief Write a page, once between two erases of its block.
 *
 * @param dev       The NAND.
 * @param block     The page's block.
 * @param page      The page, in its block.
 * @param data      The whole page's data, page_size bytes, or NULL to leave it erased.
 * @param spare     The first spare_len spare bytes, or NULL to leave them erased (0xff).
 * @param spare_len Spare bytes to write.
 *
 * @retval 0        Written.
 * @retval -EIO     The write failed: the block has gone bad, and is for the caller to mark.
 * @retval -EINVAL  Past the chip, too many spare bytes, or (the fake NAND only, which says
 *                  why) the page written already since its block was last erased, or a page
 *                  after it in the block.
 * @retval -EACCES  The block is not one the driver may change.
 */
static inline int nand_write(const struct device *dev, uint32_t block, uint32_t page,
			     const void *data, const void *spare, size_t spare_len)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->write(dev, block, page, data, spare, spare_len);
}

/**
 * @brief Erase a block: all its pages, data and spare bytes, 0xff.
 *
 * @param dev   The NAND.
 * @param block The block.
 *
 * @retval 0        Erased.
 * @retval -EIO     The erase failed: the block has gone bad, and is for the caller to mark.
 * @retval -EINVAL  Past the chip.
 * @retval -EACCES  The block is not one the driver may change.
 */
static inline int nand_erase(const struct device *dev, uint32_t block)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->erase(dev, block);
}

/**
 * @brief Whether a block is marked bad: the first spare byte of its first page is not 0xff.
 *
 * @param dev   The NAND.
 * @param block The block.
 *
 * @retval 1 Bad.
 * @retval 0 Good.
 * @retval <0 As nand_read().
 */
static inline int nand_is_bad(const struct device *dev, uint32_t block)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->is_bad(dev, block);
}

/**
 * @brief Mark a block bad, for good: 0 in the first spare byte of its first page, whatever
 * that page holds, as NAND lets that byte be written once more.
 *
 * @param dev   The NAND.
 * @param block The block.
 *
 * @retval 0 Marked.
 * @retval <0 As nand_write().
 */
static inline int nand_mark_bad(const struct device *dev, uint32_t block)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->mark_bad(dev, block);
}

/** A node's protected-blocks, as NAND_PROTECTED_BLOCKS_DEFINE() makes it. */
struct nand_protected {
	/** Pairs of the first block and how many, 0 for all from it on */
	const uint32_t *ranges;
	/** The array's length, 0 for none: every block may be changed then */
	size_t count;
};

/**
 * @brief Whether the driver changes a block at all: not in its node's protected-blocks, and the
 * chip not only read. A change of any other is refused, -EACCES.
 *
 * @param dev   The NAND.
 * @param block The block.
 *
 * @return true if it may be written, erased and marked bad.
 */
static inline bool nand_may_change(const struct device *dev, uint32_t block)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->may_change(dev, block);
}

/** nand_unlock()'s block for none: every block refused again. */
#define NAND_LOCKED UINT32_MAX

/**
 * @brief On a chip the driver does not know, read only: let one block of it be changed, the rest
 * still refused; #NAND_LOCKED to refuse it again. JBM gives a watch back to its own firmware by
 * the same rule before the device is there (nand_early_unlock(), janus/drivers/nand_early.h).
 * The node's protected-blocks still hold, over each of the node's blocks the chip's block holds
 * (nand_protected_span()).
 *
 * The chip's own block protection, which nothing clears on a chip not known, is cleared while
 * a block is unlocked, and its writes are loaded on one line, as every SPI NAND takes them.
 *
 * @param dev   The NAND.
 * @param block The block, or #NAND_LOCKED.
 *
 * @retval 0        Unlocked, or locked again.
 * @retval -EINVAL  The chip is one the driver knows, or the block is past it.
 * @retval -EACCES  The block is in protected-blocks.
 * @retval -ENOTSUP A driver without it.
 */
static inline int nand_unlock(const struct device *dev, uint32_t block)
{
	const struct nand_driver_api *api = DEVICE_API_GET(nand, dev);

	return api->unlock ? api->unlock(dev, block) : -ENOTSUP;
}

/**
 * @brief For a driver: whether block is one its node's protected-blocks has.
 *
 * @param p     The node's protected-blocks (NAND_PROTECTED_BLOCKS_DEFINE()).
 * @param block The block, of the node's size.
 *
 * @return true if it is protected.
 */
static inline bool nand_protected(const struct nand_protected *p, uint32_t block)
{
	for (size_t i = 0; i + 1 < p->count; i += 2) {
		if (block >= p->ranges[i] &&
		    (p->ranges[i + 1] == 0 || block - p->ranges[i] < p->ranges[i + 1]))
			return true;
	}
	return false;
}

/**
 * @brief For a driver: a node's protected-blocks, as a static struct nand_protected named name,
 * which nand_protected() takes: none without the property.
 */
#define NAND_PROTECTED_BLOCKS_DEFINE(node, name)                         \
	static const uint32_t name##_ranges[] =                          \
		COND_CODE_1(DT_NODE_HAS_PROP(node, protected_blocks),    \
			    (DT_PROP(node, protected_blocks)), ({ 0 })); \
	static const struct nand_protected name = {                      \
		.ranges = name##_ranges,                                 \
		.count = DT_PROP_LEN_OR(node, protected_blocks, 0),      \
	}

/**
 * @brief For a driver: whether a block of a chip whose blocks are chip_block bytes, which need
 * not be the node's node_block, holds any of the node's protected-blocks.
 *
 * @param p          The node's protected-blocks (NAND_PROTECTED_BLOCKS_DEFINE()).
 * @param node_block Bytes of a block as the node has them.
 * @param chip_block Bytes of a block as the chip has them.
 * @param block      The chip's block.
 *
 * @return true if any of the node's blocks it holds is protected.
 */
static inline bool nand_protected_span(const struct nand_protected *p, uint32_t node_block,
				       uint32_t chip_block, uint32_t block)
{
	uint64_t to = ((uint64_t)block + 1) * chip_block;

	for (uint64_t at = (uint64_t)block * chip_block / node_block; at * node_block < to; at++) {
		if (at <= UINT32_MAX && nand_protected(p, (uint32_t)at))
			return true;
	}
	return false;
}

#ifdef __cplusplus
}
#endif

#endif /* DRIVERS_NAND_H */
