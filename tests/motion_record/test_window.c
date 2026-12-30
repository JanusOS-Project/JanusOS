// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder's window of the flash (services/record/window.c and zephyr/record.c) on the fake
 * NAND, as each of the recorder's builds is meant to see it. All that is outside the window is
 * the same after each part, to the last spare byte.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

#ifndef TEST_REFUSED
static struct window s_window;
#endif
static struct record_chip s_chip;
static uint32_t s_outside;

static struct sim_nand_stats stats(void)
{
	struct sim_nand_stats st;

	CHECK_EQ(sim_nand_stats(nand, &st), 0);
	return st;
}

/* The driver refuses every block that this build is not for, and changes nothing */
static void test_protection(void)
{
	const uint32_t blocks[] = { 0,
				    2,
				    RECORD_WINDOW - 1,
				    RECORD_WINDOW + RECORD_BLOCKS,
				    nand_info(nand)->blocks - 32,
				    nand_info(nand)->blocks - 1 };
	struct sim_nand_stats before = stats(), after;

	ARRAY_FOR_EACH(blocks, i) {
#ifdef TEST_REFUSED
		/* The bad block layer has its spare blocks open there */
		if (TEST_REFUSED == RECORD_TABLE && blocks[i] >= nand_info(nand)->blocks - 32)
			continue;
#endif
		CHECK(!nand_may_change(nand, blocks[i]));
		CHECK_EQ(nand_write(nand, blocks[i], 0, page_make(1), NULL, 0), -EACCES);
		CHECK_EQ(nand_erase(nand, blocks[i]), -EACCES);
		CHECK_EQ(nand_mark_bad(nand, blocks[i]), -EACCES);
	}
#if defined(CONFIG_JANUS_RECORD_CHECK)
	CHECK_EQ(nand_erase(nand, RECORD_WINDOW), -EACCES);
#elif defined(CONFIG_JANUS_RECORD_TRIAL)
	CHECK_EQ(nand_erase(nand, RECORD_WINDOW + 1), -EACCES);
#endif
	after = stats();
	CHECK_EQ(after.writes, before.writes);
	CHECK_EQ(after.erases, before.erases);
	CHECK_EQ(after.marked, before.marked);
}

#ifdef TEST_REFUSED
/* What this build's chip is wrong in, and that nothing of it is changed by looking */
static void test_refused(void)
{
	struct sim_nand_stats before = stats(), after;

	CHECK_EQ(record_hw_check(&s_chip), TEST_REFUSED);
	after = stats();
	CHECK_EQ(after.writes, before.writes);
	CHECK_EQ(after.erases, before.erases);
	printf("blocks=%u open=%u swapped=%u mount=%d used=%u in_window=%u\n",
	       (unsigned)s_chip.blocks, (unsigned)s_chip.open, (unsigned)s_chip.swapped,
	       s_chip.mount, (unsigned)s_chip.used, (unsigned)s_chip.used_inside);
}
#else
static void test_check(void)
{
	struct sim_nand_stats before = stats(), after;

	CHECK_EQ(record_hw_check(&s_chip), RECORD_FINE);
	CHECK_EQ(s_chip.blocks, 1024);
	CHECK_EQ(s_chip.id[1], 0xd1);
	CHECK_EQ(s_chip.user_at, 0x02ea0000);
	CHECK_EQ(s_chip.user_size, 0x04d60000);
	CHECK_EQ(s_chip.swapped, 0);
	CHECK_EQ(s_chip.open, IS_ENABLED(CONFIG_JANUS_RECORD_DAY)   ? RECORD_BLOCKS :
			      IS_ENABLED(CONFIG_JANUS_RECORD_TRIAL) ? 1 :
								      0);
	/* The superblocks, two directories and the files */
	CHECK(s_chip.used >= 6 && s_chip.used < 20);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.count[WINDOW_BLANK], RECORD_BLOCKS);
	CHECK_EQ(window_free(&s_window), RECORD_BLOCKS * RECORD_BLOCK_PAGES);
	CHECK_EQ(s_window.number, 0);
	after = stats();
	CHECK_EQ(after.writes, before.writes);
	CHECK_EQ(after.erases, before.erases);

	/* A build whose overlay leaves other blocks open */
	sim_nand_open(nand, true);
	CHECK_EQ(record_hw_check(&s_chip), RECORD_PROTECTION);
	CHECK_EQ(s_chip.open, 1024);
	sim_nand_open(nand, false);
}

/* No file system, which must not be made one */
static void test_unformatted(void)
{
	struct sim_nand_stats before, after;

	chip_unformat();
	before = stats();
	CHECK_EQ(record_hw_check(&s_chip), RECORD_MOUNT);
	CHECK(s_chip.mount < 0);
	after = stats();
	CHECK_EQ(after.writes, before.writes);
	CHECK_EQ(after.erases, before.erases);
}
#endif

