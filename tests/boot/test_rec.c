// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot record, version 1 (boot/record.h), on the port's flash: records of each target
 * appended and read back; records of an image no longer there ignored; a page a power cut left
 * half written, one that does not read and one of a type to come; the record rolling over from
 * a full block to the other, and back, a power cut at each write of a roll over; erasing; and the
 * first record of all where another firmware has kept something. Each group goes on from the one
 * before.
 */
#include "harness.h"

#include "boot/record.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <string.h>

#define PART	   PARTITION_ID(boot_record_partition)
#define FLASH_NODE DT_GPARENT(DT_NODELABEL(boot_record_partition))
#define PAGE	   DT_PROP(FLASH_NODE, write_block_size)
#define BLOCK	   DT_PROP(FLASH_NODE, erase_block_size)
#define PAGES	   (BLOCK / PAGE)
#define BLOCKS	   2
/* The chip's first page of the record: the partitions map the chip as it is */
#define CHIP_PAGE (DT_REG_ADDR(DT_NODELABEL(boot_record_partition)) / PAGE)

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));
static const struct boot_rec_image code = { .len = 700000, .crc = 0x12345678 };
static const struct boot_rec_image sys = { .len = 11000000, .crc = 0x9abcdef0 };
static struct boot_rec_state s_st;
static uint8_t s_page[PAGE];

static int append(enum boot_rec_type type, enum boot_target t)
{
	return boot_rec_append(type, t, &code, &sys, BOOT_TARGET_NONE, "test 1", NULL);
}

static const struct boot_slot *scan_slot(enum boot_target t)
{
	CHECK_EQ(boot_rec_scan(&s_st), 0);
	return &s_st.slot[t];
}

/* A page of the record, at its offset, written as it is: for pages no call of ours writes */
static void put_page(uint32_t off)
{
	const struct flash_area *fa;

	CHECK_EQ(flash_area_open(PART, &fa), 0);
	CHECK_EQ(flash_area_write(fa, off, s_page, PAGE), 0);
	flash_area_close(fa);
}

/* The block's first erased page, -1 if none; one that does not read is not erased */
static int first_erased(int block)
{
	const struct flash_area *fa;
	int found = -1;

	CHECK_EQ(flash_area_open(PART, &fa), 0);
	for (int i = 0; i < PAGES && found < 0; i++) {
		bool erased = true;
		int rc = flash_area_read(fa, block * BLOCK + i * PAGE, s_page, 64);

		if (rc == -EFAULT)
			continue;
		CHECK_EQ(rc, 0);
		for (int k = 0; k < 64; k++)
			erased &= s_page[k] == 0xff;
		if (erased)
			found = i;
	}
	flash_area_close(fa);
	return found;
}

/*
 * The blocks with what the watch's own firmware kept in them, and nothing of ours: all of it, or
 * with the first one's erase cut short at any page, those before it erased and the others not.
 * That is an empty record, and the first one goes in.
 */
static void other_data(void)
{
	const struct flash_area *fa;
	int cuts = 0;

	CHECK_EQ(flash_area_open(PART, &fa), 0);
	for (int cut = 0; cut <= PAGES; cut += cut == 0 || cut >= PAGES - 1 ? 1 : 21) {
		CHECK_EQ(boot_rec_erase(), 0);
		memset(s_page, 0x5a, sizeof(s_page));
		for (int i = cut; i < BLOCKS * PAGES; i++)
			CHECK_EQ(flash_area_write(fa, i * PAGE, s_page, PAGE), 0);
		CHECK_EQ(boot_rec_scan(&s_st), 0);
		CHECK_EQ(s_st.seq, 0);
		CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_JBM_A), 0);
		CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JBM_A), 0);
		CHECK_EQ(scan_slot(BOOT_TARGET_JBM_A)->image_ok, true);
		CHECK_EQ(s_st.seq, 3);
		CHECK_EQ(first_erased(0), 3);
		cuts++;
	}
	flash_area_close(fa);
	printf("  gone in after %d such blocks\n", cuts);
}

static void empty(void)
{
	CHECK_EQ(boot_rec_erase(), 0);
	CHECK_EQ(boot_rec_scan(&s_st), 0);
	CHECK_EQ(s_st.seq, 0);
	CHECK_EQ(s_st.records, 0);
	CHECK_EQ(s_st.user_ready, false);
	for (int t = 0; t < BOOT_TARGET_COUNT; t++) {
		CHECK_EQ(s_st.slot[t].image_seq, 0);
		CHECK_EQ(s_st.slot[t].image_ok, false);
		CHECK_EQ(s_st.slot[t].sys_target, BOOT_TARGET_NONE);
	}
	/* Nothing to confirm nor give up yet; no target, or USER_READY with one, is no record */
	CHECK_EQ(append(BOOT_REC_CONFIRMED, BOOT_TARGET_JANUS_A), -ENOENT);
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_B), -ENOENT);
	CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_NONE), -EINVAL);
	CHECK_EQ(append(BOOT_REC_USER_READY, BOOT_TARGET_JANUS_A), -EINVAL);
	CHECK_EQ(append(9, BOOT_TARGET_JANUS_A), -EINVAL);
	CHECK_EQ(first_erased(0), 0);
}

