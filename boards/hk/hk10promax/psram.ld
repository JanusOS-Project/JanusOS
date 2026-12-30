/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The HK10's linker script: Zephyr's for the Cortex-M, with the code and the data laid out in
 * the PSRAM, which holds both (hk10promax.dtsi), the "flash" being the PSRAM on the code bus
 * and the RAM the same bytes on the system bus. A program's code takes PSRAM_CODE_SIZE bytes at
 * PSRAM_CODE_OFFSET, and its data the rest: above the code when the code is at the bottom, up
 * to PSRAM_DATA_END, below it otherwise. A program's own linker script sets them and includes
 * this one: JBM's (jbm/boards/hk10promax.ld) and JanusOS's
 * (main/boards/hk10promax.ld). Any other program has its code in the bottom half and its data
 * in the top one. One whose RAM is not the PSRAM, as tools/ramboot/stage1's, is laid out by
 * Zephyr's script alone.
 *
 * With PSRAM_CODE_PADDED, the code is padded to the end of its room, so that its image ends
 * where the room does: one at the top is placed by its length (boot/place.c).
 * __psram_code_used is how much of the room is the code's own.
 */
#include <zephyr/devicetree.h>

#if DT_SAME_NODE(DT_CHOSEN(zephyr_sram), DT_NODELABEL(psram))
#define PSRAM_SBUS DT_REG_ADDR(DT_NODELABEL(psram))
#define PSRAM_SIZE DT_REG_SIZE(DT_NODELABEL(psram))

#ifndef PSRAM_CODE_OFFSET
#define PSRAM_CODE_OFFSET 0
#endif
#ifndef PSRAM_CODE_SIZE
#define PSRAM_CODE_SIZE (PSRAM_SIZE / 2)
#endif
#if PSRAM_CODE_OFFSET == 0
#define PSRAM_DATA_START PSRAM_CODE_SIZE
#ifndef PSRAM_DATA_END
#define PSRAM_DATA_END PSRAM_SIZE
#endif
#else
#define PSRAM_DATA_START 0
#undef PSRAM_DATA_END
#define PSRAM_DATA_END PSRAM_CODE_OFFSET
#endif

/* What Zephyr's script takes the code's and the RAM's places from */
#undef CONFIG_FLASH_LOAD_OFFSET
#define CONFIG_FLASH_LOAD_OFFSET PSRAM_CODE_OFFSET
#undef CONFIG_FLASH_LOAD_SIZE
#define CONFIG_FLASH_LOAD_SIZE PSRAM_CODE_SIZE
#undef DT_CHOSEN_SRAM_ADDR
#define DT_CHOSEN_SRAM_ADDR (PSRAM_SBUS + PSRAM_DATA_START)
#undef DT_CHOSEN_SRAM_SIZE
#define DT_CHOSEN_SRAM_SIZE (PSRAM_DATA_END - PSRAM_DATA_START)
#endif

#include <zephyr/arch/arm/cortex_m/scripts/linker.ld>

#ifdef PSRAM_CODE_PADDED
SECTIONS
{
	/* After the data's initial values, the last of the image: 0xff up to the room's end */
	.psram_code_pad :
	{
		__psram_code_pad = .;
		FILL(0xff);
		BYTE(0xff);
		. = ORIGIN(FLASH) + LENGTH(FLASH) - __psram_code_pad;
	} > FLASH
	__psram_code_used = __psram_code_pad - ORIGIN(FLASH);
}
#endif
