// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Taking the watch over, see takeover.h.
 */
#include "jbm/jobs/takeover.h"

#include "devinfo_write.h"

#include "jbm_version.h"

#include "jbm/watch/model.h"
#include "jbm/guard/battery.h"
#include "jbm/guard/chip.h"
#include "jbm/guard/own.h"
#include "jbm/guard/record.h"
#include "jbm/guard/restart.h"
#include "jbm/guard/region.h"
#include "jbm/guard/slots.h"
#include "jbm/guard/test_switch.h"

#include "boot/layout.h"
#include "boot/record.h"
#include "boot/state.h"
#include "boot/ftab.h"
#include "osal/log.h"

#include <errno.h>
#include <stddef.h>

LOG_MODULE_DECLARE(jbm_takeover, CONFIG_JBM_TAKEOVER_LOG_LEVEL);

/*
 * JBM's own program: on the watch what runs, where the boot loader copied
 * it; on a simulator, where nothing is, a page of the slot, the made up JBM the tests put, but
 * with CONFIG_JBM_TEST_WHOLE, as on the watch
 */
#if defined(CONFIG_SOC_FAMILY_SF32) || defined(CONFIG_JBM_TEST_WHOLE)
#define OWN_SIZE own_size()
#else
#define OWN_SIZE ((size_t)REGION_PAGE)
#endif

/* 11 KB each: not on a stack */
static struct ftab s_t, s_main;
static struct boot_rec_state s_rec;

static char slot_name(enum ftab_slot s)
{
	return s == FTAB_SLOT_B ? 'B' : 'A';
}

/* The partition of the image header running_imgs[HCPU] names, -1 for none */
static int running_part(const struct ftab *t)
{
	uint32_t hdr = t->running_imgs[FTAB_CORE_HCPU] - FTAB_NAND_BASE -
		       region_offset(REGION_FTAB) - offsetof(struct ftab, imgs);
	uint32_t part = hdr / sizeof(struct ftab_img) + 2;

	if (hdr % sizeof(struct ftab_img) != 0 || part >= FTAB_PARTS)
		return -1;
	return (int)part;
}

/* What the record has of JBM's slot s */
static const struct boot_slot *slot_rec(enum ftab_slot s)
{
	return &s_rec.slot[s == FTAB_SLOT_B ? BOOT_TARGET_JBM_B : BOOT_TARGET_JBM_A];
}

/* JBM's slot A recorded, held as the regions' changes are */
static int record(enum boot_rec_type type, const struct boot_rec_image *code)
{
	return record_append(type, BOOT_TARGET_JBM_A, code, NULL, BOOT_TARGET_NONE, NULL);
}

/*
 * The original slot this JBM runs from, by t, the table in effect: 0 with where it is, how long
 * JBM is and its CRC, or a negative errno; nothing is written
 */
static int find_me(const struct ftab *t, uint32_t *off, size_t *len, uint32_t *crc)
{
	const uint32_t to = region_offset(REGION_JBM_A);
	int part = running_part(t);

	if (part != FTAB_PART_CODE_A && part != FTAB_PART_CODE_B) {
		LOG_INF("the table runs no code slot");
		return -EINVAL;
	}
	*off = t->part[part].base - FTAB_NAND_BASE;
	*len = OWN_SIZE;
	LOG_DBG("JBM of %u bytes in partition %d at 0x%x", (unsigned int)*len, part,
		(unsigned int)*off);
	if (*len > t->part[part].size || *len > region_size(REGION_JBM_A)) {
		LOG_ERR("JBM of %u bytes does not fit", (unsigned int)*len);
		return -EFBIG;
	}
	if (*off != to && *off < to + region_size(REGION_JBM_A) && to < *off + *len) {
		LOG_ERR("the vendor's slot at 0x%x is over slot A", (unsigned int)*off);
		return -EINVAL;
	}
	if (!slots_holds_me(*off, *len, crc)) {
		LOG_INF("not the program of the vendor's slot, nothing written");
		return -EPERM;
	}
	return 0;
}

/*
 * The backup runs JBM's slot s: slot A recorded CONFIRMED if the takeover was cut before that, it
 * being the program running. True if it was
 */
static bool settle(enum ftab_slot s)
{
	const struct boot_slot *a = slot_rec(FTAB_SLOT_A);

	if (s != FTAB_SLOT_A || !a->image_ok || a->confirmed || a->abandoned ||
	    !slots_is_me(&s_rec, FTAB_SLOT_A))
		return false;
	if (record(BOOT_REC_CONFIRMED, NULL) != 0)
		LOG_ERR("slot A not confirmed in the boot record");
	return true;
}