#if defined(CONFIG_JANUS_RECORD_TRIAL)
static void test_trial(void)
{
	struct window_trial t;
	struct sim_nand_stats before = stats(), after;

	CHECK_EQ(window_trial(&s_window, &t), 0);
	after = stats();
	CHECK_EQ(after.writes - before.writes, RECORD_BLOCK_PAGES);
	CHECK_EQ(after.erases - before.erases, 2);
	CHECK(window_is_blank());
	CHECK_EQ(s_window.kind[0], WINDOW_BLANK);

	/* Not over anything */
	chip_fill(RECORD_WINDOW);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.kind[0], WINDOW_OTHER);
	CHECK_EQ(window_trial(&s_window, &t), -ENOTEMPTY);
	CHECK_EQ(stats().erases, after.erases);
	/* A block that fails */
	CHECK_EQ(sim_nand_renew(nand, RECORD_WINDOW), 0);
	CHECK_EQ(sim_nand_wear_out(nand, RECORD_WINDOW), 0);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(window_trial(&s_window, &t), -EIO);
	CHECK_EQ(sim_nand_renew(nand, RECORD_WINDOW), 0);
}
#endif

#if defined(CONFIG_JANUS_RECORD_DAY) && !defined(TEST_REFUSED)
/* Append pages n to last: how many were taken */
static uint32_t append(uint32_t n, uint32_t last, uint32_t session)
{
	uint32_t from = n;

	while (n <= last && window_append(&s_window, page_make(n), session, 0) == 0)
		n++;
	return n - from;
}

static void renew(void)
{
	for (uint32_t block = 0; block < RECORD_BLOCKS; block++)
		CHECK_EQ(sim_nand_renew(nand, RECORD_WINDOW + block), 0);
	CHECK_EQ(window_scan(&s_window), 0);
}

static void test_append(void)
{
	struct sim_nand_stats before = stats(), after;

	CHECK_EQ(append(1, 100, 1), 100);
	after = stats();
	CHECK_EQ(after.writes - before.writes, 100);
	CHECK_EQ(after.erases - before.erases, 2);
	for (uint32_t n = 1; n <= 100; n++)
		CHECK(page_there(RECORD_WINDOW + (n - 1) / 64, (n - 1) % 64, n));

	/* After a start: behind the last, but for one page that a cut may have begun */
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.number, 100);
	CHECK_EQ(s_window.session, 1);
	CHECK_EQ(s_window.pages, 100);
	CHECK_EQ(s_window.block, 1);
	CHECK_EQ(s_window.page, 37);
	CHECK_EQ(append(101, 127, 2), 27);
	CHECK(page_there(RECORD_WINDOW + 1, 37, 101));
	CHECK_EQ(s_window.block, 2);
	/* The last page of a block: the next session begins the next one */
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.block, 2);
	CHECK_EQ(s_window.page, 0);
	/* And the last but one */
	CHECK_EQ(append(128, 128 + 62, 2), 63);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.block, 3);
	/* A page torn by a cut: never written again */
	CHECK_EQ(append(191, 192, 3), 2);
	CHECK_EQ(sim_nand_flip(nand, RECORD_WINDOW + 3, 1, 0, 20), 0);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.number, 191);
	CHECK_EQ(s_window.block, 3);
	CHECK_EQ(s_window.page, 3);
	CHECK_EQ(s_window.count[WINDOW_OURS], 4);
	/* The first of a block: nothing to be read there, and the block is left */
	CHECK_EQ(sim_nand_flip(nand, RECORD_WINDOW + 3, 0, 0, 20), 0);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.count[WINDOW_TORN], 1);
	CHECK_EQ(s_window.block, 4);
	CHECK_EQ(append(191, 191, 4), 1);
	CHECK(page_there(RECORD_WINDOW + 4, 0, 191));

	CHECK_EQ(window_erase(&s_window), 5);
	CHECK(window_is_blank());
	CHECK_EQ(s_window.block, 0);
	CHECK_EQ(window_erase(&s_window), 0);
	CHECK_EQ(stats().broken_rules, 0);
}

