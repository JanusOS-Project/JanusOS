// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise the Zephyr SF32LB driver against RAM. Check the write and
 * status independently so that two uses of the same bad shift cannot agree.
 */
#include <zephyr/arch/cpu.h>
#include <zephyr/device.h>
#include <zephyr/drivers/reset.h>
#include <zephyr/dt-bindings/reset/sf32lb_reset.h>
#include <zephyr/sys/sys_io.h>

#include <stdio.h>
#include <stdlib.h>

static const struct device *const s_reset = DEVICE_DT_GET(DT_NODELABEL(test_reset));

static bool check_line(uint32_t id, unsigned int bank, uint32_t mask)
{
	uintptr_t base = DT_REG_ADDR(DT_NODELABEL(test_rcc));
	uintptr_t reg = base + bank * sizeof(uint32_t);
	uintptr_t other = base + (1U - bank) * sizeof(uint32_t);
	uint32_t keep = 0xa55a5aa5U;
	uint8_t status;

	sys_write32(keep, other);
	sys_write32(0, reg);
	if (reset_line_assert(s_reset, id) || sys_read32(reg) != mask ||
	    sys_read32(other) != keep || reset_status(s_reset, id, &status) || !status)
		return false;
	sys_write32(UINT32_MAX, reg);
	if (reset_line_deassert(s_reset, id) || sys_read32(reg) != ~mask ||
	    sys_read32(other) != keep || reset_status(s_reset, id, &status) || status)
		return false;
	return reset_line_toggle(s_reset, id) == 0 && sys_read32(reg) == ~mask &&
	       sys_read32(other) == keep;
}

int main(void)
{
	int failures = 0;

	if (!device_is_ready(s_reset))
		exit(1);
	if (!check_line(SF32LB_RESET_PTC1, 0, BIT(31)))
		failures++;
	if (!check_line(SF32LB_RESET_GPIO1, 1, BIT(0)))
		failures++;
	if (!check_line(SF32LB_RESET_I2C3, 1, BIT(8)))
		failures++;
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
	return 0;
}
