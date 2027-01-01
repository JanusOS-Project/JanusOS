// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The way back at its earliest, see start_internal.h: in PRE_KERNEL_1, before the clocks, the
 * regulators, the flash's drivers and the bad-block manager, any of which may hang, the NAND read
 * raw (jbm/guard/early.h) and, by the guard only, written so. Every check is made on what is read
 * before anything is written:
 *
 *   1. the boot record read, and both tables, the one at 0x0, which says the same for good, and the
 *      backup with its state. A backup that runs one of JBM's slots is a watch taken over. One of
 *      the original's has to agree with 0x0 on where the code slots are. One that does not read, as
 *      a cut in step 3 leaves it, or that the boot loader goes by all the same, as it does not look
 *      at the ECC, says nothing: the record tells the two apart, and the slot running is told by
 *      this program's own bytes (own.h). A watch whose slots are in the old places, by 0x0
 *      (boot/layout.h), is taken over whatever the two say, a backup that runs none of JBM's slots
 *      there being as one that does not read. With nothing in the record, what does not read may
 *      be no backup at all, but something else the vendor keeps in its block: it has to be what a
 *      cut can leave of a table (check_torn())
 *   2. not taken over, the table in effect running the original slot JBM came into: the record has
 *      nothing begun, as from the takeover's first write on either original slot may be written
 *      over; the other original slot holds a program, as the menu's restore checks it (restore.h),
 *      and not this one. Without the backup, JBM's bytes have to be in one of the two slots and not
 *      in the other. No record says how long this JBM is in an original slot, nor of what CRC: it
 *      is as long as it was linked, and the CRC is the slot's, so that a wrong answer finds it in
 *      no slot or in both, and is a refusal
 *      taken over, running one of JBM's slots: the other JBM slot holds the JBM the boot
 *      record has in it, whole, of another version than this one
 *   3. the backup table written to run that slot, by the guard (jbm/guard/early.h), the one
 *      write: its block erased, the table and its state last written, and all read back. A cut in
 *      it leaves the table at 0x0, which runs JBM's slot A, or the original one it still is
 *
 * then the count cleared and the watch restarted. A check that fails writes nothing, and the
 * start goes on as ever: why, for the caller to say once it can, as nothing logged here is seen.
 * On a flash that is only read, nothing else of JBM writes it, and with a backup table that does
 * not read or agree nothing else can tell the slot: the restore that the user confirms is this
 * too, asked for by the count (jbm/session/restore_thread.c). The menu then says why it was not
 * done, a few words of 48 bytes at most.
 * Whether the other JBM was ever confirmed is not known this early: a record that does not read is
 * no record, and its length and CRC only count where they read. Slot A is not made whole here
 * either (slots.h), only not gone to where it is not.
 */
#include "start_internal.h"

#include "boot/boot.h"
#include "boot/ftab.h"
#include "boot/layout.h"
#include "boot/record.h"
#include "boot/state.h"
#include "boot/version.h"
#include "jbm/guard/early.h"
#include "jbm/guard/own.h"
#include "jbm_version.h"

#include <zephyr/devicetree.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stddef.h>
#include <string.h>

#define MAIN_OFF   DT_REG_ADDR(DT_NODELABEL(ftab_partition))
#define BACKUP_OFF DT_REG_ADDR(DT_NODELABEL(ftab_backup_partition))
#define RECORD_OFF DT_REG_ADDR(DT_NODELABEL(boot_record_partition))
/* The largest page the early operations drive */
#define PAGE_MAX 4096u

/* Else the JBM after this one could not tell it from itself, and would not come back to it */
BUILD_ASSERT(sizeof(JBM_VERSION_FULL) - 1 <= BOOT_VERSION_LEN, "JBM's version is too long");

/* The table read and to write, 11 KB; the boot record's slots; two pages; the chip */
static struct ftab s_t;
static struct boot_rec_state s_rec;
static uint8_t s_page[PAGE_MAX], s_back[PAGE_MAX];
static struct nand_early_geometry s_g;

static uint32_t page_size(void)
{
	return s_g.page_size;
}

/* For the boot record's raw scan */
static int record_read(uint32_t off, void *buf, size_t len)
{
	return early_read(RECORD_OFF + off, buf, len);
}

/*
 * The table at 0x0 into s_t, the slots' places by it. 0, or why not in *why: without it nothing is
 * gone back to, whatever the backup says of the places
 */
static int read_main(const char **why)
{
	int rc = early_read(MAIN_OFF, &s_t, sizeof(s_t));

	if (rc == 0 && s_t.magic == FTAB_MAGIC) {
		layout_choose(FTAB_MAIN, &s_t);
		return 0;
	}
	*why = "the table at 0x0 does not read";
	return rc != 0 ? rc : -EBADMSG;
}

