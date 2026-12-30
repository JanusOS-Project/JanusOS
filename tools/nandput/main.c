// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * nandput: blocks of the NAND put back as a backup of the chip had them, raw, through the raw
 * NAND (janus/drivers/nand.h) only: no flash device and no sifli_bbm, whose table may be
 * what is to be put back. The blocks are built in (CMakeLists.txt), as nandput.py makes them:
 *
 *   "JNSPUT01", page size, spare bytes a page, entries (u32 each), then the entries in order of
 *   block and page: block, page (u16 each) and the page's data and spare bytes; page 0xffff for
 *   a block the backup has all erased, with no bytes after it.
 *
 * Entries may have more spare bytes than the chip, all 0xff past the chip's: those are not
 * the chip's, and are left out. Every block is read first: one that holds what the backup has,
 * data and spare bytes, every other page erased, is left as it is. If any other differs, the
 * host is asked whether to write (ask_write.h), and only on its "write" is each of them erased,
 * the backup's pages written into it and read back. Only the blocks of the chip's spare area,
 * its last 1/32 as large as the chip is, are, and of them those the devicetree lets the raw NAND
 * change. The last line is the failures counted.
 */
#include "ask_write.h"
#include "janus/drivers/nand.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(nandput, CONFIG_JANUS_NANDPUT_LOG_LEVEL);

#define PAGE	   2048
#define SPARE	   128
#define HEAD	   20
#define ERASE_ONLY 0xffffU

static const uint8_t s_blocks[] = {
#include "blocks.inc"
};

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));

static uint8_t s_data[PAGE], s_spare[SPARE];
/* The entries' spare bytes a page, and the chip's, as many or fewer */
static uint32_t s_spare_size, s_chip_spare, s_entries;

/* Entry i's block and page, and its bytes, data then spare */
static const uint8_t *entry(uint32_t i, uint32_t *block, uint32_t *page)
{
	static const uint8_t *p = s_blocks + HEAD;
	static uint32_t at;

	if (i < at) {
		p = s_blocks + HEAD;
		at = 0;
	}
	for (; at < i; at++)
		p += 4 + (sys_get_le16(p + 2) == ERASE_ONLY ? 0 : PAGE + s_spare_size);
	*block = sys_get_le16(p);
	*page = sys_get_le16(p + 2);
	return p + 4;
}

static bool all_ff(const uint8_t *p, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != 0xff)
			return false;
	}
	return true;
}

/*
 * Whether every entry's spare bytes past the chip's are 0xff: a backup taken when the driver read
 * more of them than the chip has, which it does not keep
 */
static bool past_spare_erased(void)
{
	for (uint32_t i = 0; i < s_entries; i++) {
		uint32_t b, p;
		const uint8_t *bytes = entry(i, &b, &p);

		if (p != ERASE_ONLY &&
		    !all_ff(bytes + PAGE + s_chip_spare, s_spare_size - s_chip_spare))
			return false;
	}
	return true;
}

/* Whether nandput may change block: one of the spare area's that the raw NAND may change */
static bool may_put(uint32_t block)
{
	const struct nand_info *ni = nand_info(s_nand);

	return block >= ni->blocks - ni->blocks / 32 && nand_may_change(s_nand, block);
}

/* Whether page of block reads as want, data then spare bytes, or erased if want is NULL */
static bool reads_as(uint32_t block, uint32_t page, const uint8_t *want)
{
	int rc = nand_read(s_nand, block, page, 0, s_data, PAGE, s_spare, s_chip_spare);

	if (rc < 0)
		return false;
	if (want == NULL)
		return all_ff(s_data, PAGE) && all_ff(s_spare, s_chip_spare);
	return !memcmp(s_data, want, PAGE) && !memcmp(s_spare, want + PAGE, s_chip_spare);
}

/* The page of entries first to last that page of the block is, or NULL */
static const uint8_t *wanted(uint32_t first, uint32_t last, uint32_t page)
{
	for (uint32_t i = first; i <= last; i++) {
		uint32_t b, p;
		const uint8_t *bytes = entry(i, &b, &p);

		if (p == page)
			return bytes;
	}
	return NULL;
}

