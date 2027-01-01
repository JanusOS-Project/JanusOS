// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The controller as JBM has it: deferred, its supply another part's, here the test's own, which
 * comes on after the parts have started; and without device power management. The driver is started
 * with the supply on and works; stopped, it leaves the bus alone. A controller that is broken
 * neither holds up the start nor fills the log, and is taken back once it answers.
 */
#include "janus/drivers/emul_ft3168.h"

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log_backend.h>
#include <zephyr/logging/log_ctrl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NODE DT_NODELABEL(test_touch)
#define CHIP EMUL_DT_GET(NODE)

static const struct device *const s_dev = DEVICE_DT_GET(NODE);
static const struct gpio_dt_spec s_reset = GPIO_DT_SPEC_GET(NODE, reset_gpios);
static const struct i2c_dt_spec s_bus = I2C_DT_SPEC_GET(NODE);
static const struct emul_ft3168_contact s_none = { .id = -1 };

static atomic_t s_x = ATOMIC_INIT(-1), s_y = ATOMIC_INIT(-1), s_down, s_warnings;
static int s_failures;

static void check(bool ok, int line)
{
	if (!ok) {
		printf("touch assertion at line %d\n", line);
		s_failures++;
	}
}
#define CHECK(cond) check((cond), __LINE__)

static void on_input(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
	if (evt->type == INPUT_EV_ABS)
		atomic_set(evt->code == INPUT_ABS_X ? &s_x : &s_y, evt->value);
	if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_TOUCH)
		atomic_set(&s_down, evt->value);
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(NODE), on_input, NULL);

/* The driver's warnings, counted */
static void on_log(const struct log_backend *const backend, union log_msg_generic *msg)
{
	ARG_UNUSED(backend);
	if (log_msg_get_level(&msg->log) <= LOG_LEVEL_WRN)
		atomic_inc(&s_warnings);
}
static const struct log_backend_api s_log_api = { .process = on_log };
LOG_BACKEND_DEFINE(late_log, s_log_api, true);

static struct emul_ft3168_count count(void)
{
	struct emul_ft3168_count n;

	emul_ft3168_count(CHIP, &n);
	return n;
}

/* A finger that comes down at x, y and is lifted again is told as that */
static void press(int x, int y, int line)
{
	emul_ft3168_contacts(CHIP, (struct emul_ft3168_contact){ 0, x, y }, s_none);
	k_msleep(80);
	check(atomic_get(&s_down) == 1 && atomic_get(&s_x) == x && atomic_get(&s_y) == y, line);
	emul_ft3168_contacts(CHIP, s_none, s_none);
	k_msleep(80);
	check(atomic_get(&s_down) == 0, line);
}

/* The driver started: at once, whatever the controller does */
static void start(int line)
{
	int64_t at = k_uptime_get();

	check(device_init(s_dev) == 0, line);
	check(k_uptime_get() - at <= 1, line);
}

/*
 * JBM's v0.0.1: the reset pulsed for 5 ms as the parts start, as Zephyr's focaltech,ft5336 does,
 * and the supply on only after that. The controller has never seen a reset
 */
static void reset_too_early(void)
{
	uint8_t regs[11];

	CHECK(gpio_pin_configure_dt(&s_reset, GPIO_OUTPUT_ACTIVE) == 0);
	k_msleep(5);
	CHECK(gpio_pin_set_dt(&s_reset, 0) == 0);
	k_msleep(5);
	CHECK(i2c_burst_read_dt(&s_bus, 0x02, regs, sizeof(regs)) == -EIO);
	emul_ft3168_supply(CHIP, true);
	k_msleep(1000);
	CHECK(i2c_burst_read_dt(&s_bus, 0x02, regs, sizeof(regs)) == 0);
	for (size_t i = 0; i < sizeof(regs); i++)
		CHECK(regs[i] == 0xfe);
	CHECK(count().resets == 0 && count().unsupplied == 1 && count().frames == 0);
}

/*
 * A controller broken as the driver starts is warned of once, however often it is tried, and
 * works once it is mended
 */
static void broken(enum emul_ft3168_fault fault, bool long_after, int line)
{
	int warnings = atomic_get(&s_warnings);
	struct emul_ft3168_count was, now;

	check(device_deinit(s_dev) == 0, line);
	emul_ft3168_break(CHIP, fault);
	was = count();
	start(line);
	k_sleep(K_SECONDS(5));
	now = count();
	check(now.transfers - was.transfers >= 5 && now.frames == was.frames, line);
	if (long_after) {
		/* Tried twice a minute by now: a bus held low holds up the work queue each time */
		k_sleep(K_SECONDS(35));
		was = count();
		k_sleep(K_SECONDS(60));
		now = count();
		check(IN_RANGE(now.transfers - was.transfers, 1, 2), line);
	}
	check(atomic_get(&s_warnings) - warnings == 1, line);
	emul_ft3168_break(CHIP, EMUL_FT3168_WELL);
	k_sleep(long_after ? K_SECONDS(31) : K_SECONDS(2));
	press(298, 251, line);
	check(atomic_get(&s_warnings) - warnings == 1, line);
}

int main(void)
{
	struct emul_ft3168_count was;

	/* Nothing before it is asked for */
	CHECK(!device_is_ready(s_dev));
	CHECK(count().transfers == 0 && count().resets == 0 && count().unsupplied == 0);
	reset_too_early();

	start(__LINE__);
	k_msleep(400);
	CHECK(count().resets == 1 && count().frames > 0);
	/* Where the screen has it, not turned: JBM's "Don't allow" and "Allow" */
	press(112, 251, __LINE__);
	press(298, 251, __LINE__);

	/* Stopped with a finger on it: that is over, and nothing goes over the bus any more */
	emul_ft3168_contacts(CHIP, (struct emul_ft3168_contact){ 0, 10, 20 }, s_none);
	k_msleep(80);
	CHECK(atomic_get(&s_down) == 1);
	CHECK(device_deinit(s_dev) == 0);
	k_msleep(20);
	CHECK(atomic_get(&s_down) == 0);
	CHECK(!device_is_ready(s_dev));
	was = count();
	k_msleep(1100);
	CHECK(count().transfers == was.transfers && count().resets == was.resets);
	/* And started again */
	emul_ft3168_contacts(CHIP, s_none, s_none);
	start(__LINE__);
	k_msleep(400);
	CHECK(count().resets == was.resets + 1);
	press(298, 251, __LINE__);

	broken(EMUL_FT3168_SILENT, true, __LINE__);
	broken(EMUL_FT3168_GARBAGE, false, __LINE__);
	broken(EMUL_FT3168_STUCK, false, __LINE__);
	/* Only the one that came too early was without the supply */
	CHECK(count().unsupplied == 1);
	printf("%d failure(s)\n", s_failures);
	exit(s_failures != 0);
}
