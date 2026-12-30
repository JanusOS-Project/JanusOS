/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the watch's sources are compiled with here: the headers they include first, so that what
 * reaches the hardware through them can then be the fake MPI2's (fake_mpi.h).
 */
#ifndef TESTS_NAND_MPI_SOURCES_H
#define TESTS_NAND_MPI_SOURCES_H

#include "fake_mpi.h"

#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/sys_io.h>

#include <cmsis_core.h>
#include <cmsis/sf32lb52x/mpi.h>

#define sys_read32(addr)		     fake_read32(addr)
#define sys_write32(value, addr)	     fake_write32(value, addr)
#define sys_set_bits(addr, bits)	     fake_write32(fake_read32(addr) | (bits), addr)
#define sys_clear_bits(addr, bits)	     fake_write32(fake_read32(addr) & ~(bits), addr)
#define sys_cache_data_invd_range(addr, len) fake_invalidate(addr, len)
#define k_busy_wait(us)			     fake_busy_wait(us)

#undef DWT
#define DWT fake_dwt()

#endif /* TESTS_NAND_MPI_SOURCES_H */
