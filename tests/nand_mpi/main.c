// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch's NAND driver and its early operations (drivers/nand/nand_sf32lb_mpi.c,
 * nand_sf32lb_early.c), the sources themselves, over a fake MPI2 with a fake chip on it
 * (fake_mpi.h): a chip of hal_sifli's table, driven register access by register access as it was
 * when watches first ran it; one not in the table, read on one line, and changed only in the block
 * unlocked; and each way such a chip leaves a doubt, after which nothing of it is changed.
 */
#include "fake_mpi.h"
#include "under_test.h"

#include "check.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_early.h"

#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define PAGE  2048U
#define PAGES 64U
/* The backup table's block, the one JBM's way back changes, and nand_mpi.overlay's protected */
#define BACKUP	   1U
#define MAIN	   0U
#define PROTECTED  1022U
#define PROTECT_UP 0x38U
#define MODE_UP	   0x11U

int test_failures;

/* The Pro Max's HSESYHDSW1G, which gives its ID the last way it is asked; its registers as the
 * chip powers up, all blocks protected */
static const struct fake_chip s_watch = {
	.id = { 0x3c, 0xd1, 0xd1 },
	.id_after_address = true,
	.page_size = PAGE,
	.pages_per_block = PAGES,
	.blocks = 1024,
	.protect = PROTECT_UP,
	.mode = MODE_UP,
	.quad = true,
};
/* The same chip of a maker no table has, read on one line only */
static const struct fake_chip s_unlisted = {
	.id = { 0x12, 0x34, 0x56 },
	.page_size = PAGE,
	.pages_per_block = PAGES,
	.blocks = 1024,
	.protect = PROTECT_UP,
	.mode = MODE_UP,
};

static uint8_t s_data[PAGE], s_got[PAGE + 128];

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s: %s\n", name, test_failures == before ? "ok" : "FAILED");
}

static void fill(uint32_t seed)
{
	for (uint32_t i = 0; i < PAGE; i++)
		s_data[i] = (uint8_t)(i * 7 + seed * 13 + 1);
}

/* Nothing of the chip was asked to change, not even to be turned down by it */
static void check_untouched(void)
{
	CHECK_EQ(fake_log()->erases, 0);
	CHECK_EQ(fake_log()->programs, 0);
	CHECK_EQ(fake_log()->unknown, 0);
	CHECK_EQ(fake_log()->otp_wrong, 0);
	CHECK(fake_window_kept());
}

#ifndef CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN
/*
 * What a chip of the table sees, one register access after the other: the CRC of them all. These
 * are what the sources did before they drove a chip not in the table: a change here is one of what
 * every watch's chip sees, and is to be tried on the watches first.
 */
static void check_trace(const char *what, uint32_t accesses, uint32_t trace)
{
	if (fake_log()->accesses != accesses || fake_log()->trace != trace)
		printf("  %s: %u accesses, 0x%08x\n", what, fake_log()->accesses,
		       fake_log()->trace);
	CHECK_EQ(fake_log()->accesses, accesses);
	CHECK_EQ(fake_log()->trace, trace);
	CHECK_EQ(fake_log()->unknown, 0);
	CHECK_EQ(fake_log()->refused, 0);
	/* Never asked for a parameter page */
	CHECK_EQ(fake_log()->otp_reads, 0);
}

static void test_early_listed(void)
{
	struct nand_early_geometry g = { 0 };

	fake_start(&s_watch);
	early_start();
	CHECK_EQ(nand_early_geometry(&g), 0);
	CHECK_EQ(g.page_size, PAGE);
	CHECK_EQ(g.pages_per_block, PAGES);
	CHECK_EQ(g.blocks, 1024);
	CHECK(!g.read_only);
	check_trace("found", 21, 0x22d4218f);

	/* As JBM's way back: the block erased, pages written, read back */
	fake_log_clear();
	fill(1);
	CHECK_EQ(nand_early_erase(BACKUP), 0);
	CHECK_EQ(nand_early_write(BACKUP * PAGES, s_data, PAGE), 0);
	CHECK_EQ(nand_early_write(BACKUP * PAGES + 6, s_data, 8), 0);
	CHECK_EQ(nand_early_read(BACKUP * PAGES, s_got, PAGE), 0);
	CHECK(memcmp(s_got, s_data, PAGE) == 0);
	CHECK_EQ(nand_early_read(BACKUP * PAGES + 6, s_got, PAGE), 0);
	CHECK(memcmp(s_got, s_data, 8) == 0);
	CHECK_EQ(s_got[8], 0xff);
	/* Any block but those protected */
	CHECK_EQ(nand_early_erase(500), 0);
	CHECK_EQ(fake_feature(0xa0), PROTECT_UP);
	CHECK(fake_window_kept());
	check_trace("changed", 2048, 0xca4a435e);

	fake_log_clear();
	CHECK_EQ(nand_early_erase(MAIN), -EACCES);
	CHECK_EQ(nand_early_write(MAIN, s_data, PAGE), -EACCES);
	CHECK_EQ(nand_early_erase(PROTECTED), -EACCES);
	/* Nothing to unlock */
	CHECK_EQ(nand_early_unlock(BACKUP), -EINVAL);
	CHECK_EQ(fake_log()->accesses, 0);
}

