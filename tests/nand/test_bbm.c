// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * sifli_bbm under the flash device (janus,nand-bbm): a block bad from the factory is swapped as
 * it makes its table, one that fails a write or an erase as it is used, or that is marked bad
 * from above, then; what the flash device has there stays, but for the block marked bad. The
 * chip is erased as the board starts (CONFIG_JANUS_NAND_SIM_ERASED_AT_BOOT), so that each run
 * starts from the same table: one run's swaps are kept on the chip otherwise, and sifli_bbm has
 * no more than its 1/32 of spare blocks.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/drivers/flash.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#define BLOCK (PAGES * PAGE)
/* nand.overlay's block bad from the factory inside the device, and the test's after it */
#define FACTORY	 910
#define WORN	 911
#define NO_ERASE 912
#define MARKED	 913
/* Two blocks whose erases fail on purpose, in the fail_erases test (testcase.yaml), and a third */
#define FAILS 914
/* A page none of the blocks before fills */
#define TAIL 10
/* The chip's spare blocks, its last 1/32 */
#define SPARES 992

static const struct device *s_nand, *s_flash;
/* The rules broken before these cases, on purpose (main.c) */
static uint32_t s_broken;
static uint8_t s_page[PAGE], s_back[PAGE];

static void pattern(uint8_t *p, uint32_t seed)
{
	for (uint32_t i = 0; i < PAGE; i++)
		p[i] = (uint8_t)(i * 5 + seed * 11 + 3);
}

static off_t at(uint32_t block, uint32_t page)
{
	return (off_t)block * BLOCK + (off_t)page * PAGE;
}

/* Write pages [from, to) of the device's block with their own pattern */
static void fill(uint32_t block, uint32_t from, uint32_t to)
{
	for (uint32_t p = from; p < to; p++) {
		pattern(s_page, block * PAGES + p);
		CHECK_EQ(flash_write(s_flash, at(block, p), s_page, PAGE), 0);
	}
}

/* Whether pages [0, to) of the device's block read back as fill() wrote them */
static void check_filled(uint32_t block, uint32_t to)
{
	for (uint32_t p = 0; p < to; p++) {
		pattern(s_page, block * PAGES + p);
		CHECK_EQ(flash_read(s_flash, at(block, p), s_back, PAGE), 0);
		CHECK(!memcmp(s_back, s_page, PAGE));
	}
}

/* The spare block holding page p of the device's block as fill() wrote it; 0 if none does */
static uint32_t swapped_to(uint32_t block, uint32_t p)
{
	const struct nand_info *ni = nand_info(s_nand);

	pattern(s_page, block * PAGES + p);
	for (uint32_t b = SPARES; b < ni->blocks; b++) {
		if (nand_read(s_nand, b, p, 0, s_back, PAGE, NULL, 0) >= 0 &&
		    !memcmp(s_back, s_page, PAGE))
			return b;
	}
	return 0;
}

static bool erased(uint32_t block, uint32_t p)
{
	if (flash_read(s_flash, at(block, p), s_back, PAGE) != 0)
		return false;
	for (size_t i = 0; i < PAGE; i++) {
		if (s_back[i] != 0xff)
			return false;
	}
	return true;
}

static void status_good(uint32_t block)
{
	off_t off = at(block, 0);
	enum flash_block_status st = FLASH_BLOCK_BAD;

	CHECK_EQ(flash_ex_op(s_flash, FLASH_EX_OP_IS_BAD_BLOCK, (uintptr_t)&off, &st), 0);
	CHECK_EQ(st, FLASH_BLOCK_GOOD);
}

/* Bad from the factory: swapped as the table was made, a block like any other above */
static void test_factory(void)
{
	CHECK_EQ(nand_is_bad(s_nand, FACTORY), 1);
	status_good(FACTORY);
	CHECK(erased(FACTORY, 0));
	fill(FACTORY, 0, 2);
	check_filled(FACTORY, 2);
	CHECK(swapped_to(FACTORY, 1) != 0);
}

/*
 * Worn out as it is used: the write that fails swaps it, the pages before it copied over, and so
 * again when the block swapped in wears out in turn
 */
static void test_worn(void)
{
	uint32_t to;

	CHECK_EQ(flash_erase(s_flash, at(WORN, 0), BLOCK), 0);
	fill(WORN, 0, 5);
	CHECK_EQ(sim_nand_wear_out(s_nand, WORN), 0);
	fill(WORN, 5, 6);
	check_filled(WORN, 6);
	status_good(WORN);
	to = swapped_to(WORN, 5);
	CHECK(to != 0);
	if (to == 0)
		return;
	CHECK_EQ(sim_nand_wear_out(s_nand, to), 0);
	fill(WORN, 6, 8);
	check_filled(WORN, 8);
	CHECK(swapped_to(WORN, 7) != 0 && swapped_to(WORN, 7) != to);
	/* The block given up is marked bad, so as never to be swapped in again */
	CHECK_EQ(nand_is_bad(s_nand, to), 1);
}

/* An erase that fails swaps the block in its place, erased */
static void test_no_erase(void)
{
	CHECK_EQ(sim_nand_wear_out(s_nand, NO_ERASE), 0);
	CHECK_EQ(flash_erase(s_flash, at(NO_ERASE, 0), BLOCK), 0);
	CHECK(erased(NO_ERASE, 0));
	fill(NO_ERASE, 0, 3);
	check_filled(NO_ERASE, 3);
}

