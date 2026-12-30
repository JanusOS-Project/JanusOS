// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder of movement and touches (docs/architecture/motion-recording.md): its packing, its
 * window of the flash on the fake NAND, and the service with its command. testcase.yaml has a
 * variant for each of its builds, and for a chip it must leave alone.
 */
#include "harness.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/fs/littlefs.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>

#include <stdlib.h>
#include <string.h>

#define USER	   DT_NODELABEL(user_partition)
#define USER_BLOCK (DT_REG_ADDR(USER) / (RECORD_BLOCK_PAGES * RECORD_PAGE))

int test_failures;
struct record_page s_page;
const struct device *const nand = DEVICE_DT_GET(DT_NODELABEL(nand));

/* As main/fstab.dtsi has /user in a normal image */
FS_LITTLEFS_DECLARE_CUSTOM_CONFIG(s_user, 4, 2048, 2048, 2048, 32);
static struct fs_mount_t s_mount = {
	.type = FS_LITTLEFS,
	.fs_data = &s_user,
	.storage_dev = (void *)PARTITION_ID(user_partition),
	.mnt_point = "/old",
};

void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s: %s\n", name, test_failures == before ? "ok" : "FAILED");
}

static void write_file(const char *path, size_t size)
{
	struct fs_file_t file;

	fs_file_t_init(&file);
	CHECK_EQ(fs_open(&file, path, FS_O_CREATE | FS_O_WRITE), 0);
	memset(&s_page, 'x', sizeof(s_page));
	for (size_t n = 0; n < size; n += sizeof(s_page))
		CHECK_EQ(fs_write(&file, &s_page, sizeof(s_page)), sizeof(s_page));
	CHECK_EQ(fs_close(&file), 0);
}

void chip_fill(uint32_t block)
{
	sim_nand_open(nand, true);
	CHECK_EQ(sim_nand_renew(nand, block), 0);
	for (uint32_t page = 0; page < RECORD_BLOCK_PAGES; page++) {
		memset(&s_page, (int)(block + page), sizeof(s_page));
		CHECK_EQ(nand_write(nand, block, page, &s_page, NULL, 0), 0);
	}
	sim_nand_open(nand, false);
}

void chip_unformat(void)
{
	sim_nand_open(nand, true);
	CHECK_EQ(sim_nand_renew(nand, USER_BLOCK), 0);
	CHECK_EQ(sim_nand_renew(nand, USER_BLOCK + 1), 0);
	sim_nand_open(nand, false);
}

void chip_make(void)
{
	sim_nand_open(nand, true);
	for (uint32_t block = 0; block < nand_info(nand)->blocks; block++)
		CHECK_EQ(sim_nand_renew(nand, block), 0);
	CHECK_EQ(fs_mkfs(FS_LITTLEFS, (uintptr_t)PARTITION_ID(user_partition), &s_user, 0), 0);
	CHECK_EQ(fs_mount(&s_mount), 0);
	CHECK_EQ(fs_mkdir("/old/settings"), 0);
	write_file("/old/settings/run", 6000);
	write_file("/old/diary", 300000);
	CHECK_EQ(fs_unmount(&s_mount), 0);
	chip_fill(0);
	chip_fill(RECORD_WINDOW - 1);
	chip_fill(RECORD_WINDOW + RECORD_BLOCKS);
	chip_fill(nand_info(nand)->blocks - 1);
}

uint32_t outside(void)
{
	uint8_t spare[128];
	uint32_t crc = 0;

	for (uint32_t block = 0; block < nand_info(nand)->blocks; block++) {
		if (block >= RECORD_WINDOW && block < RECORD_WINDOW + RECORD_BLOCKS)
			continue;
		for (uint32_t page = 0; page < RECORD_BLOCK_PAGES; page++) {
			int rc = nand_read(nand, block, page, 0, &s_page, sizeof(s_page), spare,
					   sizeof(spare));

			crc = crc32_ieee_update(crc, (const uint8_t *)&rc, sizeof(rc));
			crc = crc32_ieee_update(crc, (const uint8_t *)&s_page, sizeof(s_page));
			crc = crc32_ieee_update(crc, spare, sizeof(spare));
		}
	}
	return crc;
}

bool window_is_blank(void)
{
	for (uint32_t block = 0; block < RECORD_BLOCKS; block++) {
		for (uint32_t page = 0; page < RECORD_BLOCK_PAGES; page++) {
			if (record_hw_read(RECORD_WINDOW + block, page, &s_page) != 0)
				return false;
		}
	}
	return true;
}

struct record_page *page_make(uint32_t n)
{
	static struct record_page page;

	page = (struct record_page){
		.magic = RECORD_MAGIC,
		.version = RECORD_VERSION,
		.used = (uint16_t)(n % sizeof(page.body)),
		.ms = n * 1000,
	};
	for (size_t i = 0; i < sizeof(page.body); i++)
		page.body[i] = (uint8_t)(n * 7 + i * 13 + (i >> 8));
	return &page;
}

bool page_there(uint32_t block, uint32_t page, uint32_t n)
{
	const struct record_page *want = page_make(n);

	return record_hw_read(block, page, &s_page) == 1 && s_page.number == n &&
	       s_page.ms == want->ms && !memcmp(s_page.body, want->body, sizeof(want->body));
}

FUNC_NORETURN void finish(void)
{
	printf("%d failure(s)\n", test_failures);
	exit(test_failures != 0);
}

#ifndef TEST_CUT
int main(void)
{
#if defined(CONFIG_JANUS_RECORD_DAY) && !defined(TEST_REFUSED)
	/* The last comes back here after each restart it is about, and is the one to finish */
	if (service_begins()) {
		test_pack();
		test_window();
	}
	test_service();
#else
	test_window();
#endif
	finish();
}
#endif