/* Whether the boot record has anything begun: from the takeover's first write on */
static bool begun(void)
{
	for (int t = 0; t < BOOT_TARGET_COUNT; t++) {
		if (s_rec.slot[t].image_seq != 0)
			return true;
	}
	return false;
}

/*
 * Whether a table in the backup's block may have byte at at, s_t being the table at 0x0: it is a
 * copy of that one but for what an update of the watch's own firmware may change, the code slots'
 * image headers and the slot that runs. That update writes whole pages out of a buffer it does not
 * clear, so that anything may follow the table's end on its last page
 */
static bool table_has(size_t at, uint8_t byte)
{
	const size_t imgs = offsetof(struct ftab, imgs);
	size_t part;

	if (at >= offsetof(struct ftab, running_imgs))
		return at < FTAB_INFO_OFFSET;
	part = at < imgs ? 0 : 2 + (at - imgs) / sizeof(struct ftab_img);
	return part == FTAB_PART_CODE_A || part == FTAB_PART_CODE_B ||
	       ((const uint8_t *)&s_t)[at] == byte;
}

/*
 * Whether the backup's block, which has no whole table, has one that was cut or has gone bad, and
 * not something else of the vendor's, which the way back would destroy; s_t is the table at 0x0.
 * Whoever writes the table erases the block, then writes the table's pages and the state's, in
 * whatever order, and no others. So each page of the block does not read, or has nothing but what
 * the table has there, the state's its magic first, the rest erased. With first the first page is
 * known to be the table's, and its others are not looked at. 0, or why not
 */
static int check_torn(bool first, const char **why)
{
	const uint32_t magic = FTAB_MAGIC, end = s_g.pages_per_block * page_size();

	for (uint32_t off = first ? FTAB_INFO_OFFSET : 0; off < end; off += page_size()) {
		int rc = early_read(BACKUP_OFF + off, s_page, page_size());

		if (rc == -EBADMSG)
			continue;
		if (rc != 0) {
			*why = "the backup table's block does not read";
			return rc;
		}
		if (off == FTAB_INFO_OFFSET && memcmp(s_page, &magic, sizeof(magic)) == 0)
			continue;
		for (size_t i = 0; i < page_size(); i++) {
			if (s_page[i] != 0xff && !table_has(off + i, s_page[i])) {
				*why = "the backup table's block holds something else";
				return -EEXIST;
			}
		}
	}
	return 0;
}

/*
 * The table the boot loader goes by, into s_t: the backup, with its state; where it does not read,
 * the one at 0x0, and *torn. An original one's code slots are compared with 0x0's, of a backup that
 * does not read too if as much of it does, on a watch JBM has begun nothing on. There what does not
 * read has to have been a table, too (check_torn()). In the old places a backup that runs none of
 * JBM's slots is as one torn. 0, or why not in *why
 */
static int read_tables(bool *torn, const char **why)
{
	const size_t slots = offsetof(struct ftab, part) + sizeof(s_t.part);
	struct ftab_part a, b;
	enum ftab_slot jbm;
	uint32_t info[2];
	bool first;
	int rc;

	rc = read_main(why);
	if (rc != 0)
		return rc;
	a = s_t.part[FTAB_PART_CODE_A];
	b = s_t.part[FTAB_PART_CODE_B];
	rc = early_read(BACKUP_OFF, &s_t, sizeof(s_t));
	if (rc == 0)
		rc = early_read(BACKUP_OFF + FTAB_INFO_OFFSET, info, sizeof(info));
	*torn = rc != 0 || s_t.magic != FTAB_MAGIC || info[0] != FTAB_MAGIC ||
		((info[1] & 0xff) != 1 && (info[1] & 0xff) != 2);
	/* JBM's own; and one that does not read, where the record tells */
	if (!*torn && ftab_running(&s_t, &jbm) == 0)
		return 0;
	if (layout_is_old())
		*torn = true;
	if (*torn && (layout_is_old() || begun()))
		return read_main(why);
	first = !*torn || (early_read(BACKUP_OFF, &s_t, slots) == 0 && s_t.magic == FTAB_MAGIC);
	if (first && (memcmp(&a, &s_t.part[FTAB_PART_CODE_A], sizeof(a)) != 0 ||
		      memcmp(&b, &s_t.part[FTAB_PART_CODE_B], sizeof(b)) != 0)) {
		*why = "the two tables do not agree";
		return -EINVAL;
	}
	if (!*torn)
		return 0;
	rc = read_main(why);
	return rc != 0 ? rc : check_torn(first, why);
}

/* Where a partition of the table is in the flash, or UINT32_MAX for past the chip */
static uint32_t flash_off(const struct ftab_part *p)
{
	uint64_t chip = (uint64_t)s_g.blocks * s_g.pages_per_block * page_size();

	if (p->base < FTAB_NAND_BASE || p->base - FTAB_NAND_BASE + (uint64_t)p->size > chip)
		return UINT32_MAX;
	return p->base - FTAB_NAND_BASE;
}