static void records(void)
{
	const struct boot_slot *s;
	uint32_t seq;

	CHECK_EQ(boot_rec_append(BOOT_REC_PREPARED, BOOT_TARGET_JANUS_A, NULL, NULL, 0, NULL, &seq),
		 0);
	/* The first record of all is the first block's BLOCK */
	CHECK_EQ(seq, 2);
	s = scan_slot(BOOT_TARGET_JANUS_A);
	CHECK_EQ(s->image_seq, 2);
	CHECK_EQ(s->image_ok, false);
	CHECK_EQ(boot_rec_append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_A, &code, &sys,
				 BOOT_TARGET_JANUS_A, "JanusOS 0.1", NULL),
		 0);
	s = scan_slot(BOOT_TARGET_JANUS_A);
	CHECK_EQ(s->image_ok, true);
	CHECK_EQ(s->confirmed, false);
	CHECK_EQ(s->code.len, code.len);
	CHECK_EQ(s->code.crc, code.crc);
	CHECK_EQ(s->sys.len, sys.len);
	CHECK_EQ(s->sys.crc, sys.crc);
	CHECK_EQ(s->sys_target, BOOT_TARGET_JANUS_A);
	CHECK_EQ(strcmp(s->version, "JanusOS 0.1"), 0);
	CHECK_EQ(append(BOOT_REC_CONFIRMED, BOOT_TARGET_JANUS_A), 0);
	CHECK_EQ(boot_rec_append(BOOT_REC_USER_READY, BOOT_TARGET_NONE, NULL, NULL, 0, NULL, NULL),
		 0);
	/* A version longer than the record keeps, its end cut off: a variant not clean */
	CHECK_EQ(boot_rec_append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_A, &code, &sys,
				 BOOT_TARGET_JANUS_A, "JanusOS 0.0.1-1a2b3c4-dirty+trace", NULL),
		 0);
	s = scan_slot(BOOT_TARGET_JANUS_A);
	CHECK_EQ(strcmp(s->version, "JanusOS 0.0.1-1a2b3c4-dirty+tra"), 0);
	CHECK_EQ(s->code.crc, code.crc);
	/* B and JBM's two, on their own */
	CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_JANUS_B), 0);
	CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_JBM_B), 0);
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JBM_B), 0);
	CHECK_EQ(boot_rec_scan(&s_st), 0);
	CHECK_EQ(s_st.seq, 9);
	CHECK_EQ(s_st.records, 9);
	CHECK_EQ(s_st.user_ready, true);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_A].confirmed, true);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_B].image_seq, 7);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_B].image_ok, false);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JBM_A].image_seq, 0);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JBM_B].image_ok, true);
	CHECK_EQ(first_erased(0), 9);
}

/*
 * A new image into a target: what was said of the one before no longer holds, and records of
 * the old image, written after, are not taken for the new one's
 */
static void new_image(void)
{
	const struct boot_slot *s;
	int at;

	CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_JANUS_A), 0);
	s = scan_slot(BOOT_TARGET_JANUS_A);
	CHECK_EQ(s->image_seq, 10);
	CHECK_EQ(s->image_ok || s->confirmed || s->abandoned, false);
	CHECK_EQ(s->sys_target, BOOT_TARGET_NONE);
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_A), 0);
	CHECK_EQ(append(BOOT_REC_ABANDONED, BOOT_TARGET_JANUS_A), 0);
	s = scan_slot(BOOT_TARGET_JANUS_A);
	CHECK_EQ(s->abandoned, true);
	CHECK_EQ(s->confirmed, false);
	/* JanusOS formatted /user once: it stays so */
	CHECK_EQ(s_st.user_ready, true);

	/*
	 * A record of the image before, written after the new one's PREPARED, as one left over
	 * from a run of the old image: not the new image's. Written here directly, as
	 * boot_rec_append() only writes records of a target's latest image.
	 */
	CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_JANUS_A), 0);
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_A), 0);
	/* Where it goes, found first: first_erased() reads into s_page */
	at = first_erased(0);
	memset(s_page, 0xff, sizeof(s_page));
	memset(s_page, 0, BOOT_REC_SIZE);
	sys_put_le32(BOOT_REC_MAGIC, &s_page[0]);
	sys_put_le16(1, &s_page[4]);
	sys_put_le16(BOOT_REC_ABANDONED, &s_page[6]);
	sys_put_le32(s_st.seq + 3, &s_page[8]);
	s_page[12] = BOOT_TARGET_JANUS_A;
	/* image_seq: the image before, 10 */
	sys_put_le32(10, &s_page[16]);
	s_page[36] = BOOT_TARGET_NONE;
	sys_put_le32(crc32_ieee(s_page, 72), &s_page[72]);
	put_page(at * PAGE);
	s = scan_slot(BOOT_TARGET_JANUS_A);
	CHECK_EQ(s->image_seq, 13);
	CHECK_EQ(s->image_ok, true);
	CHECK_EQ(s->abandoned, false);
}

