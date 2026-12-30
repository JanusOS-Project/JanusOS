// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The fake NAND test: the simulator's fake NAND (janus,sim-nand) keeps NAND's rules, a page
 * written once between two erases of its block, spare bytes, blocks marked bad; and breaks as
 * NAND does, on demand: blocks that wear out or come bad from the factory, bits read wrong that
 * the ECC corrects or cannot, the power cut in the middle of a write or an erase. Then the flash
 * device over it (janus,nand-bbm), as littlefs sees it, and, on a chip erased as the board
 * started, the blocks sifli_bbm swaps there (test_bbm.c); the early operations, from
 * PRE_KERNEL_1 on (test_early.c); the chips the watch's driver does not know (test_unlisted.c);
 * /user to the end of the flash device (test_user.c), which on a larger chip than the watch's
 * (testcase.yaml) is all that is tested.
 *
 * The test has the chip's last blocks to itself, past the partitions it uses: the file keeps
 * what the last run did to them, so each case first makes its blocks as new.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_bbm.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The test's blocks of the chip itself: among its last 1/32, sifli_bbm's spare ones, above the
 * four its tables take, from the first up, and below those it swaps in, from the last down
 */
#define B0 1000
/* The flash device's blocks the test has, inside /user, which nothing mounts here */
#define L0 600
/* nand.overlay's block bad from the factory */
#define FACTORY_BAD 1020
/* nand.overlay's blocks the fake NAND may not change, in the flash device, in no partition used */
#define LOCKED_FIRST 980
#define LOCKED_COUNT 4

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));
static const struct device *const s_flash = DEVICE_DT_GET(DT_NODELABEL(sim_flash));

static uint8_t s_page[PAGE], s_back[PAGE], s_spare[SPARE];
static int s_power_lost;

/* The power cut: counted, and the test goes on, where the board would start over */
void sim_nand_power_lost(const struct device *dev)
{
	CHECK(dev == s_nand);
	s_power_lost++;
}

/* Page data that differs from page to page and from 0xff */
static void pattern(uint8_t *p, uint32_t seed)
{
	for (uint32_t i = 0; i < PAGE; i++)
		p[i] = (uint8_t)(i * 7 + seed * 13 + 1);
}

static bool all(const uint8_t *p, size_t len, uint8_t v)
{
	for (size_t i = 0; i < len; i++) {
		if (p[i] != v)
			return false;
	}
	return true;
}

static void renew(uint32_t first, uint32_t count)
{
	for (uint32_t b = first; b < first + count; b++)
		CHECK_EQ(sim_nand_renew(s_nand, b), 0);
}

static void test_info(void)
{
	const struct nand_info *ni = nand_info(s_nand);

	CHECK(device_is_ready(s_nand));
	CHECK_EQ(ni->page_size, PAGE);
	CHECK_EQ(ni->spare_size, SPARE);
	CHECK_EQ(ni->pages_per_block, PAGES);
	CHECK_EQ(ni->blocks, 1024);
	CHECK_EQ(ni->ecc_bits, 8);
	CHECK_EQ(ni->ecc_step, 512);
	CHECK_EQ(ni->id[0], 0x3c);
	CHECK_EQ(ni->id[1], 0xd1);
	CHECK_EQ(ni->id[2], 0xd1);
}

/* The devicetree's block bad from the factory (nand.overlay), marked as the board started */
static void test_factory_dt(void)
{
	CHECK_EQ(nand_is_bad(s_nand, FACTORY_BAD), 1);
	CHECK_EQ(nand_erase(s_nand, FACTORY_BAD), -EIO);
	CHECK_EQ(nand_is_bad(s_nand, FACTORY_BAD - 1), 0);
}

/*
 * The blocks of protected-blocks (nand.overlay): not written, erased or marked, -EACCES,
 * the stats untouched; still read. The blocks on either side as ever.
 */
static void test_locked(void)
{
	struct sim_nand_stats a, b;
	uint32_t blk = LOCKED_FIRST;

	renew(LOCKED_FIRST - 1, LOCKED_COUNT + 2);
	pattern(s_page, 3);
	sim_nand_stats(s_nand, &a);
	for (; blk < LOCKED_FIRST + LOCKED_COUNT; blk++) {
		CHECK_EQ(nand_write(s_nand, blk, 0, s_page, NULL, 0), -EACCES);
		CHECK_EQ(nand_erase(s_nand, blk), -EACCES);
		CHECK_EQ(nand_mark_bad(s_nand, blk), -EACCES);
		CHECK_EQ(nand_is_bad(s_nand, blk), 0);
		CHECK_EQ(nand_read(s_nand, blk, 0, 0, s_back, PAGE, NULL, 0), 0);
		CHECK(all(s_back, PAGE, 0xff));
	}
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(b.writes, a.writes);
	CHECK_EQ(b.erases, a.erases);
	CHECK_EQ(b.marked, a.marked);
	CHECK_EQ(nand_write(s_nand, LOCKED_FIRST - 1, 0, s_page, NULL, 0), 0);
	CHECK_EQ(nand_write(s_nand, LOCKED_FIRST + LOCKED_COUNT, 0, s_page, NULL, 0), 0);
	CHECK_EQ(nand_erase(s_nand, LOCKED_FIRST + LOCKED_COUNT), 0);
	renew(LOCKED_FIRST - 1, LOCKED_COUNT + 2);
}

