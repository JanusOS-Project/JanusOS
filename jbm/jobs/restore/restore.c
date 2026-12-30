// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Restoring the watch's own firmware, see restore.h. The table written is the one the boot loader
 * goes by now, byte for byte but for which slot runs: each slot's image header stays as it is. Its
 * own writing, not ftab_write(), which takes only tables of Janus's slots. The other slot is
 * trusted only as far as can be checked without signing keys: it is inside the flash, apart from
 * JBM's slot, its image header is one the boot loader copies to FTAB_CODE_XIP and runs as it is
 * (plain, a length that fits), it starts with an Arm vector table (the initial SP in the HCPU's
 * SRAM, a Thumb reset vector inside the image as the code's 0x10000000 alias has it), it is not a
 * copy of JBM, and nothing is written yet: once the boot record has the takeover begun, or JBM or
 * JanusOS in a slot, none of the watch's own firmware is gone back to, wherever its slots are. The
 * tables must agree on where the slots are.
 */
#include "jbm/jobs/restore.h"

#include "jbm/guard/bytes.h"
#include "jbm/guard/region.h"
#include "jbm/watch/vendor.h"

#include "boot/record.h"

#include "boot/ftab.h"
#include "boot/layout.h"
#include "osal/log.h"

#include <errno.h>
#include <stddef.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm_restore, CONFIG_JBM_RESTORE_LOG_LEVEL);

#define PAGE REGION_PAGE

/* As much of the two slots as is compared, to tell JBM's from the other program */
#define COMPARE 4096u

/* The table to write, as restore_check() made it, and the one at 0x0; 11 KB each */
static struct ftab s_t, s_main;
/* The flash's size, as its device has it */
static uint32_t s_chip;
static uint8_t s_page[PAGE], s_other[PAGE];
/* restore_check() passed: s_t runs JBM's slot s_from, to run s_to */
static bool s_checked;
static unsigned int s_from, s_to;

static char slot_name(unsigned int part)
{
	return part == FTAB_PART_CODE_A ? 'A' : 'B';
}

/* A partition's offset in the flash, or UINT32_MAX for one not wholly in it */
static uint32_t flash_off(const struct ftab_part *p)
{
	uint32_t off = p->base - FTAB_NAND_BASE;

	if (p->base < FTAB_NAND_BASE || p->size > s_chip || off > s_chip - p->size)
		return UINT32_MAX;
	return off;
}

/* Whether the first COMPARE bytes at a and b are the same */
static int same(uint32_t a, uint32_t b, bool *equal)
{
	*equal = false;
	for (uint32_t at = 0; at < COMPARE; at += PAGE) {
		int rc = region_flash_read(a + at, s_page, PAGE);

		if (rc == 0)
			rc = region_flash_read(b + at, s_other, PAGE);
		if (rc != 0)
			return rc;
		if (memcmp(s_page, s_other, PAGE) != 0)
			return 0;
	}
	*equal = true;
	return 0;
}

/*
 * Whether the boot record has anything begun: the takeover, which comes before all else, JBM's
 * slots' or JanusOS's. A record that does not read says yes.
 */
static bool begun(void)
{
	static struct boot_rec_state rec;

	if (boot_rec_scan(&rec) != 0)
		return true;
	for (int t = 0; t < BOOT_TARGET_COUNT; t++) {
		if (rec.slot[t].image_seq != 0)
			return true;
	}
	return false;
}

/*
 * Whether len bytes at off may hold something JBM or JanusOS wrote, on a watch of model m: once
 * anything was begun, by a JBM of whatever layout, any slot may, as the takeover goes over both.
 * Before, on a model JBM installs on, whose slots it knows, none is where a JanusOS of before may
 * have left its own things; on one it installs nothing on they may be anywhere.
 */
static bool written(enum model m, uint32_t off, uint32_t len)
{
	static const enum region r[] = { REGION_CRASH, REGION_LOG, REGION_SYS };

	/* The boot record too, which is janus_boot's, no region */
	const uint32_t rec = region_record_offset();
	const uint32_t rec_size = region_record_size();

	if (begun())
		return true;
	if (!model_installable(m))
		return false;
	for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
		uint32_t start = region_offset(r[i]);

		if (off < start + region_size(r[i]) && start < off + len)
			return true;
	}
	return off < rec + rec_size && rec < off + len;
}

