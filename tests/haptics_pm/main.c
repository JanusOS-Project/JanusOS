// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The gpio-erm driver keeps the watch out of the sleep that isolates its pin while the motor runs,
 * and at no other time, however the motor comes to stop.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/haptics.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/pm.h>
#include <zephyr/pm/policy.h>
#include <zephyr/ztest.h>

#define MOTOR	  DT_NODELABEL(vibrator)
#define MAX_ON_MS DT_PROP(MOTOR, max_on_ms)

static const struct device *const motor = DEVICE_DT_GET(MOTOR);
static const struct gpio_dt_spec pin = GPIO_DT_SPEC_GET(MOTOR, gpios);

/* Exercise real state accounting on the emulator without a platform
 * sleep implementation. Actual entry here would be a test failure. */
const struct pm_state_info *pm_policy_next_state(uint8_t cpu, int32_t ticks)
{
	ARG_UNUSED(cpu);
	ARG_UNUSED(ticks);
	return NULL;
}

void pm_state_set(enum pm_state state, uint8_t id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(id);
	zassert_unreachable();
}

void pm_state_exit_post_ops(enum pm_state state, uint8_t id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(id);
	zassert_unreachable();
}

/* The pin is on exactly while the sleep is kept out */
static void check(bool on)
{
	zassert_equal(gpio_emul_output_get(pin.port, pin.pin), on);
	zassert_equal(pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0), on);
}

/* A rhythm: held for each pulse and free in between */
ZTEST(haptics_pm, test_pulses)
{
	check(false);
	for (int i = 0; i < 3; i++) {
		zassert_ok(haptics_start_output(motor));
		check(true);
		k_msleep(30);
		check(true);
		zassert_ok(haptics_stop_output(motor));
		check(false);
		k_msleep(70);
		check(false);
	}
}

/* Held once, whatever the order of starts and stops */
ZTEST(haptics_pm, test_unpaired)
{
	zassert_ok(haptics_stop_output(motor));
	check(false);
	zassert_ok(haptics_start_output(motor));
	zassert_ok(haptics_start_output(motor));
	check(true);
	zassert_ok(haptics_stop_output(motor));
	check(false);
	zassert_ok(haptics_stop_output(motor));
	check(false);
	zassert_ok(haptics_start_output(motor));
	check(true);
	zassert_ok(haptics_stop_output(motor));
	check(false);
}

/* A stop that never comes: let go with the driver's own time limit */
ZTEST(haptics_pm, test_time_limit)
{
	zassert_ok(haptics_start_output(motor));
	k_msleep(MAX_ON_MS - 5);
	check(true);
	k_msleep(10);
	check(false);
	zassert_ok(haptics_stop_output(motor));
	check(false);
}

ZTEST_SUITE(haptics_pm, NULL, NULL, NULL, NULL, NULL);
