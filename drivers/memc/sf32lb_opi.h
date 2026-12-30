/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Timing limits shared by the boot and retained OPI controllers.
 */

#ifndef JANUS_MEMC_SF32LB_OPI_H
#define JANUS_MEMC_SF32LB_OPI_H

#include <zephyr/sys/util.h>

/* Early boot uses its own const data. During a clock change even
 * read-only tables must be in the internal execution region. */
#ifndef OPI_TABLE
#define OPI_TABLE
#endif

/*
 * The chip select timing, in cycles of the controller's clock, for the PSRAM's clock (half the
 * controller's), as HAL_OPI_PSRAM_Init() has it: CS low at most about 4 us (the PSRAM's tCEM,
 * for its refresh), and the minimum CS high and read cycle times
 */
struct cs_timing {
	uint32_t max_hz;
	uint16_t cslmax;
	uint8_t cshmin, trcmin;
};

static const struct cs_timing s_cs_timing[] OPI_TABLE = {
	{ MHZ(24), 180, 0, 3 },
	{ MHZ(120), 950, 3, 14 },
	{ MHZ(144), 1140, 5, 17 },
	{ UINT32_MAX, 1330, 8, 20 },
};

/* CS low at least 6 cycles, for every clock */
#define CSLMIN 6U
/* The row boundary, 2^7 * 8 bytes: the PSRAM's 1 KB page */
#define RBSIZE 7U

/*
 * The write latency the PSRAM needs at its clock; fixed latency doubles it for reads, so that a
 * refresh never makes a read wait longer. And their codes in MR0 and MR4, the datasheet's.
 */
struct latency {
	uint32_t max_hz;
	uint8_t w_lat;
	uint8_t mr0_rlc, mr4_wlc;
};

static const struct latency s_latency[] OPI_TABLE = {
	{ MHZ(66), 3, 0, 0 },  { MHZ(109), 4, 1, 4 },	{ MHZ(133), 5, 2, 2 },
	{ MHZ(166), 6, 3, 6 }, { UINT32_MAX, 7, 4, 1 },
};

#endif
