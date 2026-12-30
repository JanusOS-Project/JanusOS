// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The hand on the crown and the keys. The board has them on an emulated GPIO port, wired as on the
 * watch (boards/janus/janus-sim.dtsi), and this moves the pins: a key's level, and the crown's two
 * contacts one after the other through a detent. From there on it is the firmware's own way, the
 * interrupts, the debounce of gpio-keys and the crown's driver, Zephyr's input events, and what the
 * program does with them: ports/port_default.c in JanusOS, jbm/start/keys.c in JBM.
 *
 * The bridge's lines come in as fast as the GUI thread reads them, and faster than a hand. The
 * contacts follow each other in the time a quick turn takes, and a key keeps each level for longer
 * than the debounce, so that a press and its release that come in one turn of the loop are still a
 * press.
 */
#include "keys.h"

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <stdio.h>
#include <string.h>

/* Four contacts are a detent: 125 detents a second, more than a hand turns */
#define CONTACT_MS 2
#define KEY_MS	   (2 * DT_PROP(DT_PARENT(DT_ALIAS(crown_key)), debounce_interval_ms))

static void next_level(struct k_timer *timer);
static void next_contact(struct k_timer *timer);

/* Each runs out once its key's pin has had its level for long enough */
static K_TIMER_DEFINE(s_crown_kept, next_level, NULL);
static K_TIMER_DEFINE(s_side_kept, next_level, NULL);

static struct key {
	const char *name;
	struct gpio_dt_spec pin;
	struct k_timer *kept;
	/* The pin's level, whether kept still runs for it, and how many times it has to change */
	bool down, keeps;
	unsigned int changes;
} s_keys[] = {
	{
		.name = "crown",
		.pin = GPIO_DT_SPEC_GET(DT_ALIAS(crown_key), gpios),
		.kept = &s_crown_kept,
	},
	{
		.name = "side",
		.pin = GPIO_DT_SPEC_GET(DT_ALIAS(down_key), gpios),
		.kept = &s_side_kept,
	},
};

static const struct gpio_dt_spec s_contacts[] = {
	GPIO_DT_SPEC_GET_BY_IDX(DT_NODELABEL(crown), gpios, 0),
	GPIO_DT_SPEC_GET_BY_IDX(DT_NODELABEL(crown), gpios, 1),
};
static K_TIMER_DEFINE(s_turning, next_contact, NULL);
/* Contacts still to come, signed, where in a detent the crown is, 0 at rest, and if it turns */
static int s_left;
static unsigned int s_phase;
static bool s_turns;
/*
 * The lines come on the GUI thread, the timers in interrupts. A line starts a timer only if it
 * finds under the lock that none runs. If it asked the timer instead, that could run out between
 * the answer and the start, which then cut short the level just set: a press too short for the
 * debounce.
 */
static struct k_spinlock s_lock;

static void next_level(struct k_timer *timer)
{
	struct key *key = timer == &s_crown_kept ? &s_keys[0] : &s_keys[1];
	bool change = false, down = false;

	K_SPINLOCK(&s_lock) {
		if (key->changes) {
			key->changes--;
			key->down = !key->down;
			change = true;
			down = key->down;
		} else {
			key->keeps = false;
		}
	}
	if (!change)
		return;
	k_timer_start(key->kept, K_MSEC(KEY_MS), K_NO_WAIT);
	(void)gpio_emul_input_set_dt(&key->pin, down != !!(key->pin.dt_flags & GPIO_ACTIVE_LOW));
}

bool keys_move(const char *args)
{
	char name[8], how[8], more[2];
	bool down, start = false;

	if (sscanf(args, "%7s %7s %1s", name, how, more) != 2)
		return false;
	down = !strcmp(how, "down");
	if (!down && strcmp(how, "up"))
		return false;
	for (size_t i = 0; i < ARRAY_SIZE(s_keys); i++) {
		struct key *key = &s_keys[i];

		if (strcmp(name, key->name))
			continue;
		K_SPINLOCK(&s_lock) {
			/* What it is once all that waits has been done */
			if (down != (key->down ^ (key->changes & 1)))
				key->changes++;
			start = key->changes && !key->keeps;
			key->keeps |= start;
		}
		if (start)
			k_timer_start(key->kept, K_NO_WAIT, K_NO_WAIT);
		return true;
	}
	return false;
}

static void next_contact(struct k_timer *timer)
{
	/* The two contacts through a detent forwards, from rest: bit 0 is the first one's */
	static const uint8_t levels[] = { 3, 2, 0, 1 };
	uint8_t now = 0;
	bool moved = false;

	K_SPINLOCK(&s_lock) {
		if (s_left) {
			int way = s_left > 0 ? 1 : -1;

			s_left -= way;
			s_phase = (s_phase + (unsigned int)way) % ARRAY_SIZE(levels);
			moved = true;
		} else {
			s_turns = false;
		}
		now = levels[s_phase];
	}
	if (!moved) {
		k_timer_stop(timer);
		return;
	}
	(void)gpio_emul_input_set_masked(
		s_contacts[0].port, BIT(s_contacts[0].pin) | BIT(s_contacts[1].pin),
		(now & 1 ? BIT(s_contacts[0].pin) : 0) | (now & 2 ? BIT(s_contacts[1].pin) : 0));
}

void keys_turn(int detents)
{
	bool start = false;

	/* No line turns it for longer than a second. Whole detents: it always comes to rest */
	detents = CLAMP(detents, -100, 100);
	K_SPINLOCK(&s_lock) {
		s_left += 4 * detents;
		start = s_left && !s_turns;
		s_turns |= start;
	}
	if (start)
		k_timer_start(&s_turning, K_NO_WAIT, K_MSEC(CONTACT_MS));
}
