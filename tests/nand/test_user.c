// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * /user to the end of the flash device (janus,to-end): its flash area the device's bytes from
 * its offset on, as large as the devicetree has it on the watch's chip, larger on a larger one;
 * its last block, past the devicetree's size then, erased, written and read back through it, and
 * left erased; nothing past it.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand_file.h"

#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/storage/flash_map.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>

#define USER DT_NODELABEL(user_partition)

static uint8_t s_page[PAGE], s_back[PAGE];

void test_user(const struct device *nand, const struct device *flash)
{
	const struct flash_area *fa;
	uint64_t size = 0;
	off_t last;

	CHECK_EQ(flash_get_size(flash, &size), 0);
	CHECK_EQ(flash_area_open(PARTITION_ID(user_partition), &fa), 0);
	CHECK_EQ(fa->fa_off, DT_REG_ADDR(USER));
	CHECK_EQ(fa->fa_size, size - fa->fa_off);
	if (nand_info(nand)->blocks == SIM_NAND_BLOCKS)
		CHECK_EQ(fa->fa_size, DT_REG_SIZE(USER));
	else
		CHECK(fa->fa_size > DT_REG_SIZE(USER));
	last = (off_t)fa->fa_size - PAGES * PAGE;
	for (size_t i = 0; i < PAGE; i++)
		s_page[i] = (uint8_t)(i * 3 + 77);
	CHECK_EQ(flash_area_erase(fa, last, PAGES * PAGE), 0);
	CHECK_EQ(flash_area_write(fa, last, s_page, PAGE), 0);
	CHECK_EQ(flash_area_read(fa, last, s_back, PAGE), 0);
	CHECK(memcmp(s_back, s_page, PAGE) == 0);
	CHECK_EQ(flash_area_erase(fa, last, PAGES * PAGE), 0);
	CHECK_EQ(flash_area_read(fa, (off_t)fa->fa_size, s_back, PAGE), -EINVAL);
	flash_area_close(fa);
}