/*
 * A block of 256 KB, unlocked on a chip not known, against the watch's protected-blocks of
 * 128 KB blocks (boards/hk/hk10promax/hk10promax-layout.dtsi): protected if either of its 128 KB
 * is, so that the backup table of such a chip, in one block with the table at 0x0, is not changed;
 * any block past the ranges is not, whatever the chip's size.
 */
static void test_span(void)
{
	static const uint32_t ranges[] = { 0, 1, 2, 4 };
	static const uint32_t ranges3[] = { 3, 3 };
	const struct nand_protected p = { ranges, ARRAY_SIZE(ranges) };
	const struct nand_protected p3 = { ranges3, ARRAY_SIZE(ranges3) };
	const struct nand_protected none = { ranges, 0 };
	const uint32_t kb = 1024;

	CHECK(nand_protected_span(&p, 128 * kb, 256 * kb, 0));
	CHECK(nand_protected_span(&p, 128 * kb, 256 * kb, 1));
	CHECK(nand_protected_span(&p, 128 * kb, 256 * kb, 2));
	CHECK(!nand_protected_span(&p, 128 * kb, 256 * kb, 3));
	CHECK(!nand_protected_span(&p, 128 * kb, 256 * kb, 511));
	CHECK(!nand_protected_span(&p, 128 * kb, 256 * kb, 2047));
	/* Its second 128 KB protected, the first not */
	CHECK(nand_protected_span(&p3, 128 * kb, 256 * kb, 1));
	CHECK(!nand_protected_span(&p3, 128 * kb, 256 * kb, 0));
	/* Blocks of the watch's own size: the list as it is; without one, none */
	for (uint32_t b = 0; b < 4100; b++) {
		CHECK_EQ(nand_protected_span(&p, 128 * kb, 128 * kb, b),
			 b == 0 || (b >= 2 && b < 6));
		CHECK(!nand_protected_span(&none, 128 * kb, 128 * kb, b));
	}
	/* Smaller ones: of the watch's block they are in */
	CHECK(nand_protected_span(&p, 128 * kb, 64 * kb, 1));
	CHECK(!nand_protected_span(&p, 128 * kb, 64 * kb, 2));
	CHECK(!nand_protected_span(&p, 128 * kb, 64 * kb, 3));
	CHECK(nand_protected_span(&p, 128 * kb, 64 * kb, 4));
	CHECK(nand_protected_span(&p, 128 * kb, 64 * kb, 11));
	CHECK(!nand_protected_span(&p, 128 * kb, 64 * kb, 12));
}

