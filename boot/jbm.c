// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The version of the JBM the watch boots, see boot/jbm.h.
 */
#include "boot/jbm.h"

#include "boot/boot.h"
#include "boot/layout.h"

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define JBM_NAME "Janus Boot Manager"
#define PAGE_SIZE \
	DT_PROP(DT_MEM_FROM_MAPPED_PARTITION(DT_NODELABEL(jbm_a_partition)), write_block_size)

BUILD_ASSERT(sizeof(struct ftab) >= PAGE_SIZE, "the room for a table does not hold a page");
BUILD_ASSERT(sizeof(JBM_NAME) - 1 <= BOOT_VERSION_NAME);

/*
 * The table the boot loader took for sure, and the places it is for. A backup that is none is
 * -EBADMSG; one of which a page does not read is not, but the flash's -EFAULT: the boot loader does
 * not look at the ECC, and may have gone by it (ftab_read_effective())
 */
static int read_table(struct ftab *t)
{
	int rc = ftab_read(FTAB_MAIN, t, NULL);

	if (rc != 0)
		return rc;
	layout_choose(FTAB_MAIN, t);
	rc = ftab_read(FTAB_BACKUP, t, NULL);
	return rc == -EBADMSG ? ftab_read(FTAB_MAIN, t, NULL) : rc;
}

static bool erased(const uint8_t *page, size_t len, uint8_t value)
{
	for (size_t i = 0; i < len; i++) {
		if (page[i] != value)
			return false;
	}
	return true;
}

/* The version of the program in the first len bytes of a slot into s, by way of page */
static int scan(const struct flash_area *fa, size_t len, uint8_t *page, struct boot_version_scan *s)
{
	boot_version_start(s, JBM_NAME);
	for (size_t at = 0; at < len; at += PAGE_SIZE) {
		size_t n = MIN(PAGE_SIZE, len - at);
		int rc = flash_area_read(fa, at, page, n);

		if (rc != 0)
			return rc;
		/*
		 * Past the program's end, which the tables do not have: their length is the slot's
		 * (ftab_main_known()). What an earlier, longer program left there is not this one's
		 */
		if (erased(page, n, flash_area_erased_val(fa)))
			return at == 0 ? -ENOEXEC : -ENODATA;
		if (at == 0 && boot_image_check(page, len, true) != 0)
			return -ENOEXEC;
		boot_version_feed(s, page, n);
		if (boot_version(s) != NULL)
			return 0;
		k_yield();
	}
	return -ENODATA;
}

int boot_jbm_version(struct ftab *t, char version[BOOT_VERSION_LEN + 1])
{
	const struct flash_area *fa;
	struct boot_version_scan s;
	enum ftab_slot slot;
	uint32_t len;
	int rc;

	version[0] = '\0';
	rc = read_table(t);
	if (rc == 0)
		rc = ftab_running(t, &slot);
	if (rc != 0)
		return rc;
	len = t->imgs[(slot == FTAB_SLOT_A ? FTAB_PART_CODE_A : FTAB_PART_CODE_B) - 2].length;
	rc = layout_open(slot == FTAB_SLOT_A ? BOOT_TARGET_JBM_A : BOOT_TARGET_JBM_B, &fa);
	if (rc != 0)
		return rc;
	/* The table is not needed any more: its room is the page's */
	rc = scan(fa, MIN(len, fa->fa_size), (uint8_t *)t, &s);
	flash_area_close(fa);
	if (rc == 0)
		strcpy(version, boot_version(&s) + sizeof(JBM_NAME));
	return rc;
}
