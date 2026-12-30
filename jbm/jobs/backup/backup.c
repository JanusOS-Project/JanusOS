// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The backup, see backup.h, through dfu: the web page asks for the NAND's pages, and the link reads
 * them here, as they are on the chip: past the flash device and its bad block layer, every page
 * with its spare bytes, bad blocks too, from the devicetree's nand.
 */
#include "jbm/jobs/backup.h"

#include "jbm/guard/chip.h"

#include "osal/osal.h"

#include <errno.h>
#include <string.h>

static osal_sem_t s_over;
static int s_status;
static bool s_offered;
static void (*s_progress)(uint32_t done, uint32_t total, void *user);

static int read_page(uint32_t block, uint32_t page, void *data, void *spare, void *user)
{
	(void)user;
	return chip_read(block, page, data, spare);
}

static int is_bad(uint32_t block, void *user)
{
	(void)user;
	return chip_is_bad(block);
}

static void progress(uint32_t done, uint32_t total, void *user)
{
	s_progress(done, total, user);
}

static void end(int status, void *user)
{
	(void)user;
	s_status = status;
	s_offered = false;
	osal_sem_post(s_over);
}

static struct dfu_backup s_backup = {
	.read_page = read_page,
	.is_bad = is_bad,
	.progress = progress,
	.end = end,
};

/* Not on a board whose raw NAND has no driver yet */
bool backup_possible(void)
{
	return chip_get() != NULL;
}

int backup_offer(void (*on_progress)(uint32_t done, uint32_t total, void *user))
{
	const struct chip *c = chip_get();

	if (s_over == NULL)
		s_over = osal_sem_create(0, 1);
	if (s_over == NULL)
		return -ENOMEM;
	if (c == NULL)
		return -ENODEV;
	s_backup.page_size = c->page_size;
	s_backup.spare_size = c->spare_size;
	s_backup.pages_per_block = c->pages_per_block;
	s_backup.blocks = c->blocks;
	memcpy(s_backup.nand_id, c->id, sizeof(c->id));
	s_backup.nand_id_len = sizeof(c->id);
	s_progress = on_progress;
	s_offered = true;
	return 0;
}

int backup_wait(uint32_t ms)
{
	int rc;

	/* The link reads the chip, and is watched as it does: this thread only waits */
	osal_wdog_idle();
	rc = osal_sem_wait(s_over, ms);
	osal_wdog_feed();
	return rc == OSAL_OK ? s_status : -EAGAIN;
}

void backup_withdraw(void)
{
	s_offered = false;
	/* An end that came meanwhile is not the next offer's */
	while (osal_sem_wait(s_over, OSAL_NO_WAIT) == OSAL_OK)
		;
}

const struct dfu_backup *backup_offered(void)
{
	return s_offered ? &s_backup : NULL;
}
