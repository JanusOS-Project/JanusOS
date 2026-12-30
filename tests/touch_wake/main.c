// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Check both standby policies with real input callbacks on an emulated bus, which contact is
 * reported while there are two, and that one from before the device resumed is not.
 */
#include <zephyr/pm/device.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include "../../screen/display_pm.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define NODE DT_NODELABEL(test_touch)
static atomic_t scans, wakes, presses, downs, ups, held, at_x, at_y;
static bool down;
static int failures;

/* Contacts the controller tells, instead of held: the number of each, -1 for none */
static struct contact {
	int id, x, y;
} contacts[2] = { { .id = -1 }, { .id = -1 } };
/* How many it says there are, beyond those: as in a frame it sends asleep */
static int extra;
static struct k_spinlock lock;

static void check(bool ok, int line)
{
	if (!ok) {
		printf("touch assertion at line %d\n", line);
		failures++;
	}
}
#define CHECK(cond) check((cond), __LINE__)

static int transfer(const struct emul *target, struct i2c_msg *msgs, int count, int addr)
{
	ARG_UNUSED(target);
	ARG_UNUSED(addr);
	if (count != 2 || msgs[0].len != 1 || *msgs[0].buf != 2 || msgs[1].len != 11)
		return -EIO;
	atomic_inc(&scans);
	memset(msgs[1].buf, 0, msgs[1].len);
	msgs[1].buf[0] = atomic_get(&held);
	K_SPINLOCK(&lock) {
		uint8_t *p = &msgs[1].buf[1];

		for (int i = 0; i < 2; i++) {
			const struct contact *c = &contacts[i];

			if (c->id < 0)
				continue;
			p[0] = 0x80 | c->x >> 8;
			p[1] = c->x;
			p[2] = c->id << 4 | c->y >> 8;
			p[3] = c->y;
			p += 6;
			msgs[1].buf[0]++;
		}
		msgs[1].buf[0] += extra;
	}
	return 0;
}

static const struct i2c_emul_api bus = { .transfer = transfer };

static int init(const struct emul *target, const struct device *parent)
{
	ARG_UNUSED(target);
	ARG_UNUSED(parent);
	return 0;
}
EMUL_DT_DEFINE(NODE, init, NULL, NULL, &bus, NULL);

static void input(struct input_event *evt, void *arg)
{
	ARG_UNUSED(arg);
	if (evt->type == INPUT_EV_ABS)
		atomic_set(evt->code == INPUT_ABS_X ? &at_x : &at_y, evt->value);
	if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_TOUCH) {
		if (evt->value && !down)
			atomic_inc(&downs);
		if (!evt->value && down)
			atomic_inc(&ups);
		down = evt->value;
	}
	if (evt->type == INPUT_EV_KEY && evt->value) {
		if (evt->code == INPUT_KEY_WAKEUP)
			atomic_inc(&wakes);
		if (evt->code == INPUT_BTN_TOUCH)
			atomic_inc(&presses);
	}
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(NODE), input, NULL);

/* The controller tells the contacts a and b for some scans: how many times the touch pressed and
 * let go by then, and where it was last */
static void scan(struct contact a, struct contact b, int press, int release, int x, int y, int line)
{
	int downs0 = atomic_get(&downs), ups0 = atomic_get(&ups);

	K_SPINLOCK(&lock) {
		contacts[0] = a;
		contacts[1] = b;
	}
	k_msleep(80);
	check(atomic_get(&downs) - downs0 == press, line);
	check(atomic_get(&ups) - ups0 == release, line);
	check(atomic_get(&at_x) == x && atomic_get(&at_y) == y, line);
}

#ifdef CONFIG_PM_DEVICE
/* A contact is told from the first one that comes down once the controller has been seen without
 * any, not only in its first frames: what is there as they begin was there before */
static void check_resumed(struct display_pm *power)
{
	const struct contact none = { .id = -1 }, lies = { 0, 200, 200 };
	/* 5 ms, and 160 for a controller that comes out of reset, then a frame every 16 */
	const int second = IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE) ? 14 : 174;

	for (int late = 0; late < 2; late++) {
		scan(none, none, 0, 0, atomic_get(&at_x), atomic_get(&at_y), __LINE__);
		CHECK(!display_pm_to(power, 1));
		if (!late)
			scan(lies, none, 0, 0, atomic_get(&at_x), atomic_get(&at_y), __LINE__);
		CHECK(!display_pm_to(power, 0));
		k_msleep(late ? second : 400);
		scan(lies, none, 0, 0, atomic_get(&at_x), atomic_get(&at_y), __LINE__);
		k_msleep(500);
		/* It moves, and another comes down beside it: nobody's either */
		scan((struct contact){ 0, 240, 200 }, (struct contact){ 1, 50, 50 }, 0, 0,
		     atomic_get(&at_x), atomic_get(&at_y), __LINE__);
		scan(none, none, 0, 0, atomic_get(&at_x), atomic_get(&at_y), __LINE__);
		scan((struct contact){ 0, 60 + late, 70 }, none, 1, 0, 60 + late, 70, __LINE__);
		scan(none, none, 0, 1, 60 + late, 70, __LINE__);
	}
}
#endif

