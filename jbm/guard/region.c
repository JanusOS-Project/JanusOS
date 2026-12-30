// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's regions, on Zephyr's flash map, see region.h.
 */
#include "jbm/guard/region.h"

#include "boot/ftab.h"
#include "boot/layout.h"
#include "janus/drivers/nand_bbm.h"
#include "osal/osal.h"

#include <zephyr/devicetree.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* Each region's partition, or for the four slots, which are where the watch has them, its slot */
#define SLOT(slot) .is_slot = true, .id = (slot)
static const struct {
	const char *name;
	uint8_t id;
	bool is_slot;
} s_ids[REGION_COUNT] = {
	[REGION_FTAB] = { "ftab", PARTITION_ID(ftab_partition) },
	[REGION_FTAB_BACKUP] = { "ftab-backup", PARTITION_ID(ftab_backup_partition) },
	[REGION_CRASH] = { "crash", PARTITION_ID(crash_partition) },
	[REGION_LOG] = { "log", PARTITION_ID(log_partition) },
	[REGION_CODE_A] = { "code-a", SLOT(BOOT_TARGET_JANUS_A) },
	[REGION_CODE_B] = { "code-b", SLOT(BOOT_TARGET_JANUS_B) },
	[REGION_SYS] = { "sys", PARTITION_ID(sys_partition) },
	[REGION_JBM_A] = { "jbm-a", SLOT(BOOT_TARGET_JBM_A) },
	[REGION_JBM_B] = { "jbm-b", SLOT(BOOT_TARGET_JBM_B) },
	[REGION_DEVINFO] = { "device-info", PARTITION_ID(device_info_partition) },
	[REGION_USER] = { "user", PARTITION_ID(user_partition) },
};

#define FLASH  DT_GPARENT(DT_NODELABEL(code_a_partition))
#define BLOCK  DT_PROP(FLASH, erase_block_size)
#define RECORD DT_NODELABEL(boot_record_partition)

BUILD_ASSERT(REGION_PAGE == DT_PROP(FLASH, write_block_size), "region.h's page, the flash's");

static const struct flash_area *s_fa[REGION_COUNT];
/*
 * Held for each change to the flash, so that region_stop() waits out the one under way; and
 * whether JBM has stopped writing, for the watch's own firmware to be restored
 */
static osal_mutex_t s_lock;
static bool s_stopped;

/* Where the slots are, before one is opened: by the table at 0x0, or the backup if 0x0 fails */
static void find_slots(void)
{
	/* 11 KB: not on a stack */
	static struct ftab t;

	if (ftab_read(FTAB_MAIN, &t, NULL) == 0)
		layout_choose(FTAB_MAIN, &t);
	else if (ftab_read(FTAB_BACKUP, &t, NULL) == 0)
		layout_choose(FTAB_BACKUP, &t);
	else
		layout_choose(FTAB_MAIN, NULL);
	if (!layout_known())
		LOG_WRN("no table reads, none of the slots is to be written");
	else if (layout_is_old())
		LOG_INF("the slots of a watch from before 0.0.1");
}

int region_init(void)
{
	if (s_lock == NULL)
		s_lock = osal_mutex_create();
	if (s_lock == NULL)
		return -ENOMEM;
	find_slots();
	for (int r = 0; r < REGION_COUNT; r++) {
		int rc = s_ids[r].is_slot ? layout_open(s_ids[r].id, &s_fa[r]) :
					    flash_area_open(s_ids[r].id, &s_fa[r]);

		if (rc != 0) {
			LOG_INF("no %s region (%d)", s_ids[r].name, rc);
			return rc;
		}
		LOG_INF("region %s: 0x%x bytes at 0x%x", s_ids[r].name,
			(unsigned int)s_fa[r]->fa_size, (unsigned int)s_fa[r]->fa_off);
	}
	return 0;
}

const char *region_name(enum region r)
{
	return s_ids[r].name;
}

/* A region that did not open is empty, at 0 */
uint32_t region_offset(enum region r)
{
	return s_fa[r] ? (uint32_t)s_fa[r]->fa_off : 0;
}

uint32_t region_size(enum region r)
{
	return s_fa[r] ? (uint32_t)s_fa[r]->fa_size : 0;
}

uint32_t region_block(void)
{
	return BLOCK;
}

uint32_t region_record_offset(void)
{
	return DT_REG_ADDR(RECORD);
}

uint32_t region_record_size(void)
{
	return DT_REG_SIZE(RECORD);
}

/* Where a call of the flash failed: its caller's log says only what it was about. Gives rc */
static int where(int rc, const char *what, enum region r, uint32_t off, size_t len)
{
	if (rc != 0)
		LOG_DBG("%s 0x%x bytes at 0x%x of %s: %d", what, (unsigned int)len,
			(unsigned int)off, region_name(r), rc);
	return rc;
}

int region_read(enum region r, uint32_t off, void *buf, size_t len)
{
	if (s_fa[r] == NULL)
		return -ENODEV;
	return where(flash_area_read(s_fa[r], off, buf, len), "reading", r, off, len);
}

int region_flash_read(uint32_t off, void *buf, size_t len)
{
	if (s_fa[REGION_FTAB] == NULL)
		return -ENODEV;
	return flash_read(s_fa[REGION_FTAB]->fa_dev, off, buf, len);
}