/* Blocks marked bad, blocks that fail, and blocks with something else in them */
static void test_bad_blocks(void)
{
	struct sim_nand_stats before, after;
	static const uint8_t blocks[] = { 0, 3, 6 };
	uint32_t n = 1;

	renew();
	CHECK_EQ(sim_nand_factory_bad(nand, RECORD_WINDOW + 1), 0);
	CHECK_EQ(sim_nand_wear_out(nand, RECORD_WINDOW + 2), 0);
	chip_fill(RECORD_WINDOW + 4);
	/* One page of a recording among something else is not a recording's block either */
	chip_fill(RECORD_WINDOW + 5);
	CHECK_EQ(sim_nand_renew(nand, RECORD_WINDOW + 5), 0);
	CHECK_EQ(append(1, 1, 1), 1);
	CHECK_EQ(record_hw_read(RECORD_WINDOW, 0, &s_page), 1);
	CHECK_EQ(nand_write(nand, RECORD_WINDOW + 5, 0, &s_page, NULL, 0), 0);
	memset(&s_page, 0x55, sizeof(s_page));
	CHECK_EQ(nand_write(nand, RECORD_WINDOW + 5, 1, &s_page, NULL, 0), 0);
	CHECK_EQ(sim_nand_renew(nand, RECORD_WINDOW), 0);

	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.count[WINDOW_BAD], 1);
	CHECK_EQ(s_window.count[WINDOW_OTHER], 2);
	before = stats();
	/* The recording there is not gone on with: its block has something else */
	CHECK_EQ(s_window.block, 6);
	CHECK_EQ(sim_nand_renew(nand, RECORD_WINDOW + 5), 0);
	chip_fill(RECORD_WINDOW + 5);
	before = stats();
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(append(1, 192, 1), 192);
	CHECK_EQ(s_window.errors, 1);
	ARRAY_FOR_EACH(blocks, i) {
		for (uint32_t page = 0; page < 64; page++, n++)
			CHECK(page_there(RECORD_WINDOW + blocks[i], page, n));
	}
	after = stats();
	/* Neither marked nor swapped */
	CHECK_EQ(after.marked, before.marked);
	CHECK_EQ(nand_is_bad(nand, RECORD_WINDOW + 2), 0);
	CHECK_EQ(record_hw_check(&s_chip), RECORD_FINE);

	/* A block that fails in the middle: the same page goes to the next */
	CHECK_EQ(append(193, 203, 1), 11);
	CHECK_EQ(sim_nand_wear_out(nand, RECORD_WINDOW + 7), 0);
	CHECK_EQ(append(204, 210, 1), 7);
	CHECK(page_there(RECORD_WINDOW + 7, 10, 203));
	CHECK(page_there(RECORD_WINDOW + 8, 0, 204));
	CHECK_EQ(s_window.errors, 2);
	/* The third is the last */
	CHECK_EQ(sim_nand_wear_out(nand, RECORD_WINDOW + 8), 0);
	CHECK_EQ(window_append(&s_window, page_make(211), 1, 0), -EIO);

	/* Only the recording goes. The worn blocks have pages that do not go away. */
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(window_erase(&s_window), -EIO);
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.count[WINDOW_OURS], 2);
	CHECK_EQ(s_window.count[WINDOW_OTHER], 2);
	CHECK_EQ(record_hw_read(RECORD_WINDOW + 4, 63, &s_page), 1);
	renew();
}

static void test_full(void)
{
	const uint32_t all = RECORD_BLOCKS * RECORD_BLOCK_PAGES;
	struct sim_nand_stats before = stats(), after;

	CHECK_EQ(append(1, all - 1, 1), all - 1);
	CHECK(!(s_window.flags & RECORD_FULL));
	CHECK_EQ(window_free(&s_window), 1);
	CHECK_EQ(append(all, all, 1), 1);
	CHECK(s_window.flags & RECORD_FULL);
	CHECK_EQ(window_free(&s_window), 0);
	CHECK_EQ(window_append(&s_window, page_make(all + 1), 1, 0), -ENOSPC);
	after = stats();
	CHECK_EQ(after.writes - before.writes, all);
	CHECK_EQ(after.erases - before.erases, RECORD_BLOCKS);
	/* After a start too, and nothing is written over */
	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.pages, all);
	CHECK_EQ(window_free(&s_window), 0);
	CHECK_EQ(window_append(&s_window, page_make(all + 1), 2, 0), -ENOSPC);
	CHECK(page_there(RECORD_WINDOW, 0, 1));
	CHECK(page_there(RECORD_WINDOW + RECORD_BLOCKS - 1, 63, all));
	CHECK_EQ(window_erase(&s_window), RECORD_BLOCKS);
	CHECK(window_is_blank());
	CHECK_EQ(stats().broken_rules, 0);
}
#endif

static void part(const char *name, void (*fn)(void))
{
	run(name, fn);
	CHECK_EQ(outside(), s_outside);
}

void test_window(void)
{
	chip_make();
	s_outside = outside();
	part("protection", test_protection);
#ifdef TEST_REFUSED
	part("refused", test_refused);
#else
	part("check", test_check);
#ifdef CONFIG_JANUS_RECORD_TRIAL
	part("trial", test_trial);
#endif
#ifdef CONFIG_JANUS_RECORD_DAY
	part("append", test_append);
	part("bad blocks", test_bad_blocks);
	part("full", test_full);
#endif
	run("unformatted", test_unformatted);
#endif
}