/*
 * Steps 1 to 5 of takeover.h, t the table in effect, one of the original's. 0, or a negative errno,
 * nothing more written once one is found
 */
static int from_vendor(const struct ftab *t)
{
	const struct boot_slot *a = slot_rec(FTAB_SLOT_A);
	struct boot_rec_image code;
	const char *why;
	uint32_t off, crc;
	enum model m;
	size_t len;
	int rc;

	m = model_detect(&why);
	if (!model_installable(m) || m == MODEL_DEV || !ftab_main_known(&s_main)) {
		LOG_INF("not a watch it knows, the vendor's tables kept");
		return -ENODEV;
	}
	rc = find_me(t, &off, &len, &crc);
	if (rc != 0)
		return rc;
	code = (struct boot_rec_image){ .len = len, .crc = crc };
	/* Cut in step 5, slot A as step 4 left it: not written again, it may be all there is */
	if (a->abandoned || a->code.len != len || a->code.crc != crc ||
	    !slots_whole(&s_rec, FTAB_SLOT_A)) {
		LOG_INF("the vendor's slot at 0x%x runs, %u bytes of it for slot A at 0x%x",
			(unsigned int)off, (unsigned int)len,
			(unsigned int)region_offset(REGION_JBM_A));
		/* Before anything else changes: no way back to an original slot from here on */
		rc = record(BOOT_REC_PREPARED, NULL);
		if (rc == 0)
			rc = takeover_devinfo(JBM_VERSION_FULL);
		if (rc == 0 && off != region_offset(REGION_JBM_A))
			rc = slots_copy_a(off, len, crc);
		if (rc == 0)
			rc = record(BOOT_REC_IMAGE_OK, &code);
	}
	if (rc == 0)
		rc = slots_run(FTAB_SLOT_A);
	if (rc != 0)
		LOG_ERR("stopped (%d), the watch still starts JBM by the tables it has", rc);
	return rc;
}

/* JBM's slot to run: the newest that confirmed itself, A for none */
static enum ftab_slot best_slot(void)
{
	const struct boot_slot *a = slot_rec(FTAB_SLOT_A), *b = slot_rec(FTAB_SLOT_B);

	if (b->confirmed && !b->abandoned && (!a->confirmed || b->image_seq > a->image_seq))
		return FTAB_SLOT_B;
	return FTAB_SLOT_A;
}

/*
 * JBM's slot whose program this is, by the record, the backup not reading: *s, or false on a watch
 * JBM has not begun on, before slot A was recorded whole, or of a JBM of neither slot
 */
static bool by_record(enum ftab_slot *s)
{
	for (*s = FTAB_SLOT_A; *s <= FTAB_SLOT_B; (*s)++) {
		if (slots_is_me(&s_rec, *s))
			return true;
	}
	return false;
}

/*
 * The same in the old places (boot/layout.h), where JBM has the watch whatever the record says: by
 * this program's own bytes, the slot then recorded as it is, whole and up, for all that goes by the
 * record. False there for a JBM of neither slot, or a record that does not write
 */
static bool by_bytes(enum ftab_slot *s)
{
	struct boot_rec_image code = { .len = OWN_SIZE };
	enum boot_target t;
	int rc;

	if (!layout_is_old())
		return false;
	for (*s = FTAB_SLOT_A; *s <= FTAB_SLOT_B; (*s)++) {
		if (slots_holds_me(region_offset(slots_region(*s)), code.len, &code.crc))
			break;
	}
	if (*s > FTAB_SLOT_B)
		return false;
	LOG_WRN("the record has no JBM that is this one: slot %c's, by its bytes", slot_name(*s));
	t = *s == FTAB_SLOT_B ? BOOT_TARGET_JBM_B : BOOT_TARGET_JBM_A;
	rc = record_append(BOOT_REC_PREPARED, t, NULL, NULL, BOOT_TARGET_NONE, NULL);
	if (rc == 0)
		rc = record_append(BOOT_REC_IMAGE_OK, t, &code, NULL, BOOT_TARGET_NONE, NULL);
	if (rc == 0)
		rc = record_append(BOOT_REC_CONFIRMED, t, NULL, NULL, BOOT_TARGET_NONE, NULL);
	if (rc == 0)
		rc = boot_rec_scan(&s_rec);
	if (rc != 0)
		LOG_ERR("slot %c not recorded (%d)", slot_name(*s), rc);
	return rc == 0;
}

