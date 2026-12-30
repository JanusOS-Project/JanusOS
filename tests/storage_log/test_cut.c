// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power cut in the middle of each page written and each block erased as a block is appended to
 * a file, and as the log changes files. The simulator's NAND leaves the page torn and resets the
 * board, so what comes next is a real start on what is in the flash. There the log must have
 * every block whose append was over, a full file's worth of them at least, in order, and the one
 * that was cut either whole or not at all; and it goes on from there.
 */
#include "harness.h"

#include "janus/drivers/sim_nand.h"

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <string.h>

#define MAGIC	  0x10ccedabu
#define FILE_MAX  STO_LOG_FILE_MIN
#define SMALL	  1000
#define SMALL_ALL (BLOCK_HEAD + SMALL)
#define PER_FILE  ((FILE_MAX - FILE_HEAD) / SMALL_ALL)

/* How far the test is. QEMU keeps the SRAM across the reset of a power cut. */
static __noinit struct {
	uint32_t magic;
	/* Whether the log is to change files, and the write or erase to cut next, from 1 */
	uint32_t full;
	uint32_t step;
	/* The last block whose append was over, and whether the next one was cut */
	uint32_t n;
	uint32_t cut;
	uint32_t cuts, kept;
	int failures;
} st;

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));

/* How many blocks the file in use holds */
static int in_use(void)
{
	int which = file_newest("cut");

	return which < 0 ? 0 : (int)((file_size("cut", which) - FILE_HEAD) / SMALL_ALL);
}

static void check_after_cut(sto_log_t l)
{
	uint32_t first, last;
	int count = read_all(l, &first, &last);

	CHECK(count >= (int)MIN(st.n, PER_FILE));
	CHECK(last == st.n || last == st.n + 1);
	/* Both are right; which one it is depends on the step */
	st.kept += last == st.n + 1;
	st.n = last;
	st.cut = 0;
	st.cuts++;
}

static void test(void)
{
	sto_log_t l = sto_log_open("cut", FILE_MAX);
	struct sim_nand_stats nand;
	uint32_t first, last;

	test_failures = st.failures;
	CHECK(l != NULL);
	if (st.cut)
		check_after_cut(l);
	while (st.full < 2) {
		/* Three blocks in the file in use, or as many as it takes */
		while (in_use() != (st.full ? PER_FILE : 3)) {
			CHECK_EQ(append(l, BLOCK(st.n + 1, SMALL)), STO_OK);
			st.n++;
		}
		st.cut = 1;
		st.failures = test_failures;
		sim_nand_cut(s_nand, st.step++, false);
		CHECK_EQ(append(l, BLOCK(st.n + 1, SMALL)), STO_OK);
		/* Still here: it takes no more steps than were cut */
		sim_nand_cut(s_nand, 0, false);
		st.cut = 0;
		st.n++;
		CHECK(read_all(l, &first, &last) >= (int)MIN(st.n, PER_FILE));
		CHECK_EQ(last, st.n);
		printf("%s: cut in %u steps\n", st.full ? "change of files" : "append",
		       (unsigned int)st.step - 2);
		CHECK(st.step - 2 >= (st.full ? 4 : 3));
		st.full++;
		st.step = 1;
	}
	CHECK_EQ(sim_nand_stats(s_nand, &nand), 0);
	CHECK_EQ(nand.broken_rules, 0);
	printf("%u power cuts, the block there after %u of them\n", (unsigned int)st.cuts,
	       (unsigned int)st.kept);
	CHECK(st.kept < st.cuts);
	st.magic = 0;
}

int main(void)
{
	bool begin = st.magic != MAGIC;

	if (begin) {
		memset(&st, 0, sizeof(st));
		st.magic = MAGIC;
		st.step = 1;
	}
	return test_main(begin, false, test);
}
