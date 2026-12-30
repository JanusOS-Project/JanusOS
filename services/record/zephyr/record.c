// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder's backend: the raw NAND, past the bad block layer, whose driver changes only the
 * blocks that protected-blocks leaves open (main/record*.overlay). The write path is built only
 * where the build is for writing.
 */
#ifdef CONFIG_JANUS_RECORD
#include "record/record_hw.h"

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_bbm.h"
#include "power/latency.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/fs/littlefs.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/policy.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/base64.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

/* The chip the window was chosen on, 1 Gbit. On another one its blocks are other blocks. */
#define CHIP_BLOCKS 1024U
#define SPARE_MAX   128U

#define USER	   DT_NODELABEL(user_partition)
#define USER_AT	   DT_REG_ADDR(USER)
#define USER_SIZE  DT_REG_SIZE(USER)
#define BLOCK_SIZE (RECORD_BLOCK_PAGES * RECORD_PAGE)

BUILD_ASSERT(USER_AT <= RECORD_WINDOW * BLOCK_SIZE &&
		     (RECORD_WINDOW + RECORD_BLOCKS) * BLOCK_SIZE <= USER_AT + USER_SIZE,
	     "the window is inside the user partition");
#if DT_NODE_EXISTS(DT_NODELABEL(user_fs))
BUILD_ASSERT(!DT_SAME_NODE(DT_PHANDLE(DT_NODELABEL(user_fs), partition), USER),
	     "the recorder needs a volatile /user: -DJANUS_RAM_IMAGE=ON");
#endif

static const struct device *const s_nand = DEVICE_DT_GET(DT_NODELABEL(nand));
static const struct device *const s_flash = DEVICE_DT_GET(DT_MTD_FROM_MAPPED_PARTITION(USER));

/* As main/fstab.dtsi has /user */
FS_LITTLEFS_DECLARE_CUSTOM_CONFIG(s_user, 4, 2048, 2048, 2048, 32);
static struct fs_mount_t s_mount = {
	.type = FS_LITTLEFS,
	.fs_data = &s_user,
	.storage_dev = (void *)PARTITION_ID(user_partition),
	.mnt_point = "/record",
	.flags = FS_MOUNT_FLAG_READ_ONLY | FS_MOUNT_FLAG_NO_FORMAT,
};

/* The driver may change exactly the blocks this build is for */
static bool may_change(uint32_t block)
{
#if defined(CONFIG_JANUS_RECORD_CHECK)
	ARG_UNUSED(block);
	return false;
#elif defined(CONFIG_JANUS_RECORD_TRIAL)
	return block == RECORD_WINDOW;
#else
	return block >= RECORD_WINDOW && block < RECORD_WINDOW + RECORD_BLOCKS;
#endif
}

static bool protection(struct record_chip *chip)
{
	bool right = true;

	for (uint32_t block = 0; block < chip->blocks; block++) {
		bool open = nand_may_change(s_nand, block);

		chip->open += open;
		right &= open == may_change(block);
	}
	return right;
}

static bool partition(struct record_chip *chip)
{
	const struct flash_area *area;

	if (flash_area_open(PARTITION_ID(user_partition), &area))
		return false;
	chip->user_at = (uint32_t)area->fa_off;
	chip->user_size = (uint32_t)area->fa_size;
	flash_area_close(area);
	return chip->user_at == USER_AT && chip->user_size == USER_SIZE;
}

static int see_block(void *user, lfs_block_t block)
{
	struct record_chip *chip = user;
	uint32_t at = USER_AT / BLOCK_SIZE + block;

	chip->used++;
	if (at >= RECORD_WINDOW && at < RECORD_WINDOW + RECORD_BLOCKS) {
		if (!chip->used_inside++ || at < chip->inside)
			chip->inside = at;
	}
	return 0;
}

/* The blocks of the partition's file system. No block is swapped, so they are the chip's own. */
static int walk(struct record_chip *chip)
{
	int rc = fs_mount(&s_mount), out;

	if (rc)
		return rc;
	rc = lfs_fs_traverse(&s_user.lfs, see_block, chip);
	out = fs_unmount(&s_mount);
	return rc < 0 ? -EIO : out;
}

static enum record_refusal check(struct record_chip *chip)
{
	const struct nand_info *info;

	*chip = (struct record_chip){ 0 };
	if (!device_is_ready(s_nand) || !device_is_ready(s_flash))
		return RECORD_CHIP;
	info = nand_info(s_nand);
	memcpy(chip->id, info->id, sizeof(chip->id));
	chip->blocks = info->blocks;
	chip->pages = info->pages_per_block;
	chip->page_size = info->page_size;
	chip->spare_size = info->spare_size;
	if (info->read_only || info->blocks != CHIP_BLOCKS ||
	    info->pages_per_block != RECORD_BLOCK_PAGES || info->page_size != RECORD_PAGE ||
	    info->spare_size > SPARE_MAX)
		return RECORD_CHIP;
	chip->swapped = nand_bbm_swapped(s_flash);
	if (chip->swapped)
		return RECORD_TABLE;
	if (!protection(chip))
		return RECORD_PROTECTION;
	if (!partition(chip))
		return RECORD_PARTITION;
	chip->mount = walk(chip);
	if (chip->mount)
		return RECORD_MOUNT;
	return chip->used_inside ? RECORD_USED : RECORD_FINE;
}

enum record_refusal record_hw_check(struct record_chip *chip)
{
	struct pm_policy_latency_request request;
	enum record_refusal refusal;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	refusal = check(chip);
	pm_policy_latency_request_remove(&request);
	return refusal;
}

int record_hw_bad(uint32_t block)
{
	return nand_is_bad(s_nand, block);
}

static bool erased(const uint8_t *data, size_t size)
{
	while (size && *data == 0xff) {
		data++;
		size--;
	}
	return !size;
}

int record_hw_read(uint32_t block, uint32_t page, struct record_page *to)
{
	uint8_t spare[SPARE_MAX];
	size_t spare_size = MIN(nand_info(s_nand)->spare_size, sizeof(spare));
	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = nand_read(s_nand, block, page, 0, to, sizeof(*to), spare, spare_size);
	pm_policy_latency_request_remove(&request);
	if (rc < 0)
		return rc;
	return !erased((const uint8_t *)to, sizeof(*to)) || !erased(spare, spare_size);
}

#ifdef CONFIG_JANUS_RECORD_WRITES
int record_hw_write(uint32_t block, uint32_t page, const struct record_page *from)
{
	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = nand_write(s_nand, block, page, from, NULL, 0);
	pm_policy_latency_request_remove(&request);
	return rc;
}

int record_hw_erase(uint32_t block)
{
	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = nand_erase(s_nand, block);
	pm_policy_latency_request_remove(&request);
	return rc;
}

uint32_t record_hw_us(void)
{
	return (uint32_t)k_ticks_to_us_floor64(k_uptime_ticks());
}
#endif

uint32_t record_hw_crc(uint32_t crc, const void *data, size_t size)
{
	return crc32_ieee_update(crc, data, size);
}

int record_hw_text(const uint8_t *data, size_t size, char *out, size_t room)
{
	size_t len;

	if (base64_encode((uint8_t *)out, room, &len, data, size))
		return -ENOSPC;
	return (int)len;
}
#endif