/* Erased reads 0xff; a page written reads back, part of it too, and its spare bytes */
static void test_write_read(void)
{
	uint8_t spare[4] = { 0x11, 0x22, 0x33, 0x44 };

	renew(B0, 1);
	CHECK_EQ(nand_read(s_nand, B0, 0, 0, s_back, PAGE, s_spare, SPARE), 0);
	CHECK(all(s_back, PAGE, 0xff));
	CHECK(all(s_spare, SPARE, 0xff));

	pattern(s_page, 1);
	CHECK_EQ(nand_write(s_nand, B0, 0, s_page, spare, sizeof(spare)), 0);
	CHECK_EQ(nand_read(s_nand, B0, 0, 0, s_back, PAGE, s_spare, SPARE), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	CHECK(!memcmp(s_spare, spare, sizeof(spare)));
	CHECK(all(s_spare + sizeof(spare), SPARE - sizeof(spare), 0xff));
	CHECK_EQ(nand_read(s_nand, B0, 0, 1000, s_back, 100, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page + 1000, 100));

	/* Spare bytes only, the data left erased */
	CHECK_EQ(nand_write(s_nand, B0, 1, NULL, spare, 2), 0);
	CHECK_EQ(nand_read(s_nand, B0, 1, 0, s_back, PAGE, s_spare, 2), 0);
	CHECK(all(s_back, PAGE, 0xff));
	CHECK(!memcmp(s_spare, spare, 2));
}

/* A page once between two erases, and after the pages after it; an erase is of the whole block */
static void test_write_once(void)
{
	struct sim_nand_stats a, b;

	sim_nand_stats(s_nand, &a);
	renew(B0, 1);
	pattern(s_page, 2);
	CHECK_EQ(nand_write(s_nand, B0, 5, s_page, NULL, 0), 0);
	pattern(s_back, 3);
	CHECK_EQ(nand_write(s_nand, B0, 5, s_back, NULL, 0), -EINVAL);
	/* Not even all 0xff, which a NAND would take but leave the page as it was */
	CHECK_EQ(nand_write(s_nand, B0, 5, NULL, NULL, 0), -EINVAL);
	CHECK_EQ(nand_read(s_nand, B0, 5, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	/* The page after it is still erased, and takes its write; one before it does not */
	CHECK_EQ(nand_write(s_nand, B0, 6, s_page, NULL, 0), 0);
	CHECK_EQ(nand_write(s_nand, B0, 4, s_page, NULL, 0), -EINVAL);
	CHECK_EQ(nand_read(s_nand, B0, 4, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(all(s_back, PAGE, 0xff));
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(b.broken_rules, a.broken_rules + 3);

	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(nand_read(s_nand, B0, 5, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(all(s_back, PAGE, 0xff));
	pattern(s_page, 4);
	CHECK_EQ(nand_write(s_nand, B0, 5, s_page, NULL, 0), 0);
	CHECK_EQ(nand_read(s_nand, B0, 5, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
}

static void test_range(void)
{
	CHECK_EQ(nand_read(s_nand, 1024, 0, 0, s_back, PAGE, NULL, 0), -EINVAL);
	CHECK_EQ(nand_read(s_nand, B0, 64, 0, s_back, PAGE, NULL, 0), -EINVAL);
	CHECK_EQ(nand_read(s_nand, B0, 0, 1, s_back, PAGE, NULL, 0), -EINVAL);
	CHECK_EQ(nand_read(s_nand, B0, 0, 0, NULL, 0, s_spare, SPARE + 1), -EINVAL);
	CHECK_EQ(nand_write(s_nand, 1024, 0, s_page, NULL, 0), -EINVAL);
	CHECK_EQ(nand_write(s_nand, B0, 0, s_page, s_spare, SPARE + 1), -EINVAL);
	CHECK_EQ(nand_erase(s_nand, 1024), -EINVAL);
	CHECK_EQ(nand_is_bad(s_nand, 1024), -EINVAL);
	CHECK_EQ(nand_mark_bad(s_nand, 1024), -EINVAL);
}

/* The mark is the first spare byte of the first page, whether that page is written or not */
static void test_bad_marks(void)
{
	renew(B0, 2);
	CHECK_EQ(nand_is_bad(s_nand, B0), 0);
	CHECK_EQ(nand_mark_bad(s_nand, B0), 0);
	CHECK_EQ(nand_is_bad(s_nand, B0), 1);
	CHECK_EQ(nand_read(s_nand, B0, 0, 0, s_back, PAGE, s_spare, 2), 0);
	CHECK_EQ(s_spare[0], 0);
	CHECK_EQ(s_spare[1], 0xff);

	pattern(s_page, 5);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 0, s_page, NULL, 0), 0);
	CHECK_EQ(nand_mark_bad(s_nand, B0 + 1), 0);
	CHECK_EQ(nand_is_bad(s_nand, B0 + 1), 1);
	CHECK_EQ(nand_read(s_nand, B0 + 1, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));

	renew(B0, 2);
	CHECK_EQ(nand_is_bad(s_nand, B0), 0);
	CHECK_EQ(nand_is_bad(s_nand, B0 + 1), 0);
}

/* Bad from the factory: marked, and nothing takes; worn out: reads still work */
static void test_bad_blocks(void)
{
	renew(B0, 2);
	CHECK_EQ(sim_nand_factory_bad(s_nand, B0), 0);
	CHECK_EQ(nand_is_bad(s_nand, B0), 1);
	CHECK_EQ(nand_erase(s_nand, B0), -EIO);
	CHECK_EQ(nand_write(s_nand, B0, 3, s_page, NULL, 0), -EIO);
	CHECK_EQ(nand_is_bad(s_nand, B0), 1);

	pattern(s_page, 6);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 0, s_page, NULL, 0), 0);
	CHECK_EQ(sim_nand_wear_out(s_nand, B0 + 1), 0);
	CHECK_EQ(nand_is_bad(s_nand, B0 + 1), 0);
	CHECK_EQ(nand_read(s_nand, B0 + 1, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	/* A write that fails leaves the page written, and unreadable */
	CHECK_EQ(nand_write(s_nand, B0 + 1, 1, s_page, NULL, 0), -EIO);
	CHECK_EQ(nand_read(s_nand, B0 + 1, 1, 0, s_back, PAGE, NULL, 0), -EBADMSG);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 1, s_page, NULL, 0), -EINVAL);
	CHECK_EQ(nand_erase(s_nand, B0 + 1), -EIO);
	CHECK_EQ(nand_read(s_nand, B0 + 1, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	renew(B0, 2);
}

/* Up to 8 bits in a step the ECC corrects; more, the step comes back wrong */
static void test_flips(void)
{
	renew(B0, 1);
	pattern(s_page, 7);
	CHECK_EQ(nand_write(s_nand, B0, 2, s_page, NULL, 0), 0);

	CHECK_EQ(sim_nand_flip(s_nand, B0, 2, 1, 3), 0);
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_back, PAGE, NULL, 0), 3);
	CHECK(!memcmp(s_back, s_page, PAGE));
	CHECK_EQ(sim_nand_flip(s_nand, B0, 2, 3, 8), 0);
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_back, PAGE, NULL, 0), 8);
	CHECK(!memcmp(s_back, s_page, PAGE));

	CHECK_EQ(sim_nand_flip(s_nand, B0, 2, 2, 9), 0);
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_back, PAGE, NULL, 0), -EBADMSG);
	CHECK(!memcmp(s_back, s_page, 2 * 512));
	CHECK(memcmp(s_back + 2 * 512, s_page + 2 * 512, 512) != 0);
	CHECK(!memcmp(s_back + 3 * 512, s_page + 3 * 512, 512));
	/* The same wrong data every time */
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_page, PAGE, NULL, 0), -EBADMSG);
	CHECK(!memcmp(s_back, s_page, PAGE));
	/* A read of the steps that are right only is right */
	pattern(s_page, 7);
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_back, 512, NULL, 0), -EBADMSG);
	CHECK(!memcmp(s_back, s_page, 512));

	CHECK_EQ(sim_nand_flip(s_nand, B0, 2, 2, 0), 0);
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_back, PAGE, NULL, 0), 8);
	/* An erased page may read wrong too; an erase takes it all away */
	CHECK_EQ(sim_nand_flip(s_nand, B0, 9, 0, 1), 0);
	CHECK_EQ(nand_read(s_nand, B0, 9, 0, s_back, PAGE, NULL, 0), 1);
	CHECK(all(s_back, PAGE, 0xff));
	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(nand_read(s_nand, B0, 2, 0, s_back, PAGE, NULL, 0), 0);
	CHECK_EQ(nand_read(s_nand, B0, 9, 0, s_back, PAGE, NULL, 0), 0);

	CHECK_EQ(sim_nand_flip(s_nand, B0, 64, 0, 1), -EINVAL);
	CHECK_EQ(sim_nand_flip(s_nand, B0, 0, 4, 1), -EINVAL);
}

