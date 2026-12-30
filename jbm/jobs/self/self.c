// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM updating itself, see self.h.
 */
#include "jbm/jobs/self.h"

#include "jbm/guard/bytes.h"
#include "jbm/guard/own.h"
#include "jbm/guard/record.h"
#include "jbm/guard/region.h"
#include "jbm/guard/slots.h"
#include "jbm/guard/test_switch.h"

#include "boot/boot.h"
#include "boot/ftab.h"
#include "osal/log.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm_self, CONFIG_JBM_SELF_LOG_LEVEL);

#define PAGE REGION_PAGE

/* The program coming in: its slot, and what has come of it */
static struct {
	uint8_t slot;
	enum region region;
	uint32_t size, off, crc;
	size_t fill;
	bool begun, in;
} s_in = { .slot = BOOT_TARGET_NONE };
static uint8_t s_page[PAGE];

static char slot_name(uint8_t slot)
{
	return slot == BOOT_TARGET_JBM_B ? 'B' : 'A';
}

/* The boot record changed, held as region.c's changes are */
static int record(enum boot_rec_type type, uint8_t slot, const struct boot_rec_image *code,
		  const char *text)
{
	return record_append(type, slot, code, NULL, BOOT_TARGET_NONE, text);
}

/*
 * JBM's slot the backup table runs; BOOT_TARGET_NONE before the takeover, or where it does not read
 */
static uint8_t running_slot(void)
{
	enum ftab_slot s;

	if (!slots_taken_over(&s))
		return BOOT_TARGET_NONE;
	return s == FTAB_SLOT_B ? BOOT_TARGET_JBM_B : BOOT_TARGET_JBM_A;
}

bool self_package(const struct dfu_image *imgs, size_t n)
{
	return n == 1 && imgs[0].id == DFU_IMG_JBM;
}

int self_prepare(const struct dfu_image *imgs, size_t n)
{
	size_t stage, max;
	int rc;

	if (!self_package(imgs, n))
		return DFU_ERR_FW_INVALID;
	memset(&s_in, 0, sizeof(s_in));
	/*
	 * Not while the backup does not read, which JBM's start did not set right: the boot loader
	 * may go by it all the same (ftab_read_effective()), and what runs then is not known. The
	 * slot the watch boots is never the one to write
	 */
	if (test_takeover_allowed() && !slots_backup_reads()) {
		LOG_ERR("no update of JBM while the backup table does not read");
		return DFU_ERR_FLASH;
	}
	/*
	 * On a watch to be taken over, not before: JBM's slots are over the original ones, the
	 * takeover's to write first (takeover.h)
	 */
	if (test_takeover_allowed() && !slots_taken_over(NULL)) {
		LOG_INF("no update of JBM before the takeover");
		return DFU_ERR_FW_INVALID;
	}
	/* The slot not running */
	s_in.slot = running_slot() == BOOT_TARGET_JBM_B ? BOOT_TARGET_JBM_A : BOOT_TARGET_JBM_B;
	s_in.region = s_in.slot == BOOT_TARGET_JBM_A ? REGION_JBM_A : REGION_JBM_B;
	/* Started from the stage, on trial, whether it is written to its slot first or not */
	boot_stage(&stage);
	max = MIN(stage, region_size(s_in.region));
	if (imgs[0].size < 8 || imgs[0].size > max) {
		LOG_ERR("JBM of %u bytes does not fit", (unsigned int)imgs[0].size);
		return DFU_ERR_SPACE_NOT_ENOUGH;
	}
	/* Before the first erase: the slot's JBM of before is no longer one to start */
	rc = record(BOOT_REC_PREPARED, s_in.slot, NULL, NULL);
	if (rc != 0) {
		LOG_ERR("the boot record does not write (%d)", rc);
		return DFU_ERR_FLASH;
	}
	LOG_INF("a new JBM, for slot %c", slot_name(s_in.slot));
	return 0;
}

int self_begin(uint32_t size, const struct region_watch *w)
{
	if (s_in.slot == BOOT_TARGET_NONE || size == 0)
		return -EINVAL;
	LOG_INF("receiving JBM, %u bytes, into %s", (unsigned int)size, region_name(s_in.region));
	s_in.size = size;
	s_in.off = 0;
	s_in.fill = 0;
	s_in.crc = 0;
	s_in.begun = true;
	s_in.in = false;
	return region_erase_blocks(s_in.region, size, w);
}

/* The page under way written at s_in.off */
static int flush_page(void)
{
	int rc;

	if (s_in.fill == 0)
		return 0;
	/* The first page: a JBM that would not run where it goes is not written anywhere */
	if (s_in.off == 0) {
		rc = boot_image_check(s_page, s_in.size, true);
		if (rc != 0)
			return rc;
	}
	memset(s_page + s_in.fill, 0xff, sizeof(s_page) - s_in.fill);
	rc = region_write(s_in.region, s_in.off, s_page, sizeof(s_page));
	s_in.off += sizeof(s_page);
	s_in.fill = 0;
	return rc;
}

