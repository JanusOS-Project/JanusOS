/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's layout of the PSRAM (boards/hk/hk10promax/psram.ld): its code at the bottom,
 * where the boot loader starts it, in the room of its slot, and its data after that,
 * up to the room at the top that JanusOS runs from, a code slot's, which JBM reads
 * JanusOS or a new JBM into (boot/trial.c). A larger JBM fails to link: a
 * JBM before this layout, which starts a new one from its 2 MB in RAM, could not start it.
 */
#include <zephyr/devicetree.h>

#define PSRAM_CODE_OFFSET 0
#define PSRAM_CODE_SIZE	  DT_REG_SIZE(DT_NODELABEL(jbm_a_partition))
#define PSRAM_DATA_END \
	(DT_REG_SIZE(DT_NODELABEL(psram)) - DT_REG_SIZE(DT_NODELABEL(code_a_partition)))

#include "../../boards/hk/hk10promax/psram.ld"