/* The power goes in a write: half the page written, and the page unreadable */
static void test_cut_write(void)
{
	struct sim_nand_stats st;

	renew(B0, 1);
	s_power_lost = 0;
	sim_nand_cut(s_nand, 2, false);
	sim_nand_stats(s_nand, &st);
	CHECK_EQ(st.cut_in, 2);
	pattern(s_page, 8);
	CHECK_EQ(nand_write(s_nand, B0, 0, s_page, NULL, 0), 0);
	CHECK_EQ(s_power_lost, 0);
	CHECK_EQ(nand_write(s_nand, B0, 1, s_page, NULL, 0), -EIO);
	CHECK_EQ(s_power_lost, 1);
	CHECK_EQ(nand_read(s_nand, B0, 1, 0, s_back, PAGE, NULL, 0), -EBADMSG);
	CHECK(!memcmp(s_back, s_page, PAGE / 2));
	CHECK(all(s_back + PAGE / 2, PAGE / 2, 0xff));
	CHECK_EQ(nand_write(s_nand, B0, 1, s_page, NULL, 0), -EINVAL);
	/* Once only */
	CHECK_EQ(nand_write(s_nand, B0, 2, s_page, NULL, 0), 0);
	CHECK_EQ(s_power_lost, 1);
	CHECK_EQ(nand_read(s_nand, B0, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(nand_read(s_nand, B0, 1, 0, s_back, PAGE, NULL, 0), 0);
}

/* The power goes in an erase: the first half of the block erased, the rest as it was */
static void test_cut_erase(void)
{
	renew(B0, 1);
	for (uint32_t p = 0; p < PAGES; p++) {
		pattern(s_page, p);
		CHECK_EQ(nand_write(s_nand, B0, p, s_page, NULL, 0), 0);
	}
	s_power_lost = 0;
	sim_nand_cut(s_nand, 1, false);
	CHECK_EQ(nand_erase(s_nand, B0), -EIO);
	CHECK_EQ(s_power_lost, 1);
	for (uint32_t p = 0; p < PAGES; p++) {
		CHECK_EQ(nand_read(s_nand, B0, p, 0, s_back, PAGE, NULL, 0), 0);
		pattern(s_page, p);
		if (p < PAGES / 2)
			CHECK(all(s_back, PAGE, 0xff));
		else
			CHECK(!memcmp(s_back, s_page, PAGE));
	}
	/* Taken back: nothing is cut */
	sim_nand_cut(s_nand, 1, false);
	sim_nand_cut(s_nand, 0, false);
	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(s_power_lost, 1);
}

/* Only the writes, or the erases, of the pages asked for: counted, and cut in */
static void test_cut_where(void)
{
	struct sim_nand_filter wr = { .kind = SIM_NAND_WRITES,
				      .first = (B0 + 1) * PAGES + 2,
				      .pages = 3 };
	struct sim_nand_filter er = { .kind = SIM_NAND_ERASES,
				      .first = (B0 + 1) * PAGES + 10,
				      .pages = 1 };
	struct sim_nand_cut cut = { .n = 2, .filter = wr };
	struct sim_nand_stats st;

	renew(B0, 2);
	sim_nand_count(s_nand, &wr);
	s_power_lost = 0;
	sim_nand_cut_at(s_nand, &cut);
	pattern(s_page, 10);
	/* Block B0 is not in it, nor page 0 or 1 of B0 + 1, nor any erase */
	CHECK_EQ(nand_write(s_nand, B0, 2, s_page, NULL, 0), 0);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 0, s_page, NULL, 0), 0);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 1, s_page, NULL, 0), 0);
	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 2, s_page, NULL, 0), 0);
	sim_nand_stats(s_nand, &st);
	CHECK_EQ(st.counted, 1);
	CHECK_EQ(st.cut_in, 1);
	CHECK_EQ(s_power_lost, 0);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 3, s_page, NULL, 0), -EIO);
	CHECK_EQ(s_power_lost, 1);
	CHECK_EQ(nand_read(s_nand, B0 + 1, 3, 0, s_back, PAGE, NULL, 0), -EBADMSG);
	sim_nand_stats(s_nand, &st);
	CHECK_EQ(st.counted, 2);
	CHECK_EQ(st.cut_in, 0);

	/* An erase whose block has a page in it */
	sim_nand_count(s_nand, &er);
	cut.n = 1;
	cut.filter = er;
	sim_nand_cut_at(s_nand, &cut);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 10, s_page, NULL, 0), 0);
	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(s_power_lost, 1);
	CHECK_EQ(nand_erase(s_nand, B0 + 1), -EIO);
	CHECK_EQ(s_power_lost, 2);
	sim_nand_stats(s_nand, &st);
	CHECK_EQ(st.counted, 1);
	renew(B0, 2);
}

