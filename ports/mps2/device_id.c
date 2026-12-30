// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The chip's unique ID, which QEMU's machine has none of: always this one, so that the address
 * the link makes from it (link/link_bt.c) is the same at every start and a phone that was paired
 * finds the watch again. Every simulated watch has the same: two do not go on one air.
 */
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/sys/util.h>

#include <string.h>

/* In place of Zephyr's weak one, for a board without the driver (drivers/hwinfo) */
ssize_t z_impl_hwinfo_get_device_id(uint8_t *buffer, size_t length)
{
	static const uint8_t id[] = { 'j', 'a', 'n', 'u', 's', 'm', 'p', 's' };

	length = MIN(length, sizeof(id));
	memcpy(buffer, id, length);
	return (ssize_t)length;
}
