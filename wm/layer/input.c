// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The crown's events on their way from the port to the layer on top, past the rules that keep a
 * finger's press from turning anything (crown_guard.h). The time is LVGL's tick, as the timer that
 * ends a wait goes by it.
 */
#include "input.h"
#include "crown_guard.h"
#include "../usage/usage.h"
#include "gui/gui.h"
#include "wm/layer.h"

static struct crown_guard s_guard;
/* Ends a wait. There only while contacts wait, so that an idle watch is never woken for it */
static lv_timer_t *s_wait;

static bool deliver(const struct wm_input *ev)
{
	wm_usage_input(ev);
	return layer_input(ev);
}

static void waited(lv_timer_t *timer);

/* The timer as the guard is by now: for what is left of a wait, or none. Without memory for it the
 * contacts go on with the next one */
static void time_wait(void)
{
	int32_t left = crown_guard_wait(&s_guard, lv_tick_get());

	if (left < 0) {
		if (s_wait != NULL)
			lv_timer_delete(s_wait);
		s_wait = NULL;
	} else if (s_wait == NULL) {
		s_wait = lv_timer_create(waited, (uint32_t)left, NULL);
	} else {
		lv_timer_set_period(s_wait, (uint32_t)left);
		lv_timer_reset(s_wait);
	}
}

static void waited(lv_timer_t *timer)
{
	struct wm_input turn;
	bool due = crown_guard_due(&s_guard, layer_top(), lv_tick_get(), &turn);

	(void)timer;
	time_wait();
	if (due)
		deliver(&turn);
}

bool wm_input(const struct wm_input *ev)
{
	uint32_t now = lv_tick_get();
	struct wm_input turn;

	if (ev->kind == WM_INPUT_CROWN_PRESS)
		crown_guard_press(&s_guard, now);
	else if (ev->kind == WM_INPUT_CROWN_TURN)
		ev = crown_guard_turn(&s_guard, ev, layer_top(), now, &turn) ? &turn : NULL;
	time_wait();
	return ev != NULL && deliver(ev);
}

void wm_crown_key(bool down)
{
	crown_guard_key(&s_guard, down, lv_tick_get());
	time_wait();
}

void input_dark(void)
{
	crown_guard_dark(&s_guard);
	time_wait();
}