/* The other two of what is armed: a write that goes in wrong unsaid, and a block that goes bad */
static void test_armed(void)
{
	struct sim_nand_cut wrong = { .n = 2, .stop = SIM_NAND_CUT_WRONG, .wrong_at = 100 };
	struct sim_nand_cut fail = { .n = 1, .stop = SIM_NAND_CUT_FAIL };

	renew(B0, 2);
	s_power_lost = 0;
	pattern(s_page, 11);
	sim_nand_cut_at(s_nand, &wrong);
	for (uint32_t p = 0; p < 3; p++) {
		CHECK_EQ(nand_write(s_nand, B0, p, s_page, NULL, 0), 0);
		CHECK_EQ(nand_read(s_nand, B0, p, 0, s_back, PAGE, NULL, 0), 0);
		if (p == 1) {
			CHECK_EQ(s_back[100], s_page[100] ^ 0xff);
			s_back[100] = s_page[100];
		}
		CHECK(memcmp(s_back, s_page, PAGE) == 0);
	}
	sim_nand_cut_at(s_nand, &fail);
	CHECK_EQ(nand_write(s_nand, B0 + 1, 0, s_page, NULL, 0), -EIO);
	CHECK_EQ(nand_write(s_nand, B0, 3, s_page, NULL, 0), 0);
	CHECK_EQ(nand_erase(s_nand, B0 + 1), -EIO);
	CHECK_EQ(nand_erase(s_nand, B0), 0);
	CHECK_EQ(s_power_lost, 0);
	renew(B0, 2);
}

