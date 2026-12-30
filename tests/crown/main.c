// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The crown and the wake buttons, driven by setting simulated pins. The crown: phases and
 * detents in both directions, bounce and invalid steps, and a park in the middle of a turn. The
 * buttons: a press wakes a dark watch once, also while the system work queue is held.
 */

#include "../../ports/wake_buttons.h"
#include "../../ports/power.h"
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/pm/device.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <stdio.h>
#include <stdlib.h>

#define CROWN DEVICE_DT_GET(DT_NODELABEL(test_crown))

static int positive, negative, phases, phase_events, failures;

BUILD_ASSERT(DT_SAME_NODE(DT_ALIAS(sw0), DT_ALIAS(crown_key)));
BUILD_ASSERT(DT_SAME_NODE(DT_ALIAS(sw1), DT_ALIAS(down_key)));

K_MSGQ_DEFINE(button_events, sizeof(struct input_event), 4, 4);

static void button_report(struct input_event *event, void *user_data)
{
	int rc = k_msgq_put(&button_events, event, K_NO_WAIT);

	ARG_UNUSED(user_data);
	if (event->value && port_dark_idle())
		port_wake_keys(event->code == INPUT_KEY_ENTER ? PORT_CROWN : PORT_LOWER);
	__ASSERT_NO_MSG(rc == 0);
}

INPUT_CALLBACK_DEFINE(PORT_BUTTONS, button_report, NULL);

static K_SEM_DEFINE(entered, 0, 1);
static K_SEM_DEFINE(resume, 0, 1);
static bool dark;
static uint8_t wake_mask;
static unsigned int wake_count;

bool port_dark_idle(void)
{
	return dark;
}

void port_wake_keys(uint8_t mask)
{
	if (dark) {
		wake_mask |= mask;
		wake_count++;
	}
}

static void stall(struct k_work *work)
{
	ARG_UNUSED(work);
	k_sem_give(&entered);
	if (k_sem_take(&resume, K_MSEC(500)))
		failures++;
}

static K_WORK_DEFINE(stalled, stall);

/* A normal tap can end before gpio-keys samples either level. Block
 * the shared queue, deliver a press and release, then let it drain. */
static void queued_tap(const struct gpio_dt_spec *pin, uint8_t key)
{
	int active = !(pin->dt_flags & GPIO_ACTIVE_LOW);
	struct input_event event;

	wake_count = 0;
	wake_mask = 0;
	if (k_work_submit(&stalled) <= 0 || k_sem_take(&entered, K_MSEC(250))) {
		failures++;
		return;
	}
	dark = true;
	if (gpio_emul_input_set_dt(pin, active))
		failures++;
	k_msleep(100);
	if (!port_button_waking(key))
		failures++;
	if (gpio_emul_input_set_dt(pin, !active) || port_button_waking(key))
		failures++;
	k_sem_give(&resume);
	if (!k_msgq_get(&button_events, &event, K_MSEC(90)))
		failures++;
	if (wake_count != 1 || wake_mask != key) {
		printf("lost wake %u, count %u mask %u\n", key, wake_count, wake_mask);
		failures++;
	}
	dark = false;
}

/* The physical level keeps a delayed wake press consumed. A later
 * release clears that state without generating another wake. */
static void held_wake(const struct gpio_dt_spec *pin, uint8_t key)
{
	int active = !(pin->dt_flags & GPIO_ACTIVE_LOW);
	struct input_event event;

	wake_count = 0;
	wake_mask = 0;
	dark = true;
	if (gpio_emul_input_set_dt(pin, active) || !port_button_waking(key))
		failures++;
	dark = false;
	if (k_msgq_get(&button_events, &event, K_MSEC(150)) || !event.value)
		failures++;
	k_msleep(1000);
	if (!port_button_waking(key))
		failures++;
	if (gpio_emul_input_set_dt(pin, !active))
		failures++;
	if (k_msgq_get(&button_events, &event, K_MSEC(150)) || event.value)
		failures++;
	if (port_button_waking(key) || wake_count != 1 || wake_mask != key)
		failures++;
}

static void press_buttons(void)
{
	static const struct gpio_dt_spec keys[] = {
		GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios),
		GPIO_DT_SPEC_GET(DT_ALIAS(sw1), gpios),
	};
	static const uint16_t codes[] = { INPUT_KEY_ENTER, INPUT_KEY_1 };

	for (size_t i = 0; i < ARRAY_SIZE(keys); i++) {
		queued_tap(&keys[i], i ? PORT_LOWER : PORT_CROWN);
		held_wake(&keys[i], i ? PORT_LOWER : PORT_CROWN);
		for (int down = 1; down >= 0; down--) {
			struct input_event event;
			int level = down ^ !!(keys[i].dt_flags & GPIO_ACTIVE_LOW);

			if (gpio_emul_input_set_dt(&keys[i], level) ||
			    k_msgq_get(&button_events, &event, K_MSEC(150)) ||
			    event.type != INPUT_EV_KEY || event.code != codes[i] || !event.sync ||
			    event.value != down)
				failures++;
		}
	}
	if (k_msgq_num_used_get(&button_events))
		failures++;
}