/*
 * Marked bad from above, as a file system that gives a block up does: swapped for an erased one,
 * what it held gone, and good from then on; block 0, the ftab's, never swapped, is not marked
 */
static void test_marked(void)
{
	off_t off = at(MARKED, 0);
	off_t zero = 0;

	CHECK_EQ(flash_erase(s_flash, off, BLOCK), 0);
	fill(MARKED, 0, 2);
	CHECK_EQ(flash_ex_op(s_flash, FLASH_EX_OP_MARK_BAD_BLOCK, (uintptr_t)&off, NULL), 0);
	CHECK_EQ(nand_is_bad(s_nand, MARKED), 1);
	status_good(MARKED);
	CHECK(erased(MARKED, 0));
	CHECK(erased(MARKED, 1));
	fill(MARKED, 0, 1);
	check_filled(MARKED, 1);
	CHECK_EQ(flash_ex_op(s_flash, FLASH_EX_OP_MARK_BAD_BLOCK, (uintptr_t)&zero, NULL), -EINVAL);
	status_good(0);
}

/*
 * The head of sifli_bbm's table in RAM, as sifli_bbm.h's Sifli_NandBBM has it, which the flash
 * device keeps to itself
 */
struct bbm_head {
	uint32_t magic;
	uint32_t version : 31;
	uint32_t index : 1;
	uint16_t bad;
};

void *bbm_get_context(uint8_t idx);

static uint32_t table_version(void)
{
	return ((const struct bbm_head *)bbm_get_context(0))->version;
}

/*
 * CONFIG_FLASH_NAND_BBM_TEST_FAIL_ERASES: an erase of each of its blocks fails as a worn-out
 * one's, and the block is swapped, the table a version on, the block itself left as it was, not
 * erased nor marked bad; erased again, the spare block is, no other swapped in. A block not in
 * it is erased in place. Without it, all are.
 */
static void test_fail_erases(void)
{
	bool on = strcmp(CONFIG_FLASH_NAND_BBM_TEST_FAIL_ERASES, "") != 0;
	uint32_t version, spare;

	for (uint32_t b = FAILS; b < FAILS + 3; b++) {
		/* The third is not in the list */
		bool fails = on && b < FAILS + 2;

		/* What the block holds before, written to the chip directly */
		CHECK_EQ(nand_erase(s_nand, b), 0);
		pattern(s_page, 7000 + b);
		CHECK_EQ(nand_write(s_nand, b, 0, s_page, NULL, 0), 0);

		/*
		 * Pages up to TAIL written: the blocks swapped before hold none so far in, whose
		 * pattern might be this one's
		 */
		version = table_version();
		CHECK_EQ(flash_erase(s_flash, at(b, 0), BLOCK), 0);
		CHECK_EQ(table_version(), version + fails);
		CHECK(erased(b, 0));
		fill(b, 0, TAIL + 1);
		check_filled(b, TAIL + 1);
		spare = swapped_to(b, TAIL);
		CHECK_EQ(spare != 0, fails);
		CHECK_EQ(nand_is_bad(s_nand, b), 0);
		CHECK(nand_read(s_nand, b, 0, 0, s_back, PAGE, NULL, 0) >= 0);
		pattern(s_page, fails ? 7000 + b : b * PAGES);
		CHECK(!memcmp(s_back, s_page, PAGE));

		/* Erased again: in place, or where it was swapped to */
		CHECK_EQ(flash_erase(s_flash, at(b, 0), BLOCK), 0);
		CHECK_EQ(table_version(), version + fails);
		CHECK(erased(b, 0) && erased(b, TAIL));
		fill(b, 0, TAIL + 1);
		check_filled(b, TAIL + 1);
		CHECK_EQ(swapped_to(b, TAIL), spare);
		if (spare != 0)
			CHECK_EQ(nand_is_bad(s_nand, spare), 0);
	}
}

/* A swapped block's page the ECC cannot correct: -EFAULT, never the data as if it were right */
static void test_swapped_flip(void)
{
	uint32_t to = swapped_to(WORN, 2);

	CHECK(to != 0);
	if (to == 0)
		return;
	CHECK_EQ(sim_nand_flip(s_nand, to, 2, 0, 3), 0);
	check_filled(WORN, 3);
	CHECK_EQ(sim_nand_flip(s_nand, to, 2, 1, 12), 0);
	CHECK_EQ(flash_read(s_flash, at(WORN, 2), s_back, PAGE), -EFAULT);
}

/* All of it within NAND's rules: no page written twice, none before one written after it */
static void test_rules(void)
{
	struct sim_nand_stats st;

	CHECK_EQ(sim_nand_stats(s_nand, &st), 0);
	CHECK_EQ(st.broken_rules, s_broken);
}

void test_bbm(const struct device *nand, const struct device *flash)
{
	struct sim_nand_stats st;

	s_nand = nand;
	s_flash = flash;
	sim_nand_stats(s_nand, &st);
	s_broken = st.broken_rules;
	run("bbm: bad from the factory", test_factory);
	run("bbm: worn out", test_worn);
	run("bbm: erase fails", test_no_erase);
	run("bbm: marked bad", test_marked);
	run("bbm: swapped page read wrong", test_swapped_flip);
	/* Last: its blocks' patterns are some of those the cases before look for in spare blocks */
	run("bbm: erases failed for a test", test_fail_erases);
	run("bbm: NAND's rules", test_rules);
}