static void test_driver_listed(void)
{
	const struct device *dev;

	fake_start(&s_watch);
	CHECK_EQ(driver_start(&dev), 0);
	CHECK(!nand_info(dev)->read_only);
	check_trace("started", 105, 0x5fd6fb54);
	fake_log_clear();
	fill(2);
	CHECK_EQ(nand_erase(dev, 500), 0);
	CHECK_EQ(nand_write(dev, 500, 0, s_data, "\x01\x02", 2), 0);
	CHECK_EQ(nand_read(dev, 500, 0, 0, s_got, PAGE, NULL, 0), 0);
	CHECK(memcmp(s_got, s_data, PAGE) == 0);
	check_trace("changed", 1029, 0x49cb3d1e);
	fake_log_clear();
	CHECK_EQ(nand_erase(dev, MAIN), -EACCES);
	CHECK_EQ(nand_unlock(dev, BACKUP), -EINVAL);
	CHECK_EQ(fake_log()->accesses, 0);
}

/* A chip of the table whose blocks are not the board's: not driven early, and not asked */
static void test_early_listed_large(void)
{
	struct fake_chip c = s_watch;
	struct nand_early_geometry g;

	/* XCSP4AAPK, 4 Gbit, blocks of 128 pages */
	memcpy(c.id, ((const uint8_t[]){ 0x8c, 0xb1, 0x8c }), sizeof(c.id));
	c.pages_per_block = 128;
	c.blocks = 2048;
	fake_start(&c);
	early_start();
	CHECK_EQ(nand_early_geometry(&g), -ENODEV);
	CHECK_EQ(nand_early_erase(BACKUP), -ENODEV);
	CHECK_EQ(nand_early_unlock(BACKUP), -ENODEV);
	CHECK_EQ(fake_log()->otp_reads, 0);
	check_untouched();
}
#endif

/* The chip c, not in the table, driven early: all of it read, one block of it changed */
static void unlisted_early(const struct fake_chip *c)
{
	struct nand_early_geometry g = { 0 };

	fake_start(c);
	early_start();
	CHECK_EQ(nand_early_geometry(&g), 0);
	CHECK_EQ(g.page_size, PAGE);
	CHECK_EQ(g.pages_per_block, PAGES);
	CHECK_EQ(g.blocks, 1024);
	CHECK(g.read_only);
	/* Its parameter page read once, its mode as it was */
	CHECK_EQ(fake_log()->otp_reads, 1);
	CHECK_EQ(fake_feature(0xb0), MODE_UP);

	/* Nothing changed before a block is unlocked, nor any block that is protected ever */
	fill(3);
	for (uint32_t b = 0; b < g.blocks; b++)
		CHECK_EQ(nand_early_erase(b), -EACCES);
	CHECK_EQ(nand_early_write(BACKUP * PAGES, s_data, PAGE), -EACCES);
	CHECK_EQ(nand_early_unlock(MAIN), -EACCES);
	CHECK_EQ(nand_early_unlock(PROTECTED), -EACCES);
	CHECK_EQ(nand_early_unlock(1024), -EINVAL);
	CHECK_EQ(nand_early_erase(MAIN), -EACCES);
	check_untouched();

	CHECK_EQ(nand_early_unlock(BACKUP), 0);
	CHECK_EQ(nand_early_erase(BACKUP), 0);
	CHECK_EQ(nand_early_write(BACKUP * PAGES, s_data, PAGE), 0);
	CHECK_EQ(nand_early_read(BACKUP * PAGES, s_got, PAGE), 0);
	CHECK(memcmp(s_got, s_data, PAGE) == 0);
	for (uint32_t b = 0; b < g.blocks; b++) {
		if (b != BACKUP)
			CHECK_EQ(nand_early_erase(b), -EACCES);
	}
	CHECK_EQ(nand_early_write((BACKUP + 1) * PAGES, s_data, PAGE), -EACCES);
	CHECK_EQ(fake_log()->erases, 1);
	CHECK_EQ(fake_log()->programs, 1);
	CHECK_EQ(fake_log()->refused, 0);
	CHECK_EQ(fake_log()->block_min, BACKUP);
	CHECK_EQ(fake_log()->block_max, BACKUP);
	/* The chip's own protection cleared for each change and put back; its mode never touched */
	CHECK_EQ(fake_feature(0xa0), PROTECT_UP);
	CHECK_EQ(fake_feature(0xb0), MODE_UP);
	/* On one line, all of it */
	CHECK_EQ(fake_log()->quad, 0);
	CHECK_EQ(fake_log()->unknown, 0);
	CHECK(fake_window_kept());

	CHECK_EQ(nand_early_unlock(NAND_LOCKED), 0);
	CHECK_EQ(nand_early_erase(BACKUP), -EACCES);
	CHECK_EQ(nand_early_write(BACKUP * PAGES + 1, s_data, PAGE), -EACCES);
	CHECK_EQ(fake_log()->erases, 1);
	CHECK_EQ(fake_log()->programs, 1);
}