/*
 * Whether the backup, which JBM's slots run by once the watch is taken over, is to be written again
 * for all this table says: it does not read. In the old places also one that runs none of them, as
 * no other than JBM's was ever right there
 */
static bool backup_lost(void)
{
	return layout_is_old() ? !slots_taken_over(NULL) : !slots_backup_reads();
}

/*
 * The backup not reading, this program JBM's slot s's: by 0x0 slot A's, or that of the slot the
 * boot loader went to by the backup all the same: it does not look at the ECC, and a cut while the
 * state's page was written can leave the magic in it (ftab_read_effective()). Left so, it would not
 * be known which slot the watch runs, and the next update go over the very slot it boots. So the
 * backup is written again, or left. True when the menu is to open, the backup not set right.
 */
static bool by_main(enum ftab_slot s)
{
	enum ftab_slot to = best_slot();
	struct boot_state bs;
	int rc;

	if (boot_state_get(&bs) != 0)
		bs = (struct boot_state){ .trying = BOOT_TARGET_NONE };
	/*
	 * Counted as JBM's every start is (fallback.h): so many in a row that did not come up, the
	 * backup is left as it is
	 */
	if (bs.from0 > CONFIG_JBM_START_LIMIT) {
		LOG_INF("%u starts in a row, the backup left as it is", bs.from0);
		return true;
	}
	/* The other slot only as it was received: else this one, which runs */
	if (to != s && !slots_whole(&s_rec, to)) {
		LOG_ERR("slot %c does not read as received", slot_name(to));
		to = s;
	}
	LOG_WRN("the backup does not read, to run slot %c again", slot_name(to));
	rc = slots_run(to);
	if (rc != 0) {
		LOG_ERR("the backup not written (%d)", rc);
		return true;
	}
	if (to != s) {
		LOG_INF("restarting into slot %c", slot_name(to));
		power_restart();
	}
	return false;
}

bool takeover_done(void)
{
	return slots_taken_over(NULL);
}

/* Whether the record has anything of JBM's or JanusOS's: from the takeover's first write on */
static bool begun(const struct boot_rec_state *rec)
{
	for (int t = 0; t < BOOT_TARGET_COUNT; t++) {
		if (rec->slot[t].image_seq != 0)
			return true;
	}
	return false;
}

bool takeover_begun(void)
{
	/* Not on a stack: 11 KB, and the record */
	static struct ftab t;
	static struct boot_rec_state rec;
	enum ftab_copy which;
	enum ftab_slot s;

	if (layout_is_old() || ftab_read_effective(&t, &which) != 0 || ftab_running(&t, &s) == 0)
		return true;
	return which != FTAB_BACKUP && (boot_rec_scan(&rec) != 0 || begun(&rec));
}

/* For the boot record's raw scan */
static int read_record_raw(uint32_t off, void *buf, size_t len)
{
	return chip_read_at(region_record_offset() + off, buf, len);
}

/* What the flash says of a takeover: UNSURE where nothing that reads says it either way */
enum taken {
	TAKEN_NO,
	TAKEN_YES,
	TAKEN_UNSURE
};

/*
 * Whether JBM has begun to take the watch over, the tables and the record read from the chip.
 * *old_b is set on a watch that a JBM from before 0.0.1 left to run its slot B by the table at 0x0
 * too, which is TAKEN_NO: this JBM does not know that table (ftab_main_known()), though the backup
 * says who had the watch
 */
static enum taken taken_raw(bool *old_b)
{
	static struct boot_rec_state rec;
	enum ftab_slot s;
	bool main = chip_read_table(FTAB_MAIN, &s_main) == 0;

	*old_b = false;
	/* Where there is no flash device region_init() could not tell the places */
	if (layout_is_old() || (main && layout_table_old(FTAB_MAIN, &s_main)))
		return TAKEN_YES;
	if (chip_read_table(FTAB_BACKUP, &s_t) == 0) {
		bool old = layout_table_old(FTAB_BACKUP, &s_t);

		*old_b = main && old;
		return ftab_running(&s_t, &s) == 0 || (!main && old) ? TAKEN_YES : TAKEN_NO;
	}
	if (boot_rec_scan_raw(read_record_raw, &rec) != 0)
		return TAKEN_UNSURE;
	if (begun(&rec))
		return TAKEN_YES;
	return main ? TAKEN_NO : TAKEN_UNSURE;
}

