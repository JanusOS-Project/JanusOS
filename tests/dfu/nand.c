// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The made-up NAND of nand.h, read the way a raw NAND driver reads.
 */
#include "nand.h"

#include <errno.h>
#include <string.h>

#define PAGE_SIZE  2048
#define SPARE_SIZE 64
#define PPB	   4
#define BAD_BLOCK  1

unsigned int nand_ends;
int nand_status;
uint32_t nand_progress, nand_progress_total;

static int read_page(uint32_t block, uint32_t page, void *data, void *spare, void *user)
{
	uint32_t index = block * PPB + page;
	uint8_t *d = data, *s = spare;

	(void)user;
	/* The pattern of model.mjs nandPage() */
	for (uint32_t i = 0; i < PAGE_SIZE; i++)
		d[i] = (uint8_t)(index * 7 + i * 13 + (i >> 8));
	for (uint32_t j = 0; j < SPARE_SIZE; j++)
		s[j] = (uint8_t)(index * 3 + j);
	/* The bad block marker: the first spare byte of the block's first page */
	if (index == BAD_BLOCK * PPB)
		s[0] = 0;
	if (index == 5)
		return 2;
	if (index == 9)
		return -EBADMSG;
	if (index == 10)
		return -EIO;
	return 0;
}

static int is_bad(uint32_t block, void *user)
{
	(void)user;
	return block == BAD_BLOCK;
}

static void progress(uint32_t done, uint32_t total, void *user)
{
	(void)user;
	nand_progress = done;
	nand_progress_total = total;
}

static void end(int status, void *user)
{
	(void)user;
	nand_ends++;
	nand_status = status;
}

const struct dfu_backup nand_backup = {
	.page_size = PAGE_SIZE,
	.spare_size = SPARE_SIZE,
	.pages_per_block = PPB,
	.blocks = 3,
	.nand_id = { 0xef, 0xaa, 0x21 },
	.nand_id_len = 3,
	.read_page = read_page,
	.is_bad = is_bad,
	.progress = progress,
	.end = end,
};

void nand_reset(void)
{
	nand_ends = 0;
	nand_status = 1;
	nand_progress = 0;
	nand_progress_total = 0;
}