/* The chip c, not in the table, as the driver has it: by the same rule */
static void unlisted_driver(const struct fake_chip *c)
{
	const struct device *dev;

	fake_start(c);
	CHECK_EQ(driver_start(&dev), 0);
	CHECK(nand_info(dev)->read_only);
	CHECK_EQ(nand_info(dev)->blocks, 1024);
	CHECK_EQ(nand_info(dev)->pages_per_block, PAGES);
	CHECK_EQ(fake_log()->otp_reads, 1);
	CHECK_EQ(fake_feature(0xb0), MODE_UP);
	CHECK_EQ(nand_erase(dev, BACKUP), -EACCES);
	CHECK_EQ(nand_unlock(dev, MAIN), -EACCES);
	CHECK_EQ(fake_log()->erases, 0);
	CHECK_EQ(nand_unlock(dev, BACKUP), 0);
	fill(4);
	CHECK_EQ(nand_erase(dev, BACKUP), 0);
	CHECK_EQ(nand_write(dev, BACKUP, 0, s_data, NULL, 0), 0);
	CHECK_EQ(nand_read(dev, BACKUP, 0, 0, s_got, PAGE, NULL, 0), 0);
	CHECK(memcmp(s_got, s_data, PAGE) == 0);
	CHECK_EQ(nand_erase(dev, BACKUP + 1), -EACCES);
	CHECK_EQ(nand_unlock(dev, NAND_LOCKED), 0);
	CHECK_EQ(nand_erase(dev, BACKUP), -EACCES);
	CHECK_EQ(fake_log()->block_min, BACKUP);
	CHECK_EQ(fake_log()->block_max, BACKUP);
	CHECK_EQ(fake_feature(0xa0), PROTECT_UP);
	CHECK_EQ(fake_log()->quad, 0);
	CHECK_EQ(fake_log()->unknown, 0);
}

static void test_early_unlisted(void)
{
	unlisted_early(&s_unlisted);
}

static void test_driver_unlisted(void)
{
	unlisted_driver(&s_unlisted);
}

/* Changes that fail on the chip: said so, its protection put back all the same */
static void test_early_unlisted_fails(void)
{
	struct fake_chip c = s_unlisted;

	for (unsigned int n = 1; n <= 2; n++) {
		c.fail_change = n;
		fake_start(&c);
		early_start();
		CHECK_EQ(nand_early_unlock(BACKUP), 0);
		CHECK_EQ(nand_early_erase(BACKUP), n == 1 ? -EIO : 0);
		CHECK_EQ(nand_early_write(BACKUP * PAGES, s_data, PAGE), n == 2 ? -EIO : 0);
		CHECK_EQ(fake_feature(0xa0), PROTECT_UP);
		CHECK_EQ(fake_log()->block_min, BACKUP);
		CHECK_EQ(fake_log()->block_max, BACKUP);
	}
}

/*
 * The chip c not driven early: rc for every operation, asked to be unlocked or not, and nothing of
 * it changed; its OTP mode left, but where the chip cannot leave it
 */
static void not_driven(const char *what, const struct fake_chip *c, int rc)
{
	int before = test_failures;
	struct nand_early_geometry g;

	fake_start(c);
	early_start();
	CHECK_EQ(nand_early_geometry(&g), rc);
	CHECK_EQ(nand_early_unlock(BACKUP), rc);
	CHECK_EQ(nand_early_erase(BACKUP), rc);
	CHECK_EQ(nand_early_write(BACKUP * PAGES, s_data, PAGE), rc);
	CHECK_EQ(nand_early_read(BACKUP * PAGES, s_got, PAGE), rc);
	check_untouched();
	if (!c->otp_for_good)
		CHECK_EQ(fake_feature(0xb0) & 0x40, 0);
	if (test_failures != before)
		printf("  the chip: %s\n", what);
}

