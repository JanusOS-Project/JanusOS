// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The JBM that runs, see own.h.
 */
#include "jbm/guard/own.h"

#include <zephyr/devicetree.h>
#include <zephyr/linker/linker-defs.h>
#include <zephyr/sys/crc.h>

/* Whether the bytes the program runs from are those of its slot, to be compared with it */
#if defined(CONFIG_SOC_FAMILY_SF32) || defined(CONFIG_JBM_TEST_WHOLE)
#define OWN_BYTES 1
#endif

/* Where in the flash a simulator's program came from, as the host says it: 0 not said */
#define FROM_NODE DT_NODELABEL(own_from)
#if DT_NODE_HAS_STATUS_OKAY(FROM_NODE)
#include "jbm/guard/early.h"

#include <zephyr/device.h>
#include <zephyr/drivers/retained_mem.h>
#include <zephyr/sys/util.h>
#endif

#if !defined(OWN_BYTES) && DT_NODE_HAS_STATUS_OKAY(FROM_NODE)
/* The CRC-32 of the first len bytes the program was started from, as the flash has them now */
static bool from_is(uint32_t from, size_t len, uint32_t crc)
{
	struct nand_early_geometry g;
	uint8_t part[256];
	uint32_t has = 0;

	if (len == 0 || early_start(&g) != 0)
		return false;
	for (size_t at = 0; at < len; at += sizeof(part)) {
		size_t n = MIN(sizeof(part), len - at);

		if (early_read(from + at, part, n) != 0)
			return false;
		has = crc32_ieee_update(has, part, n);
	}
	return has == crc;
}
#endif

size_t own_size(void)
{
#ifdef OWN_BYTES
	return (size_t)_flash_used;
#else
	return 0;
#endif
}

bool own_is_at(uint32_t off, size_t len, uint32_t crc)
{
#ifdef OWN_BYTES
	(void)off;
	/* Never past what a slot holds, whatever the caller was told */
	return len <= DT_REG_SIZE(DT_NODELABEL(jbm_a_partition)) &&
	       crc32_ieee((const uint8_t *)CONFIG_FLASH_BASE_ADDRESS, len) == crc;
#elif DT_NODE_HAS_STATUS_OKAY(FROM_NODE)
	const struct device *mem = DEVICE_DT_GET(DT_PARENT(FROM_NODE));
	uint32_t from;

	return !device_is_ready(mem) ||
	       retained_mem_read(mem, DT_REG_ADDR(FROM_NODE), (uint8_t *)&from, sizeof(from)) !=
		       0 ||
	       from == 0 || from == off || from_is(from, len, crc);
#else
	(void)off;
	(void)len;
	(void)crc;
	return true;
#endif
}
