// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The confirmation's backend, see confirm_hw.h: the partitions through Zephyr's flash map.
 */
#include "confirm/confirm_hw.h"

#include <zephyr/devicetree.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

#include <stdint.h>

bool confirm_hw_table_erased(size_t len)
{
	const struct flash_area *fa;
	uint8_t buf[256];
	bool erased = true;

	if (flash_area_open(PARTITION_ID(ftab_partition), &fa) != 0)
		return false;
	for (size_t off = 0; off < len && erased; off += sizeof(buf)) {
		if (flash_area_read(fa, off, buf, sizeof(buf)) != 0) {
			erased = false;
			break;
		}
		for (size_t i = 0; i < sizeof(buf) && erased; i++)
			erased = buf[i] == 0xff;
	}
	flash_area_close(fa);
	return erased;
}

int confirm_hw_sys_erase(void)
{
	static const uint8_t ids[] = { PARTITION_ID(crash_partition), PARTITION_ID(log_partition) };
	const struct flash_area *fa;
	int rc;

	for (size_t i = 0; i < ARRAY_SIZE(ids); i++) {
		rc = flash_area_open(ids[i], &fa);
		if (rc != 0)
			return rc;
		rc = flash_area_erase(fa, 0, fa->fa_size);
		flash_area_close(fa);
		if (rc != 0)
			return rc;
	}
	return 0;
}

bool confirm_hw_has_boot_state(void)
{
	return DT_NODE_EXISTS(DT_NODELABEL(boot_state));
}
