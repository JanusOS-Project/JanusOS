// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power cut in the middle of each page written and each block erased as the recorder appends
 * to its window, and as it erases it. The fake NAND leaves the page torn and resets the board, so
 * what comes next is a real start on what is in the flash: every page whose write was over is there
 * as it was, none is written twice, and the recording goes on behind them.
 */
#include "harness.h"

#include "janus/drivers/sim_nand.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <stdlib.h>
#include <string.h>

#define MAGIC 0x10ccede2u
/* Cuts in the first write to the so many-th: over an erase from wherever a start begins */
#define STEPS 70

/* How far the test is. QEMU keeps the SRAM across the reset of a power cut. */
static __noinit struct {
	uint32_t magic;
	uint32_t step;
	bool erasing;
	/* The last page whose write was over */
	uint32_t n;
	uint32_t torn;
	uint32_t outside;
	int failures;
} st;

static struct window s_window;

/* Every page of the window, in order: how many that do not read */
static uint32_t check_pages(void)
{
	uint32_t n = 0, torn = 0;

	for (uint32_t block = 0; block < RECORD_BLOCKS; block++) {
		for (uint32_t page = 0; page < RECORD_BLOCK_PAGES; page++) {
			int rc = record_hw_read(RECORD_WINDOW + block, page, &s_page);

			torn += rc < 0;
			if (rc == 1)
				CHECK(page_there(RECORD_WINDOW + block, page, ++n));
		}
	}
	CHECK_EQ(n, st.n);
	return torn;
}

static void test_append(void)
{
	uint32_t session;

	CHECK_EQ(window_scan(&s_window), 0);
	CHECK_EQ(s_window.number, st.n);
	CHECK_EQ(s_window.pages, st.n);
	if (st.step % 10 == 0) {
		st.torn = check_pages();
		CHECK_EQ(outside(), st.outside);
	}
	session = s_window.session + 1;
	if (st.step < STEPS) {
		st.failures = test_failures;
		sim_nand_cut(nand, ++st.step, false);
		for (;;) {
			int rc = window_append(&s_window, page_make(st.n + 1), session, 0);

			CHECK_EQ(rc, 0);
			st.n += !rc;
		}
	}
	printf("%u cuts in an append: %u pages, %u torn, %u blocks\n", STEPS, (unsigned)st.n,
	       (unsigned)st.torn, (unsigned)s_window.count[WINDOW_OURS]);
	/* An erase that is cut leaves none */
	CHECK(st.torn > STEPS / 2 && st.torn <= STEPS);
	st.erasing = true;
	st.step = 0;
}

static void test_erase(void)
{
	uint32_t blocks;

	CHECK_EQ(window_scan(&s_window), 0);
	/* Whatever the cut left is known as a recording's */
	CHECK_EQ(s_window.count[WINDOW_OTHER], 0);
	blocks = s_window.count[WINDOW_OURS] + s_window.count[WINDOW_TORN];
	st.failures = test_failures;
	if (blocks > 1) {
		st.step++;
		sim_nand_cut(nand, 2, false);
	}
	CHECK_EQ(window_erase(&s_window), blocks);
	CHECK(window_is_blank());
	printf("%u cuts in an erase\n", (unsigned)st.step);
}

int main(void)
{
	if (st.magic != MAGIC) {
		memset(&st, 0, sizeof(st));
		chip_make();
		st.outside = outside();
		st.magic = MAGIC;
		st.failures = test_failures;
	}
	test_failures = st.failures;
	if (!st.erasing)
		test_append();
	test_erase();
	CHECK_EQ(outside(), st.outside);
	st.magic = 0;
	finish();
}
