// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Display PM ordering, busy devices and retry after partial recovery.
 */

#include "../../screen/display_pm.h"
#include "../../screen/light.h"
#include "../../drivers/display/te.h"
#include <zephyr/drivers/gpio/gpio_emul.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static char calls[8];
static size_t count;
static char fail;

static int transition(const struct device *dev, enum pm_device_action action)
{
	char op = dev->name[0];

	if (action == PM_DEVICE_ACTION_RESUME)
		op += 'a' - 'A';
	if (count >= sizeof(calls))
		return -EOVERFLOW;
	calls[count++] = op;
	return fail == op ? -EBUSY : 0;
}

static int level_rc, writes, last_level;

static int set_level(const struct device *dev, uint8_t level)
{
	ARG_UNUSED(dev);
	writes++;
	last_level = level;
	return level_rc;
}

static DEVICE_API(display, api) = {
	.set_brightness = set_level,
};

PM_DEVICE_DEFINE(panel, transition);
PM_DEVICE_DEFINE(bus, transition);
DEVICE_DEFINE(panel, "Panel", NULL, PM_DEVICE_GET(panel), NULL, NULL, POST_KERNEL, 90, &api);
DEVICE_DEFINE(bus, "Bus", NULL, PM_DEVICE_GET(bus), NULL, NULL, POST_KERNEL, 90, NULL);

PM_DEVICE_DEFINE(touch, transition);
DEVICE_DEFINE(touch, "Touch", NULL, PM_DEVICE_GET(touch), NULL, NULL, POST_KERNEL, 90, NULL);

static const struct device *const sequence[] = { DEVICE_GET(touch), DEVICE_GET(panel),
						 DEVICE_GET(bus) };
static struct display_pm state = { .devices = sequence, .count = ARRAY_SIZE(sequence) };

static void expect(size_t target, char busy, const char *order)
{
	int rc;

	count = 0;
	fail = busy;
	rc = display_pm_to(&state, target);
	if (rc != (busy ? -EBUSY : 0) || count != strlen(order) || memcmp(calls, order, count)) {
		printf("expected %s, got %.*s (%d)\n", order, (int)count, calls, rc);
		failures++;
	}
}

static const struct gpio_dt_spec te = { .port = DEVICE_DT_GET(DT_NODELABEL(sim_gpio)), .pin = 7 };
static struct gpio_callback te_cb;
static K_SEM_DEFINE(edge, 0, 1);

static void edge_received(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	k_sem_give(&edge);
}

static void pulse(struct k_work *work)
{
	ARG_UNUSED(work);
	gpio_emul_input_set(te.port, te.pin, 0);
	gpio_emul_input_set(te.port, te.pin, 1);
}

static K_WORK_DELAYABLE_DEFINE(signal_te, pulse);

static void test_te(void)
{
	gpio_init_callback(&te_cb, edge_received, BIT(te.pin));
	if (gpio_pin_configure_dt(&te, GPIO_INPUT) || gpio_add_callback(te.port, &te_cb)) {
		failures++;
		return;
	}
	/* A stale token cannot stand in for the next frame edge. */
	k_sem_give(&edge);
	if (panel_next_te(&te, &edge, K_MSEC(3)) != -EAGAIN)
		failures++;
	pulse(NULL);
	if (k_sem_count_get(&edge))
		failures++;
	for (int i = 0; i < 3; i++) {
		k_work_schedule(&signal_te, K_MSEC(2));
		if (panel_next_te(&te, &edge, K_MSEC(30)))
			failures++;
		for (int j = 0; j < 60; j++)
			pulse(NULL);
		if (k_sem_count_get(&edge))
			failures++;
	}
	gpio_remove_callback(te.port, &te_cb);
}

static void test_light(void)
{
	struct screen_light light = { 0 };
	const struct device *dev = DEVICE_GET(panel);

	if (screen_level(100) != 255 || screen_level(0) != 3 ||
	    screen_light_apply(&light, dev, 0, true) || writes ||
	    screen_light_apply(&light, dev, screen_level(25), true) || writes != 1 ||
	    last_level != 64 || screen_light_apply(&light, dev, 64, false) || writes != 1 ||
	    screen_light_apply(&light, dev, 64, true) || writes != 2)
		failures++;

	level_rc = -EBUSY;
	if (screen_light_apply(&light, dev, 91, false) != -EBUSY || light.applied)
		failures++;
	level_rc = 0;
	if (screen_light_apply(&light, dev, 91, false) || light.applied != 91 || writes != 4)
		failures++;
	level_rc = -ENOTSUP;
	if (screen_light_apply(&light, dev, 100, false) ||
	    screen_light_apply(&light, dev, 100, false) || writes != 5)
		failures++;
}

int main(void)
{
	test_light();
	test_te();
	if (display_pm_to(&state, state.count + 1) != -EINVAL)
		failures++;
	expect(1, 0, "T");
	expect(1, 0, "");
	expect(0, 0, "t");
	expect(1, 0, "T");
	expect(state.count, 0, "PB");
	expect(0, 0, "bpt");
	expect(state.count, 'T', "T");
	expect(0, 0, "");
	expect(state.count, 'P', "TP");
	expect(0, 0, "t");
	expect(state.count, 'B', "TPB");
	expect(0, 0, "pt");
	expect(state.count, 0, "TPB");
	expect(state.count, 0, "");
	expect(0, 'b', "b");
	expect(0, 'p', "bp");
	expect(0, 't', "pt");
	expect(0, 0, "t");
	expect(0, 0, "");
	expect(state.count, 0, "TPB");
	expect(0, 0, "bpt");
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
