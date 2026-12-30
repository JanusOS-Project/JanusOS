/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS's layout of the PSRAM (boards/hk/hk10promax/psram.ld): its code at the top, padded to
 * the end, which JBM leaves free and places it at by its length, and its data below,
 * all the rest. Measure the unaligned first link with a whole slot. The
 * prebuilt and final links must use the same address for the kernel object
 * and interrupt tables generated from the prebuilt ELF.
 */
#include <zephyr/devicetree.h>

#if defined(LINKER_ZEPHYR_FINAL) || defined(LINKER_ZEPHYR_PREBUILT)
#include <zephyr/janus_code_offset.h>
#define PSRAM_CODE_OFFSET JANUS_CODE_OFFSET
#else
#define PSRAM_CODE_OFFSET \
	(DT_REG_SIZE(DT_NODELABEL(psram)) - DT_REG_SIZE(DT_NODELABEL(code_a_partition)))
#endif
#define PSRAM_CODE_SIZE (DT_REG_SIZE(DT_NODELABEL(psram)) - PSRAM_CODE_OFFSET)
#define PSRAM_CODE_PADDED

#include "../../boards/hk/hk10promax/psram.ld"
__janus_code_start = ORIGIN(FLASH);
