// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The flash map in place of Zephyr's (CONFIG_FLASH_MAP_CUSTOM): the same partitions, all of
 * them zephyr,mapped-partition, from the devicetree, but in RAM, so that one marked janus,to-end
 * (janus,mapped-partition) is given the rest of its flash device once the device knows its size.
 * The NAND flash device's is the chip's less its spare blocks, which the board's devicetree,
 * laid out for the smallest chip, cannot know: a larger chip's end would be left unused.
 *
 * Until the device has started, and on one that does not, such a partition has the size the
 * devicetree gives it.
 */
#include "flash_map_to_end.h"

#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

#include <stdint.h>

LOG_MODULE_REGISTER(flash_map_to_end, CONFIG_FLASH_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(fixed_partitions) == 0 &&
		     DT_NUM_INST_STATUS_OKAY(fixed_subpartitions) == 0,
	     "the flash map has zephyr,mapped-partition partitions only");

/* Zephyr's own map has a partition only if its flash device is there: so has this one */
#define IF_DEVICE(part, ...) \
	COND_CODE_1(DT_NODE_HAS_STATUS_OKAY(DT_MTD_FROM_MAPPED_PARTITION(part)), (__VA_ARGS__), ())

#define AREA(part)                                                               \
	IF_DEVICE(part,                                                          \
		  { .fa_id = DT_MAPPED_PARTITION_ID(part),                       \
		    .fa_off = PARTITION_NODE_OFFSET(part),                       \
		    .fa_dev = DEVICE_DT_GET(DT_MTD_FROM_MAPPED_PARTITION(part)), \
		    .fa_size = DT_REG_SIZE(part),                                \
		    IF_ENABLED(CONFIG_FLASH_MAP_LABELS,                          \
			       (.fa_label = DT_PROP_OR(part, label, NULL), )) }, )

#define TO_END(part) IF_DEVICE(part, DT_PROP_OR(part, janus_to_end, 0), )

static struct flash_area s_map[] = { DT_FOREACH_STATUS_OKAY(zephyr_mapped_partition, AREA) };
/* Whether s_map[i] runs to the end of its device */
static const bool s_to_end[] = { DT_FOREACH_STATUS_OKAY(zephyr_mapped_partition, TO_END) };

BUILD_ASSERT(ARRAY_SIZE(s_map) == ARRAY_SIZE(s_to_end));

const struct flash_area *flash_map = s_map;
const int flash_map_entries = ARRAY_SIZE(s_map);

void flash_map_to_end(const struct device *dev, uint64_t size)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_map); i++) {
		struct flash_area *fa = &s_map[i];

		if (!s_to_end[i] || fa->fa_dev != dev)
			continue;
		/* A device smaller than the layout: the partition left as it is, failing past it */
		if (size <= (uint64_t)fa->fa_off || size - (uint64_t)fa->fa_off > SIZE_MAX) {
			LOG_WRN("partition %u at 0x%lx: not in the %llu bytes of %s", fa->fa_id,
				(long)fa->fa_off, (unsigned long long)size, dev->name);
			continue;
		}
		fa->fa_size = (size_t)(size - (uint64_t)fa->fa_off);
		LOG_INF("partition %u at 0x%lx: 0x%zx bytes, to the end of %s", fa->fa_id,
			(long)fa->fa_off, fa->fa_size, dev->name);
	}
}