/*
 * Not taken over, the table running the original slot from, JBM's: the other, to, as the menu's
 * restore checks it, but for what JBM has written there, which it cannot have before it takes
 * the watch over. 0, or why not
 */
static int check_original(int from, int to, const char **why)
{
	const struct ftab_part *x = &s_t.part[from], *y = &s_t.part[to];
	uint32_t xo = flash_off(x), yo = flash_off(y), vec[2];
	int rc;

	if (xo == UINT32_MAX || yo == UINT32_MAX || (yo < xo + x->size && xo < yo + y->size)) {
		*why = "the vendor's other slot is not in the flash";
		return -EINVAL;
	}
	if (!ftab_image_plain(&s_t.imgs[to - 2], y)) {
		*why = "the vendor's other slot has no image it can run";
		return -EINVAL;
	}
	rc = early_read(yo, s_back, page_size());
	if (rc != 0) {
		*why = "the vendor's other slot does not read";
		return rc;
	}
	memcpy(vec, s_back, sizeof(vec));
	if (!ftab_image_vectors(&s_t.imgs[to - 2], vec)) {
		*why = "the vendor's other slot does not hold a program";
		return -EINVAL;
	}
	rc = early_read(xo, s_page, page_size());
	if (rc != 0) {
		*why = "JBM's slot does not read";
		return rc;
	}
	if (memcmp(s_page, s_back, page_size()) == 0) {
		*why = "the vendor's other slot holds JBM too";
		return -EINVAL;
	}
	return 0;
}

/* Whether this program is what part of s_t holds, by as many of its bytes as it is long itself */
static bool own_in(int part)
{
	const struct ftab_part *p = &s_t.part[part];
	const size_t len = own_size();
	uint32_t off = flash_off(p), crc = 0;

	if (off == UINT32_MAX || len > p->size)
		return false;
	for (size_t at = 0; at < len; at += page_size()) {
		size_t n = MIN(page_size(), len - at);

		if (early_read(off + at, s_back, n) != 0)
			return false;
		crc = crc32_ieee_update(crc, s_back, n);
	}
	return own_is_at(off, len, crc);
}

/* The original slot the table in effect runs: JBM's, not yet taken over. 0, or why not in *why */
static int running_original(int *part, const char **why)
{
	const uint32_t running = s_t.running_imgs[FTAB_CORE_HCPU];

	if (running == ftab_img_addr(FTAB_PART_CODE_A)) {
		*part = FTAB_PART_CODE_A;
	} else if (running == ftab_img_addr(FTAB_PART_CODE_B)) {
		*part = FTAB_PART_CODE_B;
	} else {
		*why = "the table runs no code slot";
		return -EINVAL;
	}
	return 0;
}

/*
 * The same with a torn backup, which the boot loader may have gone by or not: the one of the two
 * that holds this program. 0, or why not
 */
static int own_original(int *part, const char **why)
{
	bool a, b;

	a = own_in(FTAB_PART_CODE_A);
	b = own_in(FTAB_PART_CODE_B);
	if (a == b) {
		*why = "JBM does not know which vendor slot it is in";
		return -ENOENT;
	}
	*part = a ? FTAB_PART_CODE_A : FTAB_PART_CODE_B;
	return 0;
}

static int slot_part(enum ftab_slot slot)
{
	return slot == FTAB_SLOT_A ? FTAB_PART_CODE_A : FTAB_PART_CODE_B;
}

/* What the boot record has of JBM's slot */
static const struct boot_slot *slot_rec(enum ftab_slot slot)
{
	return &s_rec.slot[slot == FTAB_SLOT_A ? BOOT_TARGET_JBM_A : BOOT_TARGET_JBM_B];
}

/* Whether the record has a JBM whole in a slot: taken over, or cut as the backup was written */
static bool jbm_begun(void)
{
	return slot_rec(FTAB_SLOT_A)->image_ok || slot_rec(FTAB_SLOT_B)->image_ok;
}

/* JBM's slot this program is the one of, as the boot record has it. 0, or why not */
static int own_slot(enum ftab_slot *slot, const char **why)
{
	for (enum ftab_slot i = FTAB_SLOT_A; i <= FTAB_SLOT_B; i++) {
		const struct boot_slot *s = slot_rec(i);

		if (s->image_ok && s->code.len != 0 &&
		    own_is_at(flash_off(&s_t.part[slot_part(i)]), s->code.len, s->code.crc)) {
			*slot = i;
			return 0;
		}
	}
	*why = "the backup table does not read, and neither JBM slot holds this JBM";
	return -ENOENT;
}

