// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulated watch's hand (ports/mps2/keys.c) against the tick. The bridge's lines come at any
 * time, and QEMU likes to hand them over as a timer runs out: the line that lets a key go, or turns
 * the crown on, may come just as the pin changes for the line before. Wherever that is in its work,
 * a tap has to be one press and one release for gpio-keys, the key down for twice its debounce, and
 * a turn all of its detents, no contact sooner after another than a hand has them.
 */
#include "../../ports/mps2/keys.h"
#include "tick.h"

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <stdio.h>
#include <stdlib.h>

#define DEBOUNCE_MS DT_PROP(DT_PARENT(DT_ALIAS(crown_key)), debounce_interval_ms)
#define MS_CYCLES   (CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / MSEC_PER_SEC)
/* Between two contacts of the crown, and what an interrupt may be later than another by */
#define CONTACT_MS  2
#define LATE_CYCLES (MS_CYCLES / 10)

static int presses, releases, detents;

static void on_input(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
	if (evt->type == INPUT_EV_KEY && evt->value)
		presses++;
	else if (evt->type == INPUT_EV_KEY)
		releases++;
	else if (evt->type == INPUT_EV_REL && evt->code == INPUT_REL_WHEEL)
		detents += evt->value;
}

INPUT_CALLBACK_DEFINE(NULL, on_input, NULL);

/* The shortest time between two changes of the pins looked at, in cycles */
static uint32_t changed_at, shortest;

static void on_change(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	uint32_t now = k_cycle_get_32();

	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	shortest = MIN(shortest, now - changed_at);
	changed_at = now;
}

/* Some three instructions n times: finer than k_busy_wait(), whose look at the clock takes more */
static __noinline void spin(int n)
{
	while (n-- > 0)
		arch_nop();
}

static void tap_down(void)
{
	(void)keys_move("side down");
}

static void tap_up(void)
{
	(void)keys_move("side up");
}

static bool tapped(void)
{
	/* The levels, each kept for two debounces, and the last one's debounce */
	k_msleep(5 * DEBOUNCE_MS + 10);
	return presses == 1 && releases == 1 &&
	       shortest + LATE_CYCLES >= 2 * DEBOUNCE_MS * MS_CYCLES;
}

static void turn(void)
{
	keys_turn(1);
}

static bool turned(void)
{
	k_msleep(10 * CONTACT_MS);
	return detents == 2 && shortest + LATE_CYCLES >= CONTACT_MS * MS_CYCLES;
}

/*
 * first(), and then second() so late that the tick after it, in which first()'s pin changes, comes
 * before second() is called, or after each of its instructions, or once it is over. Returns how
 * many of the times done() says no.
 */
static int sweep(const char *what, void (*first)(void), void (*second)(void), bool (*done)(void))
{
	const int turns = 1000;
	uint32_t began, spin_takes, first_takes, second_takes;
	int from, to, wrong = 0;

	/* What each takes, by itself */
	test_next_tick();
	began = k_cycle_get_32();
	spin(turns);
	spin_takes = k_cycle_get_32() - began;
	began = k_cycle_get_32();
	first();
	first_takes = k_cycle_get_32() - began;
	(void)done();
	test_next_tick();
	began = k_cycle_get_32();
	second();
	second_takes = k_cycle_get_32() - began;
	(void)done();
	to = (int)((MS_CYCLES - first_takes) * turns / spin_takes) + 20;
	from = to - (int)(second_takes * turns / spin_takes) - 60;

	for (int n = from; n < to; n++) {
		presses = releases = detents = 0;
		test_next_tick();
		changed_at = k_cycle_get_32() - 1000 * MS_CYCLES;
		shortest = UINT32_MAX;
		first();
		spin(n);
		second();
		if (done())
			continue;
		if (wrong++ < 3)
			printf("%s, %d: %d presses, %d releases, %d detents, %u us between two\n",
			       what, n, presses, releases, detents,
			       shortest / (MS_CYCLES / USEC_PER_MSEC));
	}
	printf("%s: %d of %d wrong\n", what, wrong, to - from);
	return wrong + (to <= from);
}

int main(void)
{
	static const struct gpio_dt_spec key = GPIO_DT_SPEC_GET(DT_ALIAS(down_key), gpios);
	static const struct gpio_dt_spec contacts[] = {
		GPIO_DT_SPEC_GET_BY_IDX(DT_NODELABEL(crown), gpios, 0),
		GPIO_DT_SPEC_GET_BY_IDX(DT_NODELABEL(crown), gpios, 1),
	};
	static struct gpio_callback changes;
	int failures = 0;

	gpio_init_callback(&changes, on_change,
			   BIT(key.pin) | BIT(contacts[0].pin) | BIT(contacts[1].pin));
	failures += gpio_add_callback(key.port, &changes) != 0;
	failures += sweep("a tap", tap_down, tap_up, tapped) != 0;
	failures += sweep("a turn", turn, turn, turned) != 0;
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
	return 0;
}
