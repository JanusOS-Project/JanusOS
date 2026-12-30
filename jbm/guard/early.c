// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The flash in PRE_KERNEL_1, see early.h. The backup table is written page by page as ftab_write()
 * writes it, its table's pages and then its state's, any between left erased, each read back before
 * the next. The page is built again to check what is read back, a little at a time, so that one
 * page's room is all it takes.
 */
#include "jbm/guard/early.h"

#include "janus/drivers/nand.h"

#include <zephyr/devicetree.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

#define BACKUP_OFF DT_REG_ADDR(DT_NODELABEL(ftab_backup_partition))
/* The largest page the early operations drive */
#define PAGE_MAX 4096u
/* What of a page is built again at a time to check it */
#define CHECK_STEP 64u

/*
 * sifli_bbm's table of the blocks it swapped for spare ones (hal_sifli's sifli_bbm.h), a page of
 * the chip's last 1/32: swaps ends with an entry of zeros. Its top bit of version tells its two
 * copies apart
 */
#define BBM_MAGIC   0x5366424du
#define BBM_VERSION 0x7fffffffu
#define BBM_SWAPS   124
struct bbm_table {
	uint32_t magic;
	uint32_t version;
	uint16_t counts[4];
	/* Of all before it, and of swaps, which neither sifli_bbm nor the boot loader checks */
	uint32_t head_crc;
	uint32_t swaps_crc;
	struct {
		uint16_t logical;
		uint16_t physical;
	} swaps[BBM_SWAPS];
};

BUILD_ASSERT(sizeof(struct bbm_table) == 520);

static struct nand_early_geometry s_g;
/* The first of the chip's blocks that are sifli_bbm's own, and the table found there, if any */
static uint32_t s_spare;
static struct bbm_table s_bbm;
static uint8_t s_page[PAGE_MAX] __aligned(4);

/* The newest table whose head checks, as sifli_bbm and the boot loader take it; s_bbm 0 if none */
static void find_swaps(void)
{
	const struct bbm_table *t = (const struct bbm_table *)s_page;

	memset(&s_bbm, 0, sizeof(s_bbm));
	for (uint32_t b = s_spare; b < s_g.blocks; b++) {
		for (uint32_t p = 0; p < s_g.pages_per_block; p++) {
			if (nand_early_read(b * s_g.pages_per_block + p, s_page, sizeof(*t)) < 0 ||
			    t->magic != BBM_MAGIC)
				break;
			if (t->head_crc ==
				    crc32_ieee(s_page, offsetof(struct bbm_table, head_crc)) &&
			    (t->version & BBM_VERSION) > (s_bbm.version & BBM_VERSION))
				s_bbm = *t;
		}
	}
}

int early_start(struct nand_early_geometry *g)
{
	int rc = nand_early_geometry(&s_g);

	if (rc == 0 && (s_g.page_size > PAGE_MAX || s_g.page_size % CHECK_STEP != 0))
		rc = -ENODEV;
	if (rc != 0)
		return rc;
	s_spare = s_g.blocks - s_g.blocks / 32;
	find_swaps();
	*g = s_g;
	return 0;
}

/* The chip's block that block b of the flash is in: a spare one for one swapped */
static uint32_t block_at(uint32_t b)
{
	for (size_t i = 0; b != 0 && i < BBM_SWAPS && s_bbm.swaps[i].logical != 0; i++) {
		if (s_bbm.swaps[i].logical == b && s_bbm.swaps[i].physical >= s_spare &&
		    s_bbm.swaps[i].physical < s_g.blocks)
			return s_bbm.swaps[i].physical;
	}
	return b;
}

int early_read(uint32_t off, void *buf, size_t len)
{
	uint8_t *p = buf;

	while (len > 0) {
		uint32_t page = off / s_g.page_size, in = off % s_g.page_size;
		uint32_t at = block_at(page / s_g.pages_per_block) * s_g.pages_per_block +
			      page % s_g.pages_per_block;
		size_t n = MIN(len, s_g.page_size - in);
		int rc = nand_early_read(at, s_page, in + n);

		if (rc < 0)
			return rc;
		memcpy(p, s_page + in, n);
		off += n;
		p += n;
		len -= n;
	}
	return 0;
}

/* Page i of the backup, as written to run slot, against what s_page read back of it */
static bool page_is(const struct ftab *t, enum ftab_slot slot, uint32_t i, uint32_t size)
{
	uint8_t want[CHECK_STEP];

	for (uint32_t at = 0; at < size; at += CHECK_STEP) {
		ftab_backup_page(t, slot, i * size + at, want, CHECK_STEP);
		if (memcmp(s_page + at, want, CHECK_STEP) != 0)
			return false;
	}
	return true;
}

int early_backup_write(const struct ftab *t, enum ftab_slot slot, bool *left)
{
	const uint32_t size = s_g.page_size;
	uint32_t block, first, table, state;
	int rc, erased;

	BUILD_ASSERT(FTAB_INFO_OFFSET % 2048 == 0, "the state on a page of its own");
	*left = false;
	if (size == 0)
		return -ENODEV;
	block = block_at(BACKUP_OFF / (size * s_g.pages_per_block));
	/* Of a chip that is only read, this block and no other, for as long as it is written */
	rc = s_g.read_only ? nand_early_unlock(block) : 0;
	if (rc != 0)
		return rc;
	first = block * s_g.pages_per_block + BACKUP_OFF / size % s_g.pages_per_block;
	table = DIV_ROUND_UP(sizeof(*t), size);
	state = FTAB_INFO_OFFSET / size;

	erased = nand_early_erase(block);
	rc = erased;
	/*
	 * The state last, once all before it read back right: until it is in, the boot loader goes
	 * by the table at 0x0
	 */
	for (uint32_t i = 0; rc == 0 && i <= state; i++) {
		if (i >= table && i < state)
			continue;
		ftab_backup_page(t, slot, i * size, s_page, size);
		rc = nand_early_write(first + i, s_page, size);
		if (rc == 0)
			rc = nand_early_read(first + i, s_page, size);
		if (rc >= 0)
			rc = page_is(t, slot, i, size) ? 0 : -EIO;
	}
	/* Whatever went in, none of it, so that the boot loader does go by 0x0 */
	*left = erased == 0 && rc != 0 && nand_early_erase(block) != 0;
	if (s_g.read_only)
		(void)nand_early_unlock(NAND_LOCKED);
	return rc;
}
