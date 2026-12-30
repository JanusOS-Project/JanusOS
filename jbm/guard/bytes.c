// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The CRC-32 of bytes.h, Zephyr's.
 */
#include "jbm/guard/bytes.h"

#include <zephyr/sys/crc.h>

uint32_t bytes_crc32(uint32_t crc, const void *buf, size_t len)
{
	return crc32_ieee_update(crc, buf, len);
}