/* The checks of the slot to run, see the top of the file */
static int check_slot(enum model m, const char **why)
{
	const struct ftab_part *x = &s_t.part[s_from], *y = &s_t.part[s_to];
	const struct ftab_img *img = &s_t.imgs[s_to - 2];
	uint32_t xo = flash_off(x), yo = flash_off(y), vec[2];
	bool equal;
	int rc;

	if (xo == UINT32_MAX || yo == UINT32_MAX || (yo < xo + x->size && xo < yo + y->size)) {
		*why = "The vendor's other slot is not in the flash.";
		return -EINVAL;
	}
	/* The boot loader copies the image to FTAB_CODE_XIP, which the checks below assume */
	if (!ftab_image_plain(img, y)) {
		*why = "The vendor's other slot has no image it can run.";
		return -EINVAL;
	}
	rc = region_flash_read(yo, vec, sizeof(vec));
	if (rc != 0) {
		*why = "The vendor's other slot does not read.";
		return rc;
	}
	if (!ftab_image_vectors(img, vec)) {
		LOG_INF("slot %c starts 0x%08x 0x%08x", slot_name(s_to), vec[0], vec[1]);
		*why = "The vendor's other slot does not hold a program.";
		return -EINVAL;
	}
	rc = same(xo, yo, &equal);
	if (rc != 0) {
		*why = "The vendor's other slot does not read.";
		return rc;
	}
	if (equal) {
		*why = "The vendor's other slot holds JBM too.";
		return -EINVAL;
	}
	/*
	 * Only what JBM has not written still holds the watch's own firmware. Last: the checks
	 * above still say what else is wrong with the slot.
	 */
	if (written(m, yo, y->size)) {
		*why = "The vendor's other slot is where JanusOS goes.";
		return -EINVAL;
	}
	return 0;
}

/* Whether the table at 0x0 has the two code slots where t has them; not if it does not read */
static bool main_agrees(const struct ftab *t)
{
	const size_t slot = sizeof(t->part[0]);

	return ftab_read(FTAB_MAIN, &s_main, NULL) == 0 &&
	       memcmp(&s_main.part[FTAB_PART_CODE_A], &t->part[FTAB_PART_CODE_A], slot) == 0 &&
	       memcmp(&s_main.part[FTAB_PART_CODE_B], &t->part[FTAB_PART_CODE_B], slot) == 0;
}

bool restore_backup_torn(void)
{
	enum ftab_copy which;
	enum ftab_slot janus;

	/* No table, or one taken over, is no way back at all: restore_check() says which */
	if (layout_is_old() || ftab_read_effective(&s_t, &which) != 0 ||
	    ftab_running(&s_t, &janus) == 0 || (which != FTAB_BACKUP && begun()))
		return false;
	return which != FTAB_BACKUP || !main_agrees(&s_t);
}

