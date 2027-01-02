// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate sensor in a program that does not measure: dark after the start, whatever it was
 * left in, and not written to unless it was left lit.
 */
#include "../common/check.h"

#include "janus/drivers/emul_bd1688.h"

#include <zephyr/device.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>

#include <limits.h>
#include <stdlib.h>

int test_failures;

/* Started on a chip in this state: how many transfers that took, and the lamp's pin an output */
#define START(node, control, drive)                                                \
	({                                                                         \
		const struct emul *chip_ = EMUL_DT_GET(DT_NODELABEL(node));        \
		const struct gpio_dt_spec lamp_ =                                  \
			GPIO_DT_SPEC_GET(DT_NODELABEL(node), lamp_gpios);          \
		gpio_flags_t flags_ = 0;                                           \
		emul_bd1688_set(chip_, 0x83, drive);                               \
		emul_bd1688_set(chip_, 0x80, control);                             \
		emul_bd1688_reset_counts(chip_);                                   \
		CHECK_EQ(device_init(DEVICE_DT_GET(DT_NODELABEL(node))), 0);       \
		CHECK_EQ(gpio_emul_flags_get(lamp_.port, lamp_.pin, &flags_), 0);  \
		CHECK(flags_ & GPIO_OUTPUT);                                       \
		CHECK_EQ(gpio_emul_output_get(lamp_.port, lamp_.pin), 0);          \
		CHECK(!regulator_is_enabled(DEVICE_DT_GET(DT_NODELABEL(supply)))); \
		emul_bd1688_counts(chip_).transfers;                               \
	})

int main(void)
{
	const struct emul *lit = EMUL_DT_GET(DT_NODELABEL(heart));
	const struct emul *absent = EMUL_DT_GET(DT_NODELABEL(absent));
	const struct emul *idle = EMUL_DT_GET(DT_NODELABEL(other));

	/* As a program that measured leaves it, and the first of the writes fails */
	emul_bd1688_fail(lit, 1, 1, EMUL_BD1688_LOST, 0);
	CHECK_EQ(START(heart, 0x0b, 0x0f), 5);
	CHECK_EQ(emul_bd1688_get(lit, 0x80), 0);
	CHECK_EQ(emul_bd1688_get(lit, 0x83), 0);
	/* Stopped: read once, and no more */
	CHECK_EQ(START(other, 0x00, 0x0f), 1);
	CHECK_EQ(emul_bd1688_get(idle, 0x83), 0x0f);
	/* None at all is no error: most programs would say so at every start */
	emul_bd1688_fail(absent, 0, UINT_MAX, EMUL_BD1688_LOST, 0);
	CHECK_EQ(START(absent, 0, 0), 1);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
}
