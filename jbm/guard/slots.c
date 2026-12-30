// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's two slots and the backup table, see slots.h.
 */
#include "jbm/guard/slots.h"

#include "jbm/guard/own.h"
#include "jbm/guard/record.h"

#include "osal/osal.h"

#include <zephyr/logging/log.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

static uint8_t s_page[REGION_PAGE];

static char slot_name(enum ftab_slot slot)
{
	return slot == FTAB_SLOT_B ? 'B' : 'A';
}

/* What the record has of a slot */
static const struct boot_slot *slot_rec(const struct boot_rec_state *rec, enum ftab_slot slot)
{
	return &rec->slot[slot == FTAB_SLOT_B ? BOOT_TARGET_JBM_B : BOOT_TARGET_JBM_A];
}

enum region slots_region(enum ftab_slot slot)
{
	return slot == FTAB_SLOT_B ? REGION_JBM_B : REGION_JBM_A;
}

/* 11 KB: not on a stack */
static struct ftab s_backup;

bool slots_backup_reads(void)
{
	return ftab_read(FTAB_BACKUP, &s_backup, NULL) == 0;
}

bool slots_taken_over(enum ftab_slot *slot)
{
	enum ftab_slot s;

	if (!slots_backup_reads() || ftab_running(&s_backup, &s) != 0)
		return false;
	if (slot != NULL)
		*slot = s;
	return true;
}

/* CRC-32 of len bytes of the flash from off, in no region; false if one did not read */
static bool flash_crc(uint32_t off, size_t len, uint32_t *crc)
{
	*crc = 0;
	for (size_t at = 0; at < len; at += sizeof(s_page)) {
		size_t n = MIN(sizeof(s_page), len - at);

		if (region_flash_read(off + at, s_page, n) != 0)
			return false;
		*crc = crc32_ieee_update(*crc, s_page, n);
		/* A slot is MBs: watched as it goes (osal/wdog.h) */
		osal_wdog_feed();
	}
	return true;
}

bool slots_holds_me(uint32_t off, size_t len, uint32_t *crc)
{
	if (!flash_crc(off, len, crc) || !own_is_at(off, len, *crc))
		return false;
#if !defined(CONFIG_SOC_FAMILY_SF32) && !defined(CONFIG_JBM_TEST_WHOLE)
	if (region_flash_read(off, s_page, 4) != 0)
		return false;
	return s_page[0] != 0xff || s_page[1] != 0xff || s_page[2] != 0xff || s_page[3] != 0xff;
#else
	return true;
#endif
}

bool slots_whole(const struct boot_rec_state *rec, enum ftab_slot slot)
{
	const struct boot_slot *s = slot_rec(rec, slot);
	const enum region r = slots_region(slot);
	uint32_t crc;

	return s->image_ok && s->code.len != 0 && s->code.len <= region_size(r) &&
	       flash_crc(region_offset(r), s->code.len, &crc) && crc == s->code.crc;
}

bool slots_is_me(const struct boot_rec_state *rec, enum ftab_slot slot)
{
	const struct boot_slot *s = slot_rec(rec, slot);

	return s->image_ok && s->code.len != 0 &&
	       own_is_at(region_offset(slots_region(slot)), s->code.len, s->code.crc) &&
	       slots_whole(rec, slot);
}

int slots_copy_a(uint32_t off, size_t len, uint32_t crc)
{
	uint32_t has;
	int rc;

	rc = region_erase(REGION_JBM_A, 0, ROUND_UP(len, region_block()));
	for (size_t at = 0; rc == 0 && at < len; at += sizeof(s_page)) {
		size_t n = MIN(sizeof(s_page), len - at);

		osal_wdog_feed();
		rc = region_flash_read(off + at, s_page, n);
		if (rc == 0) {
			memset(s_page + n, 0xff, sizeof(s_page) - n);
			rc = region_write(REGION_JBM_A, at, s_page, sizeof(s_page));
		}
	}
	if (rc != 0)
		return rc;
	LOG_DBG("%u bytes copied from 0x%x to %s", (unsigned int)len, (unsigned int)off,
		region_name(REGION_JBM_A));
	if (!flash_crc(region_offset(REGION_JBM_A), len, &has) || has != crc) {
		LOG_ERR("%s does not read back as copied", region_name(REGION_JBM_A));
		return -EIO;
	}
	return 0;
}

/* Slot A's record */
static int record(enum boot_rec_type type, const struct boot_rec_image *code)
{
	return record_append(type, BOOT_TARGET_JBM_A, code, NULL, BOOT_TARGET_NONE, NULL);
}

int slots_mend_a(const struct boot_rec_state *rec)
{
	const struct boot_rec_image code = slot_rec(rec, FTAB_SLOT_B)->code;
	int rc;

	if (!slots_is_me(rec, FTAB_SLOT_B)) {
		LOG_ERR("not slot B's program, slot A not made whole by it");
		return -ENOENT;
	}
	LOG_WRN("slot A, which 0x0 runs, gets slot B's JBM, %u bytes", (unsigned int)code.len);
	rc = record(BOOT_REC_PREPARED, NULL);
	if (rc == 0)
		rc = slots_copy_a(region_offset(REGION_JBM_B), code.len, code.crc);
	if (rc == 0)
		rc = record(BOOT_REC_IMAGE_OK, &code);
	if (rc == 0)
		rc = record(BOOT_REC_CONFIRMED, NULL);
	if (rc != 0)
		LOG_ERR("slot A not made whole (%d)", rc);
	else
		LOG_INF("slot A is whole again");
	return rc;
}

int slots_run(enum ftab_slot slot)
{
	static struct boot_rec_state rec;
	int rc = boot_rec_scan(&rec);

	if (rc == 0 && !slots_whole(&rec, FTAB_SLOT_A))
		rc = slots_mend_a(&rec);
	if (rc != 0) {
		LOG_ERR("slot A holds no whole JBM (%d), the backup table not written to run %c",
			rc, slot_name(slot));
		return rc;
	}
	rc = region_hold();
	if (rc != 0)
		return rc;
	/* The whole slot, however long its JBM is, as the original tables have it */
	rc = ftab_install(slot, region_size(slots_region(slot)));
	region_release();
	return rc;
}
