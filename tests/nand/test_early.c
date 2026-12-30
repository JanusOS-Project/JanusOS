// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The fake NAND's early operations (janus/drivers/nand_early.h): a block erased and a page
 * written in PRE_KERNEL_1, before the device starts, which the device then reads; and after it,
 * the same chip as the device has it, its rules kept, a page written once between two erases.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_early.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/init.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

/*
 * The test's blocks, inside /user, which nothing mounts here, apart from main.c's: not among the
 * chip's spare ones, which sifli_bbm erases as it makes its table on a new chip
 */
#define E0 700
#define E1 701
/* nand.overlay's blocks the fake NAND may not change */
#define LOCKED 980

/* What PRE_KERNEL_1 did, for the test to look at once the device is up */
static int s_pre_geometry = 1, s_pre_erase = 1, s_pre_write = 1, s_pre_read = 1;
static struct nand_early_geometry s_pre_g;
static uint8_t s_pre_page[PAGE], s_got[PAGE], s_back[PAGE];

/* Page data that differs from 0xff and from seed to seed */
static void fill(uint8_t *p, uint32_t seed)
{
	for (uint32_t i = 0; i < PAGE; i++)
		p[i] = (uint8_t)(i * 11 + seed * 5 + 3);
}

/*
 * As JBM's way back does it, before the device and anything that may hang: block E0 erased, its
 * page 0 written and read back
 */
static int pre_kernel(void)
{
	s_pre_geometry = nand_early_geometry(&s_pre_g);
	s_pre_erase = nand_early_erase(E0);
	fill(s_pre_page, 1);
	s_pre_write = nand_early_write(E0 * PAGES, s_pre_page, PAGE);
	s_pre_read = nand_early_read(E0 * PAGES, s_got, PAGE);
	return 0;
}

SYS_INIT(pre_kernel, PRE_KERNEL_1, 0);

void test_early(const struct device *nand)
{
	const struct nand_info *ni = nand_info(nand);
	struct nand_early_geometry g;

	/* In PRE_KERNEL_1, and what the device read of it as it started */
	CHECK_EQ(s_pre_geometry, 0);
	CHECK_EQ(s_pre_g.page_size, ni->page_size);
	CHECK_EQ(s_pre_g.pages_per_block, ni->pages_per_block);
	CHECK_EQ(s_pre_g.blocks, ni->blocks);
	CHECK_EQ(s_pre_erase, 0);
	CHECK_EQ(s_pre_write, 0);
	CHECK_EQ(s_pre_read, 0);
	CHECK(memcmp(s_got, s_pre_page, PAGE) == 0);
	CHECK_EQ(nand_read(nand, E0, 0, 0, s_back, PAGE, NULL, 0), 0);
#ifdef CONFIG_JANUS_NAND_SIM_ERASED_AT_BOOT
	/* The device's start erased the chip after */
	memset(s_got, 0xff, PAGE);
#endif
	CHECK(memcmp(s_back, s_got, PAGE) == 0);

	/* After it, the same chip */
	CHECK_EQ(nand_early_geometry(&g), 0);
	CHECK_EQ(g.blocks, ni->blocks);
	CHECK_EQ(nand_early_erase(E1), 0);
	CHECK_EQ(nand_read(nand, E1, 3, 0, s_back, PAGE, NULL, 0), 0);
	CHECK_EQ(s_back[0], 0xff);
	fill(s_got, 2);
	CHECK_EQ(nand_early_write(E1 * PAGES + 3, s_got, PAGE / 2), 0);
	CHECK_EQ(nand_read(nand, E1, 3, 0, s_back, PAGE, NULL, 0), 0);
	CHECK(memcmp(s_back, s_got, PAGE / 2) == 0);
	CHECK_EQ(s_back[PAGE / 2], 0xff);
	CHECK_EQ(s_back[PAGE - 1], 0xff);
	memset(s_back, 0, PAGE);
	CHECK_EQ(nand_early_read(E1 * PAGES + 3, s_back, PAGE / 2), 0);
	CHECK(memcmp(s_back, s_got, PAGE / 2) == 0);
	/* Once between two erases, whichever writes it the second time; and in order in a block */
	CHECK_EQ(nand_early_write(E1 * PAGES + 3, s_got, PAGE), -EINVAL);
	CHECK_EQ(nand_write(nand, E1, 3, s_got, NULL, 0), -EINVAL);
	CHECK_EQ(nand_early_write(E1 * PAGES + 1, s_got, PAGE), -EINVAL);
	/* Erased by the device, written early again */
	CHECK_EQ(nand_erase(nand, E1), 0);
	CHECK_EQ(nand_early_write(E1 * PAGES + 3, s_got, PAGE), 0);
	CHECK_EQ(nand_early_erase(E1), 0);
	CHECK_EQ(nand_read(nand, E1, 3, 0, s_back, PAGE, NULL, 0), 0);
	CHECK_EQ(s_back[0], 0xff);

	/* The node's protected-blocks, as the device keeps them; past the chip */
	CHECK_EQ(nand_early_erase(LOCKED), -EACCES);
	CHECK_EQ(nand_early_write(LOCKED * PAGES, s_got, PAGE), -EACCES);
	CHECK_EQ(nand_early_erase(ni->blocks), -EINVAL);
	CHECK_EQ(nand_early_read(ni->blocks * PAGES, s_back, PAGE), -EINVAL);
	CHECK_EQ(nand_early_read(E1 * PAGES, s_back, PAGE + 1), -EINVAL);
}
