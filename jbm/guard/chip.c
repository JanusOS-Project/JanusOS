// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The NAND chip, see chip.h.
 */
#include "jbm/guard/chip.h"

#include "janus/drivers/nand.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

#define MAIN_OFF   DT_REG_ADDR(DT_NODELABEL(ftab_partition))
#define BACKUP_OFF DT_REG_ADDR(DT_NODELABEL(ftab_backup_partition))

/* NULL on a board whose raw NAND has no driver yet */
static const struct device *const s_nand = DEVICE_DT_GET_OR_NULL(DT_NODELABEL(nand));
static struct chip s_chip;

BUILD_ASSERT(sizeof(s_chip.id) == sizeof(((struct nand_info *)0)->id));

const struct chip *chip_get(void)
{
	const struct nand_info *ni;

	if (!device_is_ready(s_nand))
		return NULL;
	ni = nand_info(s_nand);
	memcpy(s_chip.id, ni->id, sizeof(s_chip.id));
	s_chip.page_size = ni->page_size;
	s_chip.spare_size = ni->spare_size;
	s_chip.pages_per_block = ni->pages_per_block;
	s_chip.blocks = ni->blocks;
	s_chip.read_only = ni->read_only;
	return &s_chip;
}

int chip_read(uint32_t block, uint32_t page, void *data, void *spare)
{
	const struct nand_info *ni;

	if (!device_is_ready(s_nand))
		return -ENODEV;
	ni = nand_info(s_nand);
	return nand_read(s_nand, block, page, 0, data, ni->page_size, spare, ni->spare_size);
}

int chip_read_at(uint32_t off, void *buf, size_t len)
{
	const struct nand_info *ni;
	uint8_t *p = buf;

	if (!device_is_ready(s_nand))
		return -ENODEV;
	ni = nand_info(s_nand);
	while (len > 0) {
		uint32_t page = off / ni->page_size, in = off % ni->page_size;
		size_t n = MIN(len, ni->page_size - in);
		int rc = nand_read(s_nand, page / ni->pages_per_block, page % ni->pages_per_block,
				   in, p, n, NULL, 0);

		if (rc < 0)
			return rc;
		off += n;
		p += n;
		len -= n;
	}
	return 0;
}

int chip_read_table(enum ftab_copy which, struct ftab *t)
{
	int rc = chip_read_at(which == FTAB_MAIN ? MAIN_OFF : BACKUP_OFF, t, sizeof(*t));

	if (rc != 0)
		return rc;
	return t->magic == FTAB_MAGIC ? 0 : -EBADMSG;
}

int chip_is_bad(uint32_t block)
{
	if (!device_is_ready(s_nand))
		return -ENODEV;
	return nand_is_bad(s_nand, block);
}
