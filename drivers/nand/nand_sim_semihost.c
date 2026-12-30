// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The fake NAND's file through semihosting, for QEMU: flash.bin in the directory QEMU runs in,
 * which the mps2 bridge, or the build for twister's QEMU, has made (cmake/janus_sys.cmake); a
 * new one if there is none, as for a program with no /sys.
 */
#include "nand_sim_store.h"

#include <zephyr/arch/common/semihost.h>
#include <zephyr/logging/log.h>

#include <errno.h>
#include <limits.h>

LOG_MODULE_DECLARE(nand, CONFIG_JANUS_NAND_LOG_LEVEL);

static long s_fd = -1;

int sim_nand_store_open(void)
{
	/* Again from the device's start, after the early operations: the file as it is */
	if (s_fd >= 0)
		return 0;
	s_fd = semihost_open("flash.bin", SEMIHOST_OPEN_RB_PLUS);
	if (s_fd < 0)
		s_fd = semihost_open("flash.bin", SEMIHOST_OPEN_WB_PLUS);
	if (s_fd < 0) {
		LOG_ERR("cannot open flash.bin through semihosting");
		return -ENOENT;
	}
	return 0;
}

long long sim_nand_store_size(void)
{
	return semihost_flen(s_fd);
}

int sim_nand_store_read(uint64_t off, void *buf, size_t len)
{
	if (len == 0)
		return 0;
	if (off > LONG_MAX || semihost_seek(s_fd, (long)off) != 0)
		return -EIO;
	return semihost_read(s_fd, buf, (long)len) == (long)len ? 0 : -EIO;
}

int sim_nand_store_write(uint64_t off, const void *buf, size_t len)
{
	if (len == 0)
		return 0;
	if (off > LONG_MAX || semihost_seek(s_fd, (long)off) != 0)
		return -EIO;
	return semihost_write(s_fd, buf, (long)len) == 0 ? 0 : -EIO;
}