/*
 * Taken over, the watch running JBM's other slot: to, as the boot record has it: received whole
 * and not given up, as long as the record says and of its CRC, a JBM linked to run where JBMs
 * run, and of another version than this one. Slot A with an update into it cut is none. 0, or why
 * not
 */
static int check_jbm(enum ftab_slot to, const char **why)
{
	static struct boot_version_scan ver;
	const int part = slot_part(to);
	const struct boot_slot *s = slot_rec(to);
	uint32_t off = flash_off(&s_t.part[part]), crc = 0;
	int rc;

	if (!s->image_ok || s->abandoned || s->code.len == 0 || off == UINT32_MAX ||
	    s->code.len > s_t.part[part].size) {
		*why = "the other JBM slot holds no JBM the record has";
		return -ENOENT;
	}
	boot_version_start(&ver, "Janus Boot Manager");
	for (uint32_t at = 0; at < s->code.len; at += page_size()) {
		size_t n = MIN(page_size(), s->code.len - at);

		rc = early_read(off + at, s_page, n);
		if (rc != 0) {
			*why = "the other JBM slot does not read";
			return rc;
		}
		if (at == 0 && boot_image_check(s_page, s->code.len, true) != 0) {
			*why = "the other JBM slot is not a JBM";
			return -ENOEXEC;
		}
		crc = crc32_ieee_update(crc, s_page, n);
		boot_version_feed(&ver, s_page, n);
	}
	if (crc != s->code.crc) {
		*why = "the other JBM slot is not what the record has";
		return -EBADMSG;
	}
	if (boot_version(&ver) == NULL ||
	    strcmp(boot_version(&ver), "Janus Boot Manager " JBM_VERSION_FULL) == 0) {
		*why = "the other JBM slot is this JBM's version, or none";
		return -EEXIST;
	}
	return 0;
}

/* The table s_t to run slot, as the restart is to start it: written, or why not */
static int run_slot(enum ftab_slot slot, const char **why)
{
	bool left;
	int rc;

	ftab_set_running(&s_t, slot);
	rc = early_backup_write(&s_t, slot, &left);
	/* Nothing logs yet: why is said once the logger is up, and in the menu */
	if (rc != 0)
		*why = left ? "the backup table did not write, nor erase again" :
			      "the backup table did not write";
	return rc;
}

/*
 * Taken over, s_t running JBM's slot jbm: the other JBM written to run, if there is one to; torn,
 * the slot running is told by the program, and JBM's slots go into s_t, 0x0's table. 0, or why not
 */
static int to_other_jbm(enum ftab_slot jbm, bool torn, const char **why)
{
	enum ftab_slot to;
	int rc;

	if (torn) {
		ftab_put_slots(&s_t);
		rc = own_slot(&jbm, why);
		if (rc != 0)
			return rc;
	}
	to = jbm == FTAB_SLOT_A ? FTAB_SLOT_B : FTAB_SLOT_A;
	/* The whole slot, as every table of JBM's has it (slots.h) */
	ftab_set_image(&s_t, to, s_t.part[slot_part(to)].size);
	rc = check_jbm(to, why);
	return rc != 0 ? rc : run_slot(to, why);
}

/* Not taken over: the original slot JBM is not in written to run. 0, or why not */
static int to_original(bool torn, const char **why)
{
	int rc, from, to;

	if (begun()) {
		*why = "JBM has begun to take the watch over";
		return -EINVAL;
	}
	rc = torn ? own_original(&from, why) : running_original(&from, why);
	if (rc != 0)
		return rc;
	to = from == FTAB_PART_CODE_A ? FTAB_PART_CODE_B : FTAB_PART_CODE_A;
	rc = check_original(from, to, why);
	if (rc != 0)
		return rc;
	/* Whatever found from: never back to this program itself */
	if (own_in(to)) {
		*why = "the vendor's other slot is the one JBM is in";
		return -EINVAL;
	}
	return run_slot(to == FTAB_PART_CODE_A ? FTAB_SLOT_A : FTAB_SLOT_B, why);
}

int early_back(const char **why)
{
	enum ftab_slot jbm = FTAB_SLOT_A;
	bool torn;
	int rc;

	rc = early_start(&s_g);
	if (rc != 0) {
		*why = "its flash is a chip JBM cannot write";
		return rc;
	}
	rc = boot_rec_scan_raw(record_read, &s_rec);
	if (rc != 0) {
		*why = "the boot record does not read";
		return rc;
	}
	rc = read_tables(&torn, why);
	if (rc == 0)
		rc = (torn ? layout_is_old() || jbm_begun() : ftab_running(&s_t, &jbm) == 0) ?
			     to_other_jbm(jbm, torn, why) :
			     to_original(torn, why);
	if (rc != 0)
		return rc;
	/* Counted again from nothing, whatever comes of it, and JBM does not stay any more */
	(void)boot_state_clear_from0(false);
	sys_reboot(SYS_REBOOT_COLD);
}