static void test_stats(void)
{
	struct sim_nand_stats a, b;

	renew(B0, 3);
	sim_nand_stats(s_nand, &a);
	CHECK_EQ(nand_write(s_nand, B0, 0, s_page, NULL, 0), 0);
	CHECK_EQ(sim_nand_wear_out(s_nand, B0 + 1), 0);
	CHECK_EQ(sim_nand_factory_bad(s_nand, B0 + 2), 0);
	CHECK_EQ(sim_nand_flip(s_nand, B0, 0, 0, 1), 0);
	CHECK_EQ(nand_erase(s_nand, B0 + 1), -EIO);
	sim_nand_stats(s_nand, &b);
	/* The factory's mark is a page written too */
	CHECK_EQ(b.written, a.written + 2);
	CHECK_EQ(b.worn, a.worn + 2);
	CHECK_EQ(b.marked, a.marked + 1);
	CHECK_EQ(b.odd, a.odd + 1);
	CHECK_EQ(b.writes, a.writes + 1);
	CHECK_EQ(b.erases, a.erases + 1);
	renew(B0, 3);
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(b.written, a.written);
	CHECK_EQ(b.worn, a.worn);
	CHECK_EQ(b.odd, a.odd);
}

/*
 * The flash device over the NAND (janus,nand-bbm), as littlefs sees it: the chip less its last
 * 1/32, pages written once, blocks erased whole, reads the ECC could not correct -EFAULT. Its
 * blocks from L0 on are the test's, inside /user, which nothing mounts here: so long as none is
 * swapped (test_bbm.c), each is the chip's block of the same number.
 */
static void test_flash(void)
{
	const struct flash_parameters *fp = flash_get_parameters(s_flash);
	off_t at = (off_t)L0 * PAGES * PAGE;
	struct flash_pages_info info;
	uint64_t size;

	CHECK(device_is_ready(s_flash));
	CHECK_EQ(fp->write_block_size, PAGE);
	CHECK_EQ(fp->erase_value, 0xff);
	CHECK_EQ(flash_get_size(s_flash, &size), 0);
	CHECK_EQ(size, (uint64_t)(1024 - 1024 / 32) * PAGES * PAGE);
	CHECK_EQ(flash_get_page_info_by_offs(s_flash, at, &info), 0);
	CHECK_EQ(info.size, PAGES * PAGE);
	/* Past the device: the spare blocks are sifli_bbm's own */
	CHECK_EQ(flash_read(s_flash, (off_t)size, s_back, 1), -EINVAL);
	CHECK_EQ(flash_erase(s_flash, (off_t)size, PAGES * PAGE), -EINVAL);

	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), 0);
	pattern(s_page, 9);
	CHECK_EQ(flash_write(s_flash, at + PAGE, s_page, PAGE), 0);
	CHECK_EQ(flash_read(s_flash, at + PAGE + 10, s_back, 100), 0);
	CHECK(!memcmp(s_back, s_page + 10, 100));
	/* Across two pages, the second erased */
	CHECK_EQ(flash_read(s_flash, at + 2 * PAGE - 4, s_back, 8), 0);
	CHECK(!memcmp(s_back, s_page + PAGE - 4, 4));
	CHECK(all(s_back + 4, 4, 0xff));
	/* The fake NAND refuses a page written again, and so the device, the block not swapped */
	CHECK_EQ(flash_write(s_flash, at + PAGE, s_page, PAGE), -EINVAL);
	CHECK_EQ(flash_write(s_flash, at + 2 * PAGE + 16, s_page, 16), -EINVAL);
	CHECK_EQ(flash_erase(s_flash, at + PAGE, PAGES * PAGE), -EINVAL);

	CHECK_EQ(sim_nand_flip(s_nand, L0, 1, 0, 4), 0);
	CHECK_EQ(flash_read(s_flash, at + PAGE, s_back, PAGE), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	CHECK_EQ(sim_nand_flip(s_nand, L0, 1, 0, 12), 0);
	CHECK_EQ(flash_read(s_flash, at + PAGE, s_back, PAGE), -EFAULT);

	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), 0);
	CHECK_EQ(flash_read(s_flash, at + PAGE, s_back, PAGE), 0);
	CHECK(all(s_back, PAGE, 0xff));
}

/*
 * The flash device over blocks the fake NAND refuses to change (nand.overlay): its erases and
 * writes fail as refused, -EACCES, the block neither swapped nor marked bad, as sifli_bbm would
 * for a block that fails; reads go on, and so do the blocks around
 */