static void test_early_doubt(void)
{
	struct fake_chip c = s_unlisted;

	c.no_page = true;
	not_driven("no parameter page", &c, -ENODEV);
	c = s_unlisted;
	c.bad_crc = true;
	not_driven("no copy of its page that checks", &c, -ENODEV);
	c = s_unlisted;
	c.no_otp = true;
	not_driven("no OTP mode", &c, -ENODEV);
	/* Never its own page 1 taken for a parameter page: the page not even read */
	CHECK_EQ(fake_log()->otp_reads, 0);
	c = s_unlisted;
	c.otp_until_reset = true;
	not_driven("its mode register goes back by a reset only", &c, -ENODEV);
	c = s_unlisted;
	c.otp_for_good = true;
	not_driven("its OTP mode stays on", &c, -ENODEV);
	c = s_unlisted;
	c.busy_after_page = true;
	not_driven("busy for good after its page", &c, -ENODEV);
	c = s_unlisted;
	c.busy = true;
	not_driven("busy for good", &c, -ENODEV);
	c = s_unlisted;
	c.no_answer = true;
	not_driven("no command of MPI2's ends", &c, -EIO);

	/* Blocks twice the board's, or pages larger than MPI2's window, whatever the blocks */
	c = s_unlisted;
	c.pages_per_block = 128;
	c.blocks = 512;
	not_driven("blocks of 256 KB", &c, -ENODEV);
	c = s_unlisted;
	c.page_size = 4096;
	not_driven("blocks of 256 KB, pages of 4 KB", &c, -ENODEV);

	/* Winbond's W25M, two dies under one ID; and no chip at all */
	c = s_unlisted;
	memcpy(c.id, ((const uint8_t[]){ 0xef, 0xab, 0x21 }), sizeof(c.id));
	not_driven("a W25M", &c, -ENODEV);
	CHECK_EQ(fake_log()->otp_reads, 0);
	memset(c.id, 0x00, sizeof(c.id));
	not_driven("none, the bus low", &c, -ENODEV);
	CHECK_EQ(fake_log()->otp_reads, 0);
	memset(c.id, 0xff, sizeof(c.id));
	not_driven("none, the bus high", &c, -ENODEV);
	CHECK_EQ(fake_log()->otp_reads, 0);
}

/* The driver's own answers to the same doubts: no device, or one that changes nothing */
static void test_driver_doubt(void)
{
	struct fake_chip c = s_unlisted;
	const struct device *dev;

	c.bad_crc = true;
	fake_start(&c);
	CHECK_EQ(driver_start(&dev), -ENODEV);
	CHECK_EQ(fake_feature(0xb0), MODE_UP);
	c = s_unlisted;
	c.otp_until_reset = true;
	fake_start(&c);
	CHECK_EQ(driver_start(&dev), 0);
	CHECK(nand_info(dev)->read_only);
	CHECK_EQ(fake_feature(0xb0), MODE_UP);
	c = s_unlisted;
	c.otp_for_good = true;
	fake_start(&c);
	CHECK_EQ(driver_start(&dev), -EIO);
	c = s_unlisted;
	memcpy(c.id, ((const uint8_t[]){ 0xef, 0xab, 0x21 }), sizeof(c.id));
	fake_start(&c);
	CHECK_EQ(driver_start(&dev), -ENODEV);
	CHECK_EQ(fake_log()->otp_reads, 0);
	CHECK_EQ(fake_log()->erases + fake_log()->programs, 0);
}

#ifdef CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN
/* The watch's chip as one not in the table, both ways it is driven, for the test on a board */
static void test_not_known(void)
{
	struct fake_chip c = s_watch;

	c.id_after_address = false;
	unlisted_early(&c);
	unlisted_driver(&c);
}
#endif

int main(void)
{
#ifdef CONFIG_JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN
	run("the watch's chip not known", test_not_known);
#else
	run("early, in the table", test_early_listed);
	run("early, in the table, larger blocks", test_early_listed_large);
	run("driver, in the table", test_driver_listed);
#endif
	run("early, not in the table", test_early_unlisted);
	run("early, not in the table, failing", test_early_unlisted_fails);
	run("early, not in the table, in doubt", test_early_doubt);
	run("driver, not in the table", test_driver_unlisted);
	run("driver, not in the table, in doubt", test_driver_doubt);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
	return 0;
}