/* One contact is followed, whatever the controller tells of another, and however long */
static void check_contacts(void)
{
	const struct contact none = { .id = -1 };

	atomic_clear(&held);
	k_msleep(35);
	scan(none, none, 0, 0, atomic_get(&at_x), atomic_get(&at_y), __LINE__);
	scan((struct contact){ 0, 5, 240 }, none, 1, 0, 5, 240, __LINE__);
	/* A second one beside it, told after it or before it */
	scan((struct contact){ 0, 6, 241 }, (struct contact){ 1, 150, 300 }, 0, 0, 6, 241,
	     __LINE__);
	scan((struct contact){ 1, 150, 300 }, (struct contact){ 0, 7, 242 }, 0, 0, 7, 242,
	     __LINE__);
	/* The first lifts: that press is over, and the other one is the next */
	scan((struct contact){ 1, 151, 301 }, none, 1, 1, 151, 301, __LINE__);
	/* From one to another between two scans is no move either */
	scan((struct contact){ 0, 300, 20 }, none, 1, 1, 300, 20, __LINE__);
	scan(none, none, 0, 1, 300, 20, __LINE__);
	/* More contacts than there can be: a frame that tells nothing */
	extra = 2;
	scan((struct contact){ 0, 100, 100 }, none, 0, 0, 300, 20, __LINE__);
	extra = 0;
	k_msleep(1200);
	CHECK(atomic_get(&at_x) == 100 && atomic_get(&at_y) == 100);
	scan(none, none, 0, 1, 100, 100, __LINE__);
}

int main(void)
{
	static const struct gpio_dt_spec irq = GPIO_DT_SPEC_GET(NODE, int_gpios);
	static const struct gpio_dt_spec reset = GPIO_DT_SPEC_GET(NODE, reset_gpios);
	const struct device *dev = DEVICE_DT_GET(NODE);
	const struct device *supply = DEVICE_DT_GET(DT_NODELABEL(test_supply));
#ifdef CONFIG_PM_DEVICE
	const struct device *inputs[] = { dev };
	struct display_pm power = { .devices = inputs, .count = 1, .suspended = 1 };
	int before;
#else
	ARG_UNUSED(reset);
#endif

	CHECK(device_is_ready(dev));
	CHECK(device_is_ready(supply));
	/* The opt-out driver leaves INT untouched. The emulator only
	 * accepts external levels on input pins. */
	if (!IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE))
		CHECK(!gpio_pin_configure_dt(&irq, GPIO_INPUT));
	CHECK(!gpio_emul_input_set(irq.port, irq.pin, 1));
#ifdef CONFIG_PM_DEVICE
	if (IS_ENABLED(CONFIG_PM_DEVICE_RUNTIME)) {
		CHECK(pm_device_runtime_is_enabled(dev));
		k_msleep(200);
		CHECK(!atomic_get(&scans));
		CHECK(!regulator_is_enabled(supply));
	}
	CHECK(!display_pm_to(&power, 0));
#endif
	k_msleep(220);
	CHECK(atomic_get(&scans) > 0);
	CHECK(regulator_is_enabled(supply));
#ifdef CONFIG_PM_DEVICE
	if (IS_ENABLED(CONFIG_PM_DEVICE_RUNTIME)) {
		CHECK(pm_device_runtime_usage(dev) == 1);
		CHECK(!regulator_enable(supply));
		CHECK(!pm_device_runtime_get(dev));
		CHECK(!display_pm_to(&power, 1));
		before = atomic_get(&scans);
		k_msleep(70);
		CHECK(before < atomic_get(&scans));
		CHECK(!pm_device_runtime_put(dev));
		CHECK(pm_device_runtime_usage(dev) == 0);
		CHECK(regulator_is_enabled(supply));
		CHECK(!regulator_disable(supply));
	} else {
		CHECK(!display_pm_to(&power, 1));
	}
	k_msleep(30);
	CHECK(regulator_is_enabled(supply) == IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE));
	CHECK(gpio_emul_output_get(reset.port, reset.pin) == IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE));
	before = atomic_get(&scans);
	k_msleep(1100);
	CHECK(before == atomic_get(&scans));
	atomic_set(&held, 1);
	CHECK(!gpio_emul_input_set(irq.port, irq.pin, 0));
	k_msleep(30);
	CHECK(atomic_get(&wakes) == IS_ENABLED(CONFIG_JANUS_TOUCH_WAKE));
	CHECK(before == atomic_get(&scans));
	CHECK(!gpio_emul_input_set(irq.port, irq.pin, 1));
	CHECK(!display_pm_to(&power, 0));
	k_msleep(230);
	CHECK(regulator_is_enabled(supply));
	CHECK(before < atomic_get(&scans));
	/* It was there before */
	CHECK(atomic_get(&presses) == 0);
#endif
	atomic_clear(&held);
	k_msleep(35);
	atomic_set(&held, 1);
	k_msleep(35);
	CHECK(atomic_get(&presses) > 0);
	check_contacts();
#ifdef CONFIG_PM_DEVICE
	check_resumed(&power);
#endif
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
