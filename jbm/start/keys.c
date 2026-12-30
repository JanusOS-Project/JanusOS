// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The menu's keys at power-on, see keys.h, from Zephyr's input events: the crown is
 * INPUT_KEY_ENTER, the down key INPUT_KEY_1, as gpio-keys reports them. Their state is kept here
 * as the events come, from every input device. On the watch gpio-keys polls the keys (the JBM's
 * overlay): the first poll runs one debounce interval after the driver starts, on the system work
 * queue, and its events reach here on the input thread. Any press, or a turn of the crown, tells
 * the screen somebody is there.
 *
 * Both held while a client is asked about let it in, for a watch whose screen does not take a
 * touch, or shows nothing. Whoever does it holds the watch. It cannot be meant for another question
 * than the one there is: both have to be let go once it is asked, as they are held to open the
 * menu, too.
 */
#include "jbm/start/keys.h"

#include "jbm/front/ui.h"
#include "jbm/session/view.h"
#include "jbm/start/power.h"

#include <zephyr/devicetree.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>

/*
 * How long keys_watch() waits for the first poll: the gpio-keys node's debounce interval twice,
 * the second for the work queue and the input thread to get to it. A board without the keys waits
 * for nothing.
 */
#define KEYS_NODE DT_PARENT(DT_ALIAS(crown_key))
#define FIRST_POLL_MS                                    \
	COND_CODE_1(DT_NODE_EXISTS(DT_ALIAS(crown_key)), \
		    (2 * DT_PROP(KEYS_NODE, debounce_interval_ms)), (0))

/* How long both are held to let a client in */
#define ALLOW_MS 1000

static volatile bool s_crown;
static volatile bool s_down;
/* Both held together at some moment since JBM started */
static volatile bool s_held;
/* A client is asked about, and neither was held at some moment since */
static volatile bool s_asked, s_free;

/* On the system work queue */
static void allow(struct k_work *work)
{
	ARG_UNUSED(work);
	if (!s_asked || !s_free || !s_crown || !s_down)
		return;
	session_answer(JBM_ALLOW);
	power_vibrate();
}

static K_WORK_DELAYABLE_DEFINE(s_allow, allow);

/* On the input thread */
static void on_input(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
	if (evt->type == INPUT_EV_REL || (evt->type == INPUT_EV_KEY && evt->value != 0))
		ui_touched();
	if (evt->type != INPUT_EV_KEY)
		return;
	if (evt->code == INPUT_KEY_ENTER)
		s_crown = evt->value != 0;
	else if (evt->code == INPUT_KEY_1)
		s_down = evt->value != 0;
	else
		return;
	if (!s_crown && !s_down)
		s_free = true;
	if (s_crown && s_down) {
		s_held = true;
		if (s_asked && s_free)
			(void)k_work_schedule(&s_allow, K_MSEC(ALLOW_MS));
	} else {
		(void)k_work_cancel_delayable(&s_allow);
	}
}

INPUT_CALLBACK_DEFINE(NULL, on_input, NULL);

bool keys_crown(void)
{
	return s_crown;
}

void keys_client(bool asked)
{
	s_free = !s_crown && !s_down;
	s_asked = asked;
	(void)k_work_cancel_delayable(&s_allow);
}

void keys_watch(void)
{
	k_msleep(FIRST_POLL_MS);
}

bool keys_menu(void)
{
	return s_held || (s_crown && s_down);
}