uint64_t region_flash_size(void)
{
	uint64_t size = 0;

	if (s_fa[REGION_FTAB] == NULL || flash_get_size(s_fa[REGION_FTAB]->fa_dev, &size) != 0)
		return 0;
	return size;
}

/* Whether JBM may change len bytes at off in r; says why not */
static bool may_change(enum region r, uint32_t off, size_t len)
{
	uint32_t start = region_offset(r) + off, end = start + (uint32_t)len;

	if (off > region_size(r) || len > region_size(r) - off) {
		LOG_INF("0x%x bytes at 0x%x are past %s", (unsigned int)len, (unsigned int)off,
			region_name(r));
		return false;
	}
	if (s_ids[r].is_slot && !layout_known()) {
		LOG_WRN("refused to change %s: no table says where it is", region_name(r));
		return false;
	}
	if (r == REGION_FTAB || r == REGION_FTAB_BACKUP) {
		LOG_WRN("refused to change %s, the boot ROM's", region_name(r));
		return false;
	}
	if (start < REGION_KEEP_END && end > REGION_KEEP_START) {
		LOG_WRN("refused to change 0x%x..0x%x, the watch's own firmware",
			(unsigned int)start, (unsigned int)end);
		return false;
	}
	return true;
}

int region_hold(void)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (!s_stopped)
		return 0;
	osal_mutex_unlock(s_lock);
	LOG_INF("stopped writing, for the watch's own firmware");
	return -ECANCELED;
}

void region_release(void)
{
	osal_mutex_unlock(s_lock);
}

void region_stop(void)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_stopped = true;
	osal_mutex_unlock(s_lock);
}

void region_go_on(void)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_stopped = false;
	osal_mutex_unlock(s_lock);
}

int region_erase(enum region r, uint32_t off, size_t len)
{
	int rc;

	if (!may_change(r, off, len))
		return -EPERM;
	rc = region_hold();
	if (rc != 0)
		return rc;
	rc = flash_area_erase(s_fa[r], off, len);
	region_release();
	return where(rc, "erasing", r, off, len);
}

int region_write(enum region r, uint32_t off, const void *buf, size_t len)
{
	int rc;

	if (!may_change(r, off, len))
		return -EPERM;
	rc = region_hold();
	if (rc != 0)
		return rc;
	rc = flash_area_write(s_fa[r], off, buf, len);
	region_release();
	return where(rc, "writing", r, off, len);
}

int region_erase_blocks(enum region r, uint32_t len, const struct region_watch *w)
{
	uint32_t blocks = DIV_ROUND_UP(len, region_block()), began = osal_time_ms(), longest = 0;
	int rc = 0;

	if (w->erased != NULL)
		w->erased(0, blocks);
	for (uint32_t b = 0; b < blocks && rc == 0; b++) {
		uint32_t at = osal_time_ms();

		rc = w->stop != NULL && w->stop() ?
			     -EINTR :
			     region_erase(r, b * region_block(), region_block());
		/*
		 * The caller may be the link's thread, above the gui's: checked in, and the gui let
		 * run
		 */
		osal_wdog_feed();
		longest = MAX(longest, osal_time_ms() - at);
		if (w->erased != NULL)
			w->erased(rc == 0 ? b + 1 : b, blocks);
		osal_sleep_ms(1);
	}
	if (w->erased != NULL)
		w->erased(0, 0);
	/* How long the watchdog went unfed at most, a block's erase: for the logs */
	LOG_INF("erased %u blocks of %s in %u ms, the longest %u ms", (unsigned int)blocks,
		region_name(r), osal_time_ms() - began, longest);
	if (rc != 0)
		LOG_INF("erasing %s %s (%d)", region_name(r), rc == -EINTR ? "stopped" : "failed",
			rc);
	return rc;
}

/* Whether the backup table may be changed: only once all else has stopped, see region.h */
static int may_restore(uint32_t off, size_t len)
{
	if (!s_stopped) {
		LOG_WRN("refused to change ftab-backup, JBM still running");
		return -EPERM;
	}
	if (off > region_size(REGION_FTAB_BACKUP) || len > region_size(REGION_FTAB_BACKUP) - off)
		return -EINVAL;
#if DT_HAS_COMPAT_STATUS_OKAY(janus_nand_bbm)
	/* Read only on the flash device over the NAND, but to the restore, its one writer here */
	{
		const struct flash_area *fa = s_fa[REGION_FTAB_BACKUP];
		int rc = nand_bbm_unlock(fa->fa_dev, fa->fa_off, fa->fa_size);

		if (rc < 0)
			return rc;
	}
#endif
	return 0;
}

int region_restore_erase(uint32_t off, size_t len)
{
	int rc = may_restore(off, len);

	if (rc == 0)
		rc = flash_area_erase(s_fa[REGION_FTAB_BACKUP], off, len);
	return rc;
}

int region_restore_write(uint32_t off, const void *buf, size_t len)
{
	int rc = may_restore(off, len);

	if (rc == 0)
		rc = flash_area_write(s_fa[REGION_FTAB_BACKUP], off, buf, len);
	return rc;
}
