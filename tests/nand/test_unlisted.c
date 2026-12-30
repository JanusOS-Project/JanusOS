// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The fake NAND playing a chip the watch's driver does not know (sim_nand_play()), as that driver
 * drives one: only read, but for the one block that is unlocked, by the device and by the early
 * operations each for itself; and one whose blocks are not the board's, or that does not tell its
 * size, which the early operations do not drive at all.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_early.h"
#include "janus/drivers/sim_nand.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

/* The test's blocks, inside /user, which nothing mounts here, apart from the other files' */
#define U0 704
#define U1 705
/* nand.overlay's blocks the fake NAND may not change */
#define PROTECTED 980

static uint8_t s_page[PAGE], s_got[PAGE];

static uint32_t changes(const struct device *nand)
{
	struct sim_nand_stats st;

	CHECK_EQ(sim_nand_stats(nand, &st), 0);
	return st.writes + st.erases;
}

/* By the device: no block but the one unlocked, nor that one once locked again */
static void device(const struct device *nand)
{
	uint32_t before = changes(nand);

	CHECK(nand_info(nand)->read_only);
	CHECK_EQ(nand_info(nand)->blocks, SIM_NAND_BLOCKS);
	CHECK(!nand_may_change(nand, U0));
	CHECK_EQ(nand_erase(nand, U0), -EACCES);
	CHECK_EQ(nand_write(nand, U0, 0, s_page, NULL, 0), -EACCES);
	CHECK_EQ(nand_mark_bad(nand, U0), -EACCES);
	CHECK_EQ(nand_unlock(nand, PROTECTED), -EACCES);
	CHECK_EQ(nand_unlock(nand, SIM_NAND_BLOCKS), -EINVAL);
	CHECK_EQ(nand_erase(nand, PROTECTED), -EACCES);
	CHECK_EQ(changes(nand), before);

	CHECK_EQ(nand_unlock(nand, U0), 0);
	CHECK(nand_may_change(nand, U0));
	/* The early operations have a block of their own */
	CHECK_EQ(nand_early_erase(U0), -EACCES);
	CHECK_EQ(nand_erase(nand, U0), 0);
	CHECK_EQ(nand_write(nand, U0, 0, s_page, NULL, 0), 0);
	CHECK_EQ(nand_read(nand, U0, 0, 0, s_got, PAGE, NULL, 0), 0);
	CHECK(memcmp(s_got, s_page, PAGE) == 0);
	CHECK_EQ(nand_erase(nand, U1), -EACCES);
	CHECK_EQ(nand_unlock(nand, NAND_LOCKED), 0);
	CHECK_EQ(nand_erase(nand, U0), -EACCES);
	CHECK_EQ(changes(nand), before + 2);
}

/* By the early operations, the same */
static void early(const struct device *nand)
{
	struct nand_early_geometry g = { 0 };
	uint32_t before = changes(nand);

	CHECK_EQ(nand_early_geometry(&g), 0);
	CHECK(g.read_only);
	CHECK_EQ(g.blocks, SIM_NAND_BLOCKS);
	CHECK_EQ(nand_early_erase(U0), -EACCES);
	CHECK_EQ(nand_early_write(U0 * PAGES + 1, s_page, PAGE), -EACCES);
	CHECK_EQ(nand_early_unlock(PROTECTED), -EACCES);
	CHECK_EQ(nand_early_unlock(SIM_NAND_BLOCKS), -EINVAL);
	CHECK_EQ(nand_early_erase(PROTECTED), -EACCES);
	CHECK_EQ(changes(nand), before);

	CHECK_EQ(nand_early_unlock(U0), 0);
	CHECK_EQ(nand_erase(nand, U0), -EACCES);
	CHECK_EQ(nand_early_erase(U0), 0);
	CHECK_EQ(nand_early_write(U0 * PAGES, s_page, PAGE), 0);
	CHECK_EQ(nand_early_read(U0 * PAGES, s_got, PAGE), 0);
	CHECK(memcmp(s_got, s_page, PAGE) == 0);
	CHECK_EQ(nand_early_erase(U1), -EACCES);
	CHECK_EQ(nand_early_write(U1 * PAGES, s_page, PAGE), -EACCES);
	CHECK_EQ(nand_early_unlock(NAND_LOCKED), 0);
	CHECK_EQ(nand_early_erase(U0), -EACCES);
	CHECK_EQ(changes(nand), before + 2);
}

/* No early operation at all, and nothing changed by any */
static void not_driven(const struct device *nand)
{
	struct nand_early_geometry g;
	uint32_t before = changes(nand);

	CHECK_EQ(nand_early_geometry(&g), -ENODEV);
	CHECK_EQ(nand_early_unlock(U0), -ENODEV);
	CHECK_EQ(nand_early_erase(U0), -ENODEV);
	CHECK_EQ(nand_early_write(U0 * PAGES, s_page, PAGE), -ENODEV);
	CHECK_EQ(nand_early_read(U0 * PAGES, s_got, PAGE), -ENODEV);
	CHECK_EQ(changes(nand), before);
}

void test_unlisted(const struct device *nand)
{
	for (uint32_t i = 0; i < PAGE; i++)
		s_page[i] = (uint8_t)(i * 3 + 5);
	/* A chip its driver knows has nothing to unlock */
	CHECK_EQ(nand_unlock(nand, U0), -EINVAL);
	CHECK_EQ(nand_early_unlock(U0), -EINVAL);

	CHECK_EQ(sim_nand_play(nand, SIM_NAND_CHIP_UNLISTED), 0);
	device(nand);
	early(nand);

	/* Two of the board's blocks to one of the chip's: the same pages, counted by it */
	CHECK_EQ(sim_nand_play(nand, SIM_NAND_CHIP_UNLISTED_LARGE), 0);
	CHECK_EQ(nand_info(nand)->blocks, SIM_NAND_BLOCKS / 2);
	CHECK_EQ(nand_info(nand)->pages_per_block, 2 * PAGES);
	CHECK_EQ(nand_read(nand, U0 / 2, U0 % 2 * PAGES, 0, s_got, PAGE, NULL, 0), 0);
	CHECK(memcmp(s_got, s_page, PAGE) == 0);
	CHECK_EQ(nand_erase(nand, U0 / 2), -EACCES);
	CHECK_EQ(nand_unlock(nand, PROTECTED / 2), -EACCES);
	not_driven(nand);

	CHECK_EQ(sim_nand_play(nand, SIM_NAND_CHIP_NO_SIZE), 0);
	not_driven(nand);

	CHECK_EQ(sim_nand_play(nand, SIM_NAND_CHIP_KNOWN), 0);
	CHECK(!nand_info(nand)->read_only);
	CHECK_EQ(nand_erase(nand, U0), 0);
	CHECK_EQ(nand_early_erase(U0), 0);
}
