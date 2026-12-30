// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_FLASH_NAND_BBM_MAKE_TABLE off: a chip on which sifli_bbm would make its table, the last
 * 1/32 erased for it, is left as it is, with no flash device over it. The chip is erased as the
 * board starts, and the device started again on each chip made up here; on the last one it finds a
 * table, and starts.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/drivers/flash.h>
#include <zephyr/init.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

/* sifli_bbm's spare blocks, the first four good ones of which it looks for its table in */
#define FIRST  992
#define SPARES 32
#define MAGIC  0x5366424d

/* What the first page of a spare block holds */
enum holds {
	NOTHING,
	/* Another's data */
	OTHER,
	/* Either copy of a table with no block swapped */
	COPY_1,
	COPY_2,
	/* Nothing, the block marked bad */
	BAD,
};

static const struct chip {
	const char *name;
	enum holds first[5];
	bool table;
} s_chips[] = {
	{ "other data", { OTHER, OTHER, OTHER, OTHER, OTHER }, false },
	{ "one copy", { COPY_1 }, false },
	{ "the other copy, twice", { COPY_2, NOTHING, COPY_2 }, false },
	{ "a copy past the blocks looked at", { COPY_1, OTHER, NOTHING, NOTHING, COPY_2 }, false },
	{ "a table past a bad block", { COPY_1, BAD, NOTHING, NOTHING, COPY_2 }, true },
};

static uint8_t s_page[PAGE], s_back[PAGE];

/* sifli_bbm.h's Sifli_NandBBM */
static void put_copy(uint8_t *p, bool second)
{
	memset(p, 0, 24 + 124 * 4);
	sys_put_le32(MAGIC, &p[0]);
	sys_put_le32((second ? BIT(31) : 0) | 1, &p[4]);
	sys_put_le16(SPARES - 4, &p[10]);
	sys_put_le16(FIRST + SPARES - 1, &p[12]);
	sys_put_le16(FIRST, &p[14]);
	sys_put_le32(crc32_ieee(&p[24], (SPARES - 4) * 4), &p[20]);
	sys_put_le32(crc32_ieee(p, 16), &p[16]);
}

static void fill(enum holds what, uint32_t block)
{
	memset(s_page, 0xff, PAGE);
	if (what == OTHER)
		memset(s_page, 0xa0 + block % 16, PAGE);
	else if (what == COPY_1 || what == COPY_2)
		put_copy(s_page, what == COPY_2);
}

static void test_chip(const struct device *nand, const struct device *flash, const struct chip *c)
{
	struct sim_nand_stats a, b;

	for (uint32_t i = 0; i < SPARES; i++) {
		enum holds what = i < ARRAY_SIZE(c->first) ? c->first[i] : OTHER;

		CHECK_EQ(sim_nand_renew(nand, FIRST + i), 0);
		if (what == BAD)
			CHECK_EQ(nand_mark_bad(nand, FIRST + i), 0);
		fill(what, i);
		if (what != BAD && what != NOTHING)
			CHECK_EQ(nand_write(nand, FIRST + i, 0, s_page, NULL, 0), 0);
	}
	sim_nand_stats(nand, &a);
	CHECK_EQ(flash->ops.init(flash), c->table ? 0 : -ENODEV);
	sim_nand_stats(nand, &b);
	CHECK_EQ(b.erases, a.erases);
	CHECK_EQ(b.writes, a.writes);
	CHECK_EQ(b.marked, a.marked);
	for (uint32_t i = 0; i < SPARES; i++) {
		enum holds what = i < ARRAY_SIZE(c->first) ? c->first[i] : OTHER;

		if (what == BAD)
			continue;
		fill(what, i);
		CHECK(nand_read(nand, FIRST + i, 0, 0, s_back, PAGE, NULL, 0) >= 0 &&
		      memcmp(s_back, s_page, PAGE) == 0);
	}
}

/* Before the flash device starts: test_early.c has written by then */
static struct sim_nand_stats s_boot;

static int before_flash(void)
{
	return sim_nand_stats(DEVICE_DT_GET(DT_NODELABEL(nand)), &s_boot);
}

BUILD_ASSERT(CONFIG_FLASH_NAND_BBM_INIT_PRIORITY > 59 && CONFIG_JANUS_NAND_SIM_INIT_PRIORITY < 59);
SYS_INIT(before_flash, POST_KERNEL, 59);

void test_no_table(const struct device *nand, const struct device *flash)
{
	struct sim_nand_stats st;

	/* As the board started, on the chip erased */
	CHECK(device_is_ready(nand));
	CHECK(!device_is_ready(flash));
	sim_nand_stats(nand, &st);
	CHECK_EQ(st.erases, s_boot.erases);
	CHECK_EQ(st.writes, s_boot.writes);
	for (size_t i = 0; i < ARRAY_SIZE(s_chips); i++) {
		int before = test_failures;

		test_chip(nand, flash, &s_chips[i]);
		printf("  %s: %s\n", s_chips[i].name, test_failures == before ? "ok" : "FAILED");
	}
	/* The flash device over the last */
	CHECK_EQ(flash_read(flash, 0, s_back, PAGE), 0);
}