/*
 * A page a power cut left half written: the record's head there, the CRC not; one the ECC
 * cannot read; one of a type a later version writes, whole. Each is used and skipped, the next
 * record going after them.
 */
static void odd_pages(void)
{
	uint32_t at = first_erased(0);
	uint32_t seq;

	CHECK_EQ(boot_rec_scan(&s_st), 0);
	seq = s_st.seq;
	/* Cut short: "JBR1", version 1, CONFIRMED of JanusOS B, the seq; nothing past it */
	memset(s_page, 0xff, sizeof(s_page));
	sys_put_le32(BOOT_REC_MAGIC, &s_page[0]);
	sys_put_le16(1, &s_page[4]);
	sys_put_le16(BOOT_REC_CONFIRMED, &s_page[6]);
	sys_put_le32(seq + 1, &s_page[8]);
	put_page(at * PAGE);
	/* A type to come, 40, of JanusOS B: whole, and checking */
	memset(s_page, 0xff, sizeof(s_page));
	memset(s_page, 0, BOOT_REC_SIZE);
	sys_put_le32(BOOT_REC_MAGIC, &s_page[0]);
	sys_put_le16(2, &s_page[4]);
	sys_put_le16(40, &s_page[6]);
	sys_put_le32(seq + 2, &s_page[8]);
	s_page[12] = BOOT_TARGET_JANUS_B;
	sys_put_le32(crc32_ieee(s_page, 72), &s_page[72]);
	put_page((at + 1) * PAGE);
	/* Unreadable: a record written whole, then too many bits of it lost */
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_B), 0);
	CHECK_EQ(sim_nand_flip(s_nand, (CHIP_PAGE + at + 2) / PAGES, (CHIP_PAGE + at + 2) % PAGES,
			       0, 20),
		 0);

	CHECK_EQ(boot_rec_scan(&s_st), 0);
	CHECK_EQ(s_st.unknown, 1);
	CHECK_EQ(s_st.seq, seq + 2);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_B].confirmed, false);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_B].image_ok, false);
	CHECK_EQ(first_erased(0), (int)at + 3);
	/* Written again, after them */
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JANUS_B), 0);
	CHECK_EQ(scan_slot(BOOT_TARGET_JANUS_B)->image_ok, true);
	CHECK_EQ(first_erased(0), (int)at + 4);
}

/* What the record says now, for comparing it after a roll over */
static void same_state(const struct boot_rec_state *a, const struct boot_rec_state *b)
{
	CHECK_EQ(a->user_ready, b->user_ready);
	CHECK_EQ(a->unknown, b->unknown);
	for (int t = 0; t < BOOT_TARGET_COUNT; t++) {
		const struct boot_slot *x = &a->slot[t], *y = &b->slot[t];

		CHECK_EQ(x->image_seq, y->image_seq);
		CHECK_EQ(x->image_ok, y->image_ok);
		CHECK_EQ(x->confirmed, y->confirmed);
		CHECK_EQ(x->abandoned, y->abandoned);
		CHECK_EQ(x->code.len, y->code.len);
		CHECK_EQ(x->code.crc, y->code.crc);
		CHECK_EQ(x->sys.len, y->sys.len);
		CHECK_EQ(x->sys.crc, y->sys.crc);
		CHECK_EQ(x->sys_target, y->sys_target);
		CHECK_EQ(strcmp(x->version, y->version), 0);
	}
}

/*
 * The first block full: the next record rolls over into the second, erased first, what the
 * record says copied into it, the record of a type to come among it; the first stays as it was.
 * Then the second full: back into the first, erased.
 */
