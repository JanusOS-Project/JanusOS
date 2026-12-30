/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The flash map's partitions marked janus,to-end (flash_map_to_end.c), for the flash device
 * they are on to size as it starts.
 */
#ifndef DRIVERS_FLASH_MAP_TO_END_H
#define DRIVERS_FLASH_MAP_TO_END_H

#include <zephyr/device.h>

#include <stdint.h>

/*
 * The partitions of dev marked janus,to-end given the rest of it, size bytes: called by dev as
 * it starts, before any of them is opened
 */
void flash_map_to_end(const struct device *dev, uint64_t size);

#endif /* DRIVERS_FLASH_MAP_TO_END_H */