#ifdef CONFIG_INPUT_MODE_THREAD
static K_SEM_DEFINE(drained, 0, 1);

/* An ordered marker also waits for the final callback, unlike queue_empty(). */
static void drain(void)
{
	if (input_report(CROWN, INPUT_EV_MSC, INPUT_MSC_SCAN, 0, true, K_MSEC(100)) ||
	    k_sem_take(&drained, K_MSEC(100)))
		failures++;
}
#else
static void drain(void)
{
}
#endif

static void report(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
#ifdef CONFIG_INPUT_MODE_THREAD
	if (event->type == INPUT_EV_MSC && event->code == INPUT_MSC_SCAN) {
		k_sem_give(&drained);
		return;
	}
#endif
	if (event->type != INPUT_EV_REL || !event->sync)
		failures++;
	if (event->code == INPUT_REL_DIAL) {
		phases += event->value;
		phase_events++;
		return;
	}
	if (event->code != INPUT_REL_WHEEL)
		failures++;
	if (event->value == 1)
		positive++;
	else if (event->value == -1)
		negative++;
	else
		failures++;
}

INPUT_CALLBACK_DEFINE(CROWN, report, NULL);

/* Each digit is one sample of the two contacts, A in bit zero. */
static void turn(const char *path, int plus, int minus)
{
	const struct device *port = DEVICE_DT_GET(DT_NODELABEL(sim_gpio));

	positive = negative = phases = phase_events = 0;
	for (const char *p = path; *p; p++) {
		if (gpio_emul_input_set_masked(port, 3U << 4, (*p - '0') << 4))
			failures++;
	}
	drain();
	if (phase_events < 4 * (plus + minus) || phases != 4 * (plus - minus)) {
		printf("%s: got %d phases in %d events\n", path, phases, phase_events);
		failures++;
	}
	if (positive != plus || negative != minus) {
		printf("%s: got +%d -%d\n", path, positive, negative);
		failures++;
	}
}

#ifdef CONFIG_PM_DEVICE
static void park_mid_turn(void)
{
	const struct device *port = DEVICE_DT_GET(DT_NODELABEL(sim_gpio));
	gpio_flags_t flags;
	int before;

	if (gpio_emul_input_set_masked(port, 3U << 4, 2U << 4))
		failures++;
	drain();
	before = phase_events;
	if (pm_device_action_run(CROWN, PM_DEVICE_ACTION_SUSPEND))
		failures++;
	/* Parking the encoder must leave both wake buttons usable. */
	press_buttons();
	for (int pin = 4; pin <= 5; pin++)
		if (gpio_pin_get_config(port, pin, &flags) ||
		    (flags & (GPIO_INPUT | GPIO_OUTPUT | GPIO_PULL_UP | GPIO_PULL_DOWN)))
			failures++;
	if (pm_device_action_run(CROWN, PM_DEVICE_ACTION_RESUME))
		failures++;
	drain();
	if (phase_events != before)
		failures++;
	turn("32013", 1, 0);
	turn("31023", 0, 1);
}
#endif

int main(void)
{
	if (!device_is_ready(CROWN) || !device_is_ready(PORT_BUTTONS))
		return 1;
#ifdef CONFIG_PM_DEVICE_RUNTIME
	if (!pm_device_runtime_is_enabled(PORT_BUTTONS) || pm_device_runtime_usage(PORT_BUTTONS))
		failures++;
#endif
	if (port_buttons_start() || port_buttons_listen())
		failures++;
	press_buttons();
	/* Four detents already require 20 reports before the input
	 * thread runs. The test producer has higher priority. */
	turn("32013201320132013", 4, 0);
	turn("320132013", 2, 0);
	turn("310231023", 0, 2);
	turn("3231313", 0, 0);
	turn("32020201013", 1, 0);
	turn("320231013", 0, 0);
	turn("30320131023", 1, 1);
	turn("32032013", 1, 0);
	turn("32131023", 0, 1);
#ifdef CONFIG_PM_DEVICE
	park_mid_turn();
#endif
#ifdef CONFIG_PM_DEVICE_RUNTIME
	if (pm_device_runtime_usage(PORT_BUTTONS) != 1 || pm_device_runtime_put(PORT_BUTTONS))
		failures++;
#endif
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
	return 0;
}