/* The checks of restore_check() */
static int check(enum model m, const char **why)
{
	const struct vendor_info *vi;
	enum ftab_copy which;
	enum ftab_slot janus;
	uint32_t running;
	int rc;

	s_checked = false;
	*why = NULL;
	vi = model_vendor();
	if (vi != NULL && vi->name[0] != '\0')
		LOG_INF("the watch: %s, \"%s\" id %u, firmware %s", model_name(m), vi->name,
			(unsigned int)vi->type_id, vi->version);
	else
		LOG_INF("the watch: %s, nothing read of it", model_name(m));
	rc = ftab_read_effective(&s_t, &which);
	if (rc != 0) {
		LOG_INF("no table (%d)", rc);
		*why = "The watch's table does not read.";
		return rc;
	}
	/*
	 * Taken over, the backup runs one of JBM's slots, over the original ones; where it does not
	 * read, the record tells, the table at 0x0 being the original for good. One in the old
	 * places is taken over whatever they say, 0x0 being JBM's
	 */
	if (layout_is_old() || ftab_running(&s_t, &janus) == 0 ||
	    (which != FTAB_BACKUP && begun())) {
		*why = "The watch is taken over: the vendor's firmware is gone.";
		LOG_WRN("refused, %s", *why);
		return -EINVAL;
	}
	/*
	 * An update of the watch's own firmware changes only which slot runs: where both tables
	 * read, a backup whose slots are not the table's at 0x0 was written by something else
	 */
	if (which == FTAB_BACKUP && !main_agrees(&s_t)) {
		*why = "The watch's two tables do not agree.";
		LOG_WRN("refused, %s", *why);
		return -EINVAL;
	}
	running = s_t.running_imgs[FTAB_CORE_HCPU];
	if (running == ftab_img_addr(FTAB_PART_CODE_A)) {
		s_from = FTAB_PART_CODE_A;
		s_to = FTAB_PART_CODE_B;
	} else if (running == ftab_img_addr(FTAB_PART_CODE_B)) {
		s_from = FTAB_PART_CODE_B;
		s_to = FTAB_PART_CODE_A;
	} else {
		LOG_INF("the table runs 0x%08x", running);
		*why = "The watch runs none of the vendor's slots.";
		return -EINVAL;
	}
	LOG_INF("the %s table runs slot %c, the vendor's is %c",
		which == FTAB_BACKUP ? "backup" : "0x0", slot_name(s_from), slot_name(s_to));
	LOG_DBG("slot A at 0x%x, %u bytes; slot B at 0x%x, %u bytes",
		(unsigned int)flash_off(&s_t.part[FTAB_PART_CODE_A]),
		(unsigned int)s_t.imgs[FTAB_PART_CODE_A - 2].length,
		(unsigned int)flash_off(&s_t.part[FTAB_PART_CODE_B]),
		(unsigned int)s_t.imgs[FTAB_PART_CODE_B - 2].length);
	rc = check_slot(m, why);
	if (rc != 0) {
		LOG_WRN("refused, %s", *why);
		return rc;
	}
	LOG_INF("slot %c holds the watch's own firmware, %u bytes", slot_name(s_to),
		s_t.imgs[s_to - 2].length);
	s_checked = true;
	return 0;
}

int restore_check(enum model m, const char **why)
{
	/* The flash's size as its driver has it, not a model's: a slot past it does not read */
	s_chip = (uint32_t)MIN(region_flash_size(), UINT32_MAX);
	return check(m, why);
}

/* A page of the backup, to run slot to: written, and read back before anything goes on */
static int put_page(enum ftab_slot to, uint32_t off)
{
	int rc;

	ftab_backup_page(&s_t, to, off, s_page, PAGE);
	rc = region_restore_write(off, s_page, PAGE);
	if (rc == 0)
		rc = region_read(REGION_FTAB_BACKUP, off, s_other, PAGE);
	if (rc == 0 && memcmp(s_page, s_other, PAGE) != 0)
		rc = -EIO;
	return rc;
}

int restore_write(void)
{
	const enum ftab_slot to = s_to == FTAB_PART_CODE_A ? FTAB_SLOT_A : FTAB_SLOT_B;
	int rc, undo;

	_Static_assert(ROUND_UP(sizeof(struct ftab), PAGE) <= FTAB_INFO_OFFSET,
		       "the table's pages before the state's");
	_Static_assert(FTAB_INFO_OFFSET % PAGE == 0, "the state on a page of its own");
	if (!s_checked)
		return -EINVAL;
	s_t.running_imgs[FTAB_CORE_HCPU] = ftab_img_addr(s_to);
	LOG_INF("writing the backup table, to run slot %c", slot_name(s_to));

	rc = region_restore_erase(0, region_block());
	if (rc != 0) {
		LOG_ERR("erasing the backup table failed (%d)", rc);
		return rc;
	}
	/* The state last, once all of the table read back: with it the boot loader takes both */
	for (uint32_t off = 0; rc == 0 && off < sizeof(s_t); off += PAGE)
		rc = put_page(to, off);
	if (rc == 0)
		rc = put_page(to, FTAB_INFO_OFFSET);
	if (rc != 0) {
		LOG_ERR("writing the backup table failed (%d)", rc);
		/*
		 * Whatever went in, none of it: the boot loader goes by the table at 0x0, which
		 * runs the original slot A. That is JBM again, if it is in A, or the watch's own
		 * firmware, where this restore was to go, if JBM is in B
		 */
		undo = region_restore_erase(0, region_block());
		if (undo != 0)
			LOG_ERR("the backup table not erased again (%d)", undo);
		return rc;
	}
	LOG_INF("done, slot %c runs", slot_name(s_to));
	return 0;
}