bool takeover_begun_raw(void)
{
	bool old_b;

	return taken_raw(&old_b) != TAKEN_NO;
}

bool takeover_certain_raw(void)
{
	bool old_b;

	return taken_raw(&old_b) == TAKEN_YES || old_b;
}

bool takeover_foreign(void)
{
	if (!test_takeover_allowed())
		return false;
	return !layout_known() ||
	       (ftab_read(FTAB_MAIN, &s_main, NULL) == 0 && !ftab_main_known(&s_main));
}

bool takeover_boot(bool trial, bool *resume)
{
	const struct boot_slot *a = slot_rec(FTAB_SLOT_A);
	enum ftab_slot s;

	*resume = false;
	if (!test_takeover_allowed())
		return false;
	/* A new JBM on trial, from RAM: the tables are for JBM the watch boots */
	if (trial)
		return false;
	if (ftab_read(FTAB_MAIN, &s_main, NULL) != 0 || boot_rec_scan(&s_rec) != 0) {
		LOG_WRN("the table at 0x0 or the record does not read");
		return false;
	}
	if (!ftab_main_known(&s_main)) {
		LOG_INF("not a table at 0x0 it knows, nothing written");
		return false;
	}
	if (backup_lost() && (by_record(&s) || by_bytes(&s))) {
		if (by_main(s))
			return true;
		/* Slot A may have been recorded anew */
		if (boot_rec_scan(&s_rec) != 0)
			return false;
	}
	/* Taken over, with a takeover's last step or two left, or done with */
	if (slots_taken_over(&s)) {
		*resume = settle(s);
	} else {
		/* From the original slot: nothing written, unless an install's takeover was cut */
		*resume = a->image_seq != 0 && !a->confirmed;
	}
	/* The takeover of a watch in the old places is long over, whatever the record says */
	if (layout_is_old())
		*resume = false;
	if (*resume)
		LOG_INF("the takeover was cut, to finish");
	return false;
}

void takeover_mend(void)
{
	const struct boot_slot *a = slot_rec(FTAB_SLOT_A);
	struct boot_state bs;
	enum ftab_slot s;

	/* Not again and again, should it be what a start does not get past */
	if (!test_takeover_allowed() || !layout_known() ||
	    (boot_state_get(&bs) == 0 && bs.from0 > CONFIG_JBM_START_LIMIT) ||
	    boot_rec_scan(&s_rec) != 0 || !slots_taken_over(&s) || s != FTAB_SLOT_B)
		return;
	if (a->image_ok && a->confirmed && !a->abandoned)
		return;
	(void)slots_mend_a(&s_rec);
}

int takeover_run(void)
{
	enum ftab_slot s = FTAB_SLOT_A, own;
	bool plugged, backup;
	int pct, rc;

	if (!test_takeover_allowed() || takeover_done())
		return 0;
	if (ftab_read(FTAB_MAIN, &s_main, NULL) != 0 || boot_rec_scan(&s_rec) != 0) {
		LOG_WRN("the table at 0x0 or the record does not read");
		return -EIO;
	}
	/* On the charger only (power.h) */
	if (!power_ok(&pct, &plugged)) {
		LOG_WRN("battery %d%%, %s the charger: nothing written now", pct,
			plugged ? "on" : "off");
		return -EAGAIN;
	}
	backup = ftab_read(FTAB_BACKUP, &s_t, NULL) == 0;
	if (ftab_main_known(&s_main) && backup_lost() && (by_record(&own) || by_bytes(&own))) {
		/* Taken over, or cut in step 5, and left so at the start (by_main()) */
		s = own;
		LOG_INF("the backup does not read, to run slot %c", slot_name(s));
		rc = slots_run(s);
	} else if (layout_is_old()) {
		LOG_WRN("taken over already, and neither slot holds this JBM: nothing written");
		rc = -EPERM;
	} else {
		LOG_INF("taking the watch over");
		rc = from_vendor(backup ? &s_t : &s_main);
	}
	if (rc == 0)
		rc = boot_rec_scan(&s_rec);
	if (rc != 0)
		return rc;
	(void)settle(s);
	LOG_INF("done, the backup table runs slot %c", slot_name(s));
	return 0;
}