static void test_flash_locked(void)
{
	off_t at = (off_t)LOCKED_FIRST * PAGES * PAGE;
	struct sim_nand_stats a, b;

	renew(LOCKED_FIRST - 1, LOCKED_COUNT + 2);
	sim_nand_stats(s_nand, &a);
	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), -EACCES);
	pattern(s_page, 5);
	CHECK_EQ(flash_write(s_flash, at, s_page, PAGE), -EACCES);
	CHECK_EQ(flash_write(s_flash, at + 3 * PAGE, s_page, PAGE), -EACCES);
	/* Two blocks, the first one changed, the second refused */
	CHECK_EQ(flash_erase(s_flash, at - PAGES * PAGE, 2 * PAGES * PAGE), -EACCES);
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(b.marked, a.marked);
	CHECK_EQ(b.erases, a.erases + 1);
	for (uint32_t blk = LOCKED_FIRST; blk < LOCKED_FIRST + LOCKED_COUNT; blk++)
		CHECK_EQ(nand_is_bad(s_nand, blk), 0);
	CHECK_EQ(flash_read(s_flash, at, s_back, PAGE), 0);
	CHECK(all(s_back, PAGE, 0xff));
	/* Still the chip's block of the same number: refused again, nothing swapped in */
	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), -EACCES);
	CHECK_EQ(flash_write(s_flash, at - PAGES * PAGE, s_page, PAGE), 0);
	CHECK_EQ(nand_read(s_nand, LOCKED_FIRST - 1, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	renew(LOCKED_FIRST - 1, LOCKED_COUNT + 2);
}

/*
 * The read-only partitions (nand.overlay): crash, 512 KB at 0xc0000, and log after it, 1.5 MB.
 * Erased, written or marked bad, anywhere they touch: refused, nothing changed; read, as ever;
 * unlocked only whole, and then as any other
 */
static void test_read_only(void)
{
	const off_t crash = 0xc0000, log = 0x140000, blk = PAGES * PAGE;
	off_t at = crash + 2 * blk;
	struct sim_nand_stats a, b;

	renew(crash / blk, (log + 0x180000 - crash) / blk);
	sim_nand_stats(s_nand, &a);
	pattern(s_page, 7);
	CHECK_EQ(flash_erase(s_flash, at, blk), -EACCES);
	CHECK_EQ(flash_write(s_flash, at + PAGE, s_page, PAGE), -EACCES);
	/* Across a writable block and a read-only one: none of it */
	CHECK_EQ(flash_erase(s_flash, crash - blk, 2 * blk), -EACCES);
	CHECK_EQ(flash_write(s_flash, crash - PAGE, s_page, 2 * PAGE), -EACCES);
	CHECK_EQ(flash_ex_op(s_flash, FLASH_EX_OP_MARK_BAD_BLOCK, (uintptr_t)&at, NULL), -EACCES);
	sim_nand_stats(s_nand, &b);
	CHECK_EQ(b.writes, a.writes);
	CHECK_EQ(b.erases, a.erases);
	CHECK_EQ(flash_read(s_flash, at, s_back, PAGE), 0);

	/* Only whole: a part of crash unlocks nothing, crash whole only it */
	CHECK_EQ(nand_bbm_unlock(s_flash, crash, 0x40000), -EINVAL);
	CHECK_EQ(nand_bbm_unlock(s_flash, crash, 0x80000), 1);
	CHECK_EQ(flash_erase(s_flash, at, blk), 0);
	CHECK_EQ(flash_write(s_flash, at + PAGE, s_page, PAGE), 0);
	CHECK_EQ(flash_read(s_flash, at + PAGE, s_back, PAGE), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	CHECK_EQ(flash_erase(s_flash, log, blk), -EACCES);
	CHECK_EQ(flash_erase(s_flash, log - blk, 2 * blk), -EACCES);
	/* Both, crash again among them; not the original, before them */
	CHECK_EQ(nand_bbm_unlock(s_flash, crash, log + 0x180000 - crash), 2);
	CHECK_EQ(flash_erase(s_flash, crash - blk, blk), -EACCES);
	/* The two tables at 0x0 and 0x20000: the backup's writer alone unlocks it (ftab.c) */
	CHECK_EQ(flash_erase(s_flash, 0, blk), -EACCES);
	CHECK_EQ(flash_erase(s_flash, blk, blk), -EACCES);
	CHECK_EQ(flash_write(s_flash, 0, s_page, PAGE), -EACCES);
	CHECK_EQ(flash_erase(s_flash, log - blk, 2 * blk), 0);
	CHECK_EQ(flash_erase(s_flash, at, blk), 0);
	renew(crash / blk, (log + 0x180000 - crash) / blk);
}

/*
 * With sifli_bbm's spare blocks not writable (no_swap.overlay): a block that fails, or is
 * marked bad, is not swapped but fails the flash call, -EIO, nothing written to the spare
 * blocks nor to sifli_bbm's tables, and stays where it was; marking one bad is refused
 */
static void test_no_swap(void)
{
	const uint32_t blk = L0 + 5;
	off_t at = (off_t)blk * PAGES * PAGE;
	struct sim_nand_stats a, b;

	renew(blk, 1);
	CHECK(!nand_may_change(s_nand, 1023));
	CHECK(nand_may_change(s_nand, blk));
	sim_nand_stats(s_nand, &a);
	CHECK_EQ(sim_nand_wear_out(s_nand, blk), 0);
	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), -EIO);
	pattern(s_page, 11);
	CHECK_EQ(flash_write(s_flash, at, s_page, PAGE), -EIO);
	CHECK_EQ(nand_is_bad(s_nand, blk), 0);
	CHECK_EQ(flash_ex_op(s_flash, FLASH_EX_OP_MARK_BAD_BLOCK, (uintptr_t)&at, NULL), -EACCES);
	/* A block marked bad underneath: not erased, and not swapped either */
	CHECK_EQ(sim_nand_renew(s_nand, blk), 0);
	CHECK_EQ(nand_mark_bad(s_nand, blk), 0);
	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), -EIO);
	sim_nand_stats(s_nand, &b);
	/*
	 * The erase and the write of the worn block, and the mark: nothing more, in the spare
	 * blocks nor sifli_bbm's tables
	 */
	CHECK_EQ(b.marked, a.marked + 1);
	CHECK_EQ(b.erases, a.erases + 1);
	CHECK_EQ(b.writes, a.writes + 1);
	/* Still the chip's block of the same number */
	CHECK_EQ(sim_nand_renew(s_nand, blk), 0);
	CHECK_EQ(flash_erase(s_flash, at, PAGES * PAGE), 0);
	CHECK_EQ(flash_write(s_flash, at, s_page, PAGE), 0);
	CHECK_EQ(nand_read(s_nand, blk, 0, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(!memcmp(s_back, s_page, PAGE));
	renew(blk, 1);
}

void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s: %s\n", name, test_failures == before ? "ok" : "FAILED");
}