static void roll_over(void)
{
	static struct boot_rec_state before;

	while (first_erased(0) >= 0)
		CHECK_EQ(append(BOOT_REC_CONFIRMED, BOOT_TARGET_JBM_B), 0);
	CHECK_EQ(boot_rec_scan(&before), 0);
	CHECK_EQ(append(BOOT_REC_CONFIRMED, BOOT_TARGET_JBM_B), 0);
	CHECK_EQ(boot_rec_scan(&s_st), 0);
	same_state(&before, &s_st);
	CHECK_EQ(s_st.unknown, 1);
	/* A, B and JBM's B, their records; USER_READY; the one to come; BLOCK; the new */
	CHECK_EQ(first_erased(1), 2 + 2 + 3 + 1 + 1 + 1 + 1);
	CHECK_EQ(first_erased(0), -1);

	while (first_erased(1) >= 0)
		CHECK_EQ(append(BOOT_REC_PREPARED, BOOT_TARGET_JBM_A), 0);
	CHECK_EQ(append(BOOT_REC_IMAGE_OK, BOOT_TARGET_JBM_A), 0);
	CHECK_EQ(boot_rec_scan(&s_st), 0);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JBM_A].image_ok, true);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_A].image_seq, 13);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_A].image_ok, true);
	CHECK_EQ(s_st.slot[BOOT_TARGET_JANUS_B].image_ok, true);
	CHECK_EQ(s_st.user_ready, true);
	CHECK_EQ(s_st.unknown, 1);
	/* Back in the first block, its records of before gone */
	CHECK_EQ(first_erased(0), 2 + 2 + 1 + 3 + 1 + 1 + 1 + 1);
}

/*
 * A power cut at each write of a roll over, played back: the roll over done whole, then its
 * new block put back as a cut would have left it: as it was before, its erase cut short; or
 * erased and its first k pages written, the last of them half (unreadable). The record reads as
 * it did before, and the record that was to be written goes in at the next try.
 */
static void cut_roll_over(void)
{
	static struct boot_rec_state before;
	static uint8_t pages[PAGES][PAGE], old[PAGES][PAGE];
	const struct flash_area *fa;
	int used;

	while (first_erased(0) >= 0)
		CHECK_EQ(append(BOOT_REC_CONFIRMED, BOOT_TARGET_JANUS_B), 0);
	CHECK_EQ(boot_rec_scan(&before), 0);
	CHECK_EQ(flash_area_open(PART, &fa), 0);
	/* The second block's records of before, from the last roll over */
	for (int i = 0; i < PAGES; i++)
		CHECK_EQ(flash_area_read(fa, BLOCK + i * PAGE, old[i], PAGE), 0);
	CHECK_EQ(old[0][0] != 0xff, true);
	CHECK_EQ(append(BOOT_REC_ABANDONED, BOOT_TARGET_JBM_A), 0);
	used = first_erased(1);
	for (int i = 0; i < used; i++)
		CHECK_EQ(flash_area_read(fa, BLOCK + i * PAGE, pages[i], PAGE), 0);

	/* The erase cut short: the block as it was */
	CHECK_EQ(flash_area_erase(fa, BLOCK, BLOCK), 0);
	for (int i = 0; i < PAGES; i++) {
		if (old[i][0] != 0xff)
			CHECK_EQ(flash_area_write(fa, BLOCK + i * PAGE, old[i], PAGE), 0);
	}
	CHECK_EQ(boot_rec_scan(&s_st), 0);
	same_state(&before, &s_st);
	CHECK_EQ(append(BOOT_REC_ABANDONED, BOOT_TARGET_JBM_A), 0);
	CHECK_EQ(scan_slot(BOOT_TARGET_JBM_A)->abandoned, true);
	/* k pages of the roll over in, the k-th cut half way; the new record never */
	for (int k = 0; k < used; k++) {
		for (int half = 0; half <= (k > 0); half++) {
			CHECK_EQ(flash_area_erase(fa, BLOCK, BLOCK), 0);
			for (int i = 0; i < k; i++)
				CHECK_EQ(flash_area_write(fa, BLOCK + i * PAGE, pages[i], PAGE), 0);
			if (half)
				CHECK_EQ(sim_nand_flip(s_nand, (CHIP_PAGE + PAGES + k - 1) / PAGES,
						       (CHIP_PAGE + PAGES + k - 1) % PAGES, 0, 20),
					 0);
			CHECK_EQ(boot_rec_scan(&s_st), 0);
			same_state(&before, &s_st);
			CHECK_EQ(append(BOOT_REC_ABANDONED, BOOT_TARGET_JBM_A), 0);
			CHECK_EQ(scan_slot(BOOT_TARGET_JBM_A)->abandoned, true);
		}
	}
	flash_area_close(fa);
	printf("  cut after each of %d pages\n", used);
}

void test_rec(void)
{
	run("record: what another firmware left", other_data);
	run("record: empty", empty);
	run("record: records", records);
	run("record: a new image", new_image);
	run("record: odd pages", odd_pages);
	run("record: roll over", roll_over);
	run("record: power cut in a roll over", cut_roll_over);
	run("record: erased", empty);
}