/* Whether the block of entries first to last reads as the backup has it */
static bool block_same(uint32_t block, uint32_t first, uint32_t last)
{
	const struct nand_info *ni = nand_info(s_nand);

	for (uint32_t p = 0; p < ni->pages_per_block; p++) {
		if (!reads_as(block, p, wanted(first, last, p)))
			return false;
	}
	return true;
}

/* The block of entries first to last put back; 0 or an error */
static int put_block(uint32_t block, uint32_t first, uint32_t last)
{
	uint32_t written = 0;
	int rc;

	rc = nand_erase(s_nand, block);
	if (rc) {
		LOG_ERR("block %u: erase failed (%d)", block, rc);
		return rc;
	}
	for (uint32_t i = first; i <= last; i++) {
		uint32_t b, p;
		const uint8_t *bytes = entry(i, &b, &p);

		if (p == ERASE_ONLY)
			continue;
		rc = nand_write(s_nand, block, p, bytes, bytes + PAGE, s_chip_spare);
		if (rc) {
			LOG_ERR("block %u page %u: write failed (%d)", block, p, rc);
			return rc;
		}
		written++;
	}
	if (!block_same(block, first, last)) {
		LOG_ERR("block %u: does not read back as written", block);
		return -EIO;
	}
	LOG_INF("block %u: erased, %u pages written, read back right", block, written);
	return 0;
}

/*
 * The entries' blocks in turn, from entry 0: without put, each checked, those that differ and
 * may be changed counted in *differ, those that cannot be put back failures; with put, each of
 * the first put back, its failures. The failures counted.
 */
static uint32_t each_block(bool put, uint32_t *differ)
{
	const struct nand_info *ni = nand_info(s_nand);
	uint32_t i = 0, failures = 0;

	while (i < s_entries) {
		uint32_t block, page, b, p, last = i;

		entry(i, &block, &page);
		while (last + 1 < s_entries && (entry(last + 1, &b, &p), b == block))
			last++;
		if (block >= ni->blocks) {
			if (!put) {
				LOG_INF("block %u: not in the chip", block);
				failures++;
			}
		} else if (block_same(block, i, last)) {
			if (!put)
				LOG_INF("block %u: as the backup has it", block);
		} else if (!may_put(block)) {
			if (!put) {
				LOG_INF("block %u: differs, and may not be changed", block);
				failures++;
			}
		} else if (put) {
			if (put_block(block, i, last))
				failures++;
		} else {
			LOG_INF("block %u: differs", block);
			(*differ)++;
		}
		i = last + 1;
	}
	return failures;
}

int main(void)
{
	const struct nand_info *ni;
	uint32_t failures, differ = 0;

	if (!device_is_ready(s_nand)) {
		LOG_INF("no raw NAND");
		exit(1);
	}
	ni = nand_info(s_nand);
	s_spare_size = sys_get_le32(s_blocks + 12);
	s_entries = sys_get_le32(s_blocks + 16);
	s_chip_spare = ni->spare_size;
	if (sizeof(s_blocks) < HEAD || memcmp(s_blocks, "JNSPUT01", 8) ||
	    sys_get_le32(s_blocks + 8) != ni->page_size || ni->page_size != PAGE ||
	    s_spare_size < s_chip_spare || s_spare_size > SPARE || s_entries == 0 ||
	    !past_spare_erased()) {
		LOG_INF("the blocks built in are not of this chip's pages");
		exit(1);
	}
	LOG_INF("%u entries, pages of %u and %u spare bytes, %u of them the chip's", s_entries,
		PAGE, s_spare_size, s_chip_spare);
	failures = each_block(false, &differ);
	if (differ && ask_write("nandput"))
		failures += each_block(true, NULL);
	else if (differ)
		LOG_INF("%u block(s) to put back, none written", differ);
	LOG_INF("%u failure(s)", failures);
	exit(failures ? 1 : 0);
	return 0;
}