int test_failures;

static void test_early_run(void)
{
	test_early(s_nand);
}

static void test_unlisted_run(void)
{
	test_unlisted(s_nand);
}

static void test_user_run(void)
{
	test_user(s_nand, s_flash);
}

static void test_no_table_run(void)
{
	test_no_table(s_nand, s_flash);
}

int main(void)
{
	/* The chip erased, and no table made: no flash device to test the rest on */
	if (!IS_ENABLED(CONFIG_FLASH_NAND_BBM_MAKE_TABLE)) {
		run("no table of bad blocks", test_no_table_run);
		printf("%d failure(s)\n", test_failures);
		exit(test_failures == 0 ? 0 : 1);
	}
	/* A larger chip: the test's blocks are not where they are on the watch's, /user alone */
	if (nand_info(s_nand)->blocks != SIM_NAND_BLOCKS) {
		run("user to the end", test_user_run);
		printf("%d failure(s)\n", test_failures);
		exit(test_failures == 0 ? 0 : 1);
	}
	run("info", test_info);
	run("protected over blocks of another size", test_span);
	/* The spare blocks, the test's own raw blocks among them, not writable: that alone */
	if (!nand_may_change(s_nand, 1023)) {
		run("no swap", test_no_swap);
		printf("%d failure(s)\n", test_failures);
		exit(test_failures == 0 ? 0 : 1);
	}
	run("factory bad from the devicetree", test_factory_dt);
	run("blocks not writable", test_locked);
	run("write and read", test_write_read);
	run("write once", test_write_once);
	run("range", test_range);
	run("bad marks", test_bad_marks);
	run("bad blocks", test_bad_blocks);
	run("flips", test_flips);
	run("cut in a write", test_cut_write);
	run("cut in an erase", test_cut_erase);
	run("cut where asked", test_cut_where);
	run("wrong or bad where asked", test_armed);
	run("stats", test_stats);
	run("flash", test_flash);
	run("flash over blocks not writable", test_flash_locked);
	run("read-only partitions", test_read_only);
	run("early", test_early_run);
	run("chips not in the table", test_unlisted_run);
	run("user to the end", test_user_run);
#ifdef CONFIG_JANUS_NAND_SIM_ERASED_AT_BOOT
	test_bbm(s_nand, s_flash);
#endif
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
	return 0;
}
