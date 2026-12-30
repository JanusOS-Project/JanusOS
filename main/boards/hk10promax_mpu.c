// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The two PSRAM windows alias the same bytes. Expose only the linked
 * image through the read-only code window, never the data below it.
 */
#include <zephyr/arch/arm/mpu/arm_mpu.h>
#include <zephyr/arch/arm/mpu/arm_mpu_mem_cfg.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>
#include <zephyr/toolchain.h>

extern char __janus_code_start[];

#define CODE DT_NODELABEL(psram_code)
#define DATA DT_NODELABEL(psram)

/* It makes REGION_FLASH_ATTR's region writable, by applications too */
BUILD_ASSERT(!IS_ENABLED(CONFIG_MPU_ALLOW_FLASH_WRITE), "the image must be read-only");

static const struct arm_mpu_region regions[] = {
	MPU_REGION_ENTRY("image", (uint32_t)__janus_code_start,
			 REGION_FLASH_ATTR(DT_REG_ADDR(CODE), DT_REG_SIZE(CODE))),
	MPU_REGION_ENTRY("data", DT_REG_ADDR(DATA),
			 REGION_RAM_ATTR(DT_REG_ADDR(DATA), DT_REG_SIZE(DATA))),
};

const struct arm_mpu_config mpu_config = {
	.num_regions = ARRAY_SIZE(regions),
	.mpu_regions = regions,
};