int self_write(uint32_t off, const void *buf, size_t len)
{
	const uint8_t *p = buf;
	int rc;

	if (!s_in.begun || off != s_in.off + s_in.fill || off + len > s_in.size)
		return -EINVAL;
	s_in.crc = bytes_crc32(s_in.crc, p, len);
	while (len > 0) {
		size_t n = MIN(len, sizeof(s_page) - s_in.fill);

		memcpy(s_page + s_in.fill, p, n);
		s_in.fill += n;
		p += n;
		len -= n;
		if (s_in.fill == sizeof(s_page)) {
			rc = flush_page();
			if (rc != 0)
				return rc;
		}
	}
	if (s_in.off + s_in.fill == s_in.size)
		return flush_page();
	return 0;
}

int self_read(uint32_t off, void *buf, size_t len)
{
	if (!s_in.begun || off > s_in.size || len > s_in.size - off)
		return -EINVAL;
	return region_read(s_in.region, off, buf, len);
}

int self_end(int status)
{
	const struct boot_rec_image code = { .len = s_in.size, .crc = s_in.crc };
	int rc;

	if (status != 0 || !s_in.begun) {
		LOG_ERR("JBM did not come in (%d)", status);
		return status != 0 ? status : -EIO;
	}
	rc = record(BOOT_REC_IMAGE_OK, s_in.slot, &code, NULL);
	if (rc != 0) {
		LOG_ERR("the boot record does not write (%d)", rc);
		return rc;
	}
	s_in.in = true;
	LOG_INF("the new JBM is in slot %c, %u bytes", slot_name(s_in.slot),
		(unsigned int)s_in.size);
	LOG_DBG("its checksum 0x%08x", (unsigned int)s_in.crc);
	return 0;
}

bool self_received(void)
{
	return s_in.in;
}

int self_trial(void)
{
	const struct boot_rec_image code = { .len = s_in.size, .crc = s_in.crc };
	int rc;

	if (!s_in.in)
		return -EINVAL;
	/*
	 * Nothing counted: the trial is the record's, IMAGE_OK neither CONFIRMED nor ABANDONED,
	 * which a boot of another JBM takes for one that failed (self_boot()). The boot
	 * state's count stays JanusOS's.
	 */
	rc = region_hold();
	if (rc != 0)
		return rc;
	LOG_INF("starting JBM %c on trial", slot_name(s_in.slot));
	rc = boot_trial_start(s_in.slot, &code);
	region_release();
	return rc;
}

/*
 * Whether the program running is the one the record has in slot (own.h): a JBM started by
 * the boot loader after a trial that crashed finds the trial's handoff still there,
 * and is not the slot's
 */
static bool running_is(uint8_t slot, const struct boot_slot *s)
{
	enum region r = slot == BOOT_TARGET_JBM_B ? REGION_JBM_B : REGION_JBM_A;

	return s->code.len != 0 && own_is_at(region_offset(r), s->code.len, s->code.crc);
}

uint8_t self_started(const struct boot_rec_state *rec, bool *loaded)
{
	uint8_t slot;
	int rc = boot_started_as(&slot);

	/* The handoff is there and names no slot: started by another JBM out of its RAM (ram.h) */
	*loaded = rc == 0 && slot == BOOT_TARGET_NONE;
	if (*loaded)
		LOG_INF("loaded into RAM, no slot's");
	if (rc != 0 || (slot != BOOT_TARGET_JBM_A && slot != BOOT_TARGET_JBM_B) ||
	    !running_is(slot, &rec->slot[slot]))
		slot = BOOT_TARGET_NONE;
	if (slot != BOOT_TARGET_NONE)
		LOG_INF("started as JBM %c, on trial", slot_name(slot));
	return slot;
}

void self_boot(const struct boot_rec_state *rec, uint8_t slot)
{
	const uint8_t running = running_slot();
	int rc;

	/* Another's trial that did not come up, or never started: given up */
	for (uint8_t t = BOOT_TARGET_JBM_A; t <= BOOT_TARGET_JBM_B; t++) {
		const struct boot_slot *s = &rec->slot[t];

		if (t == slot || !s->image_ok || s->confirmed || s->abandoned)
			continue;
		/*
		 * But the JBM that runs: slot A's after a takeover cut before it was CONFIRMED,
		 * which the takeover goes on with (takeover.h). Given up it would be nothing to
		 * go back to from a later one that hangs. By the backup table as well, where it
		 * runs one of the two, as the same version sent again has the same bytes in the
		 * other slot
		 */
		if ((running == t || running == BOOT_TARGET_NONE) && running_is(t, s))
			continue;
		LOG_WRN("the new JBM %c did not come up, given up", slot_name(t));
		rc = record(BOOT_REC_ABANDONED, t, NULL, NULL);
		if (rc != 0)
			LOG_ERR("the boot record does not write (%d)", rc);
	}
}

void self_confirm(uint8_t slot)
{
	int rc;

	rc = record(BOOT_REC_CONFIRMED, slot, NULL, NULL);
	if (rc != 0) {
		LOG_INF("JBM %c not confirmed (%d)", slot_name(slot), rc);
		return;
	}
	/* Taken over, the backup runs it from now on; before, the tables stay the original */
	if (!slots_taken_over(NULL)) {
		LOG_INF("JBM %c confirmed, the tables not taken over", slot_name(slot));
		return;
	}
	rc = slots_run(slot == BOOT_TARGET_JBM_B ? FTAB_SLOT_B : FTAB_SLOT_A);
	if (rc == 0)
		LOG_INF("JBM %c confirmed, the backup table runs it", slot_name(slot));
	else
		LOG_ERR("JBM %c confirmed, the backup table not switched (%d)", slot_name(slot),
			rc);
}
