// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A position that follows the crown (gui/follow.h), in integers: a critically damped spring, the
 * quickest way to arrive without passing the target, whose time constant follows the pace of the
 * turn.
 */
#include "gui/follow.h"

#include <stdlib.h>

/* Contacts in a detent */
#define DETENT 4
/* So many time constants bring the spring to within 2 percent: it has arrived, to the eye */
#define CONSTANTS 6
#define STEP_MS	  4
/* From one detent to the next: as a turn begins, before it has any, and the longest a pause in a
 * turn is taken for, which a detent may be a quarter late to */
#define FIRST_MS   150
#define LONGEST_MS (GUI_FOLLOW_OVER_MS * 4 / 5)
/* The spring's own numbers have 16 bits after the point */
#define ONE16 65536

void gui_follow_set(struct gui_follow *f, int32_t pos)
{
	*f = (struct gui_follow){ .pos = pos, .target = pos };
}

static void go(struct gui_follow *f, int32_t target, uint32_t now)
{
	if (!f->running)
		f->last = now;
	f->target = target;
	f->running = true;
}

/* The turn goes on: how long its detents take, half of it by the last one. A detent is timed from
 * one contact to the fourth after it, wherever in it that is: whether its contacts come together
 * or evenly spaced, one by one or several at once, does not matter. */
static void measure(struct gui_follow *f, int phases, uint32_t now)
{
	uint32_t took = now - f->detent;
	int detents;

	/* A new turn, or one that goes the other way, starts over from the pace it had */
	if (!f->period || now - f->contact > 2 * LONGEST_MS || (phases > 0) != (f->way > 0)) {
		f->period = f->period && now - f->contact <= 2 * LONGEST_MS ? f->period : FIRST_MS;
		f->detent = now;
		f->contacts = 0;
		f->way = phases > 0 ? 1 : -1;
		return;
	}
	f->contacts += (uint8_t)(abs(phases) > 200 ? 200 : abs(phases));
	detents = f->contacts / DETENT;
	if (!detents)
		return;
	took /= (unsigned)detents;
	if (took > LONGEST_MS)
		took = LONGEST_MS;
	f->period = (uint16_t)((f->period + took + 1) / 2);
	f->contacts %= DETENT;
	f->detent = now;
}

void gui_follow_turn(struct gui_follow *f, int32_t target, int phases, uint32_t now)
{
	measure(f, phases, now);
	f->contact = now;
	go(f, target, now);
}

void gui_follow_aim(struct gui_follow *f, int32_t target, uint32_t now)
{
	/* No detent is to come */
	f->contact = now - 2 * LONGEST_MS;
	go(f, target, now);
}

/* The next detent is overdue by a quarter: nothing to wait for. The time is before the last contact
 * in the steps up to one that came since the last frame */
static bool overdue(const struct gui_follow *f, uint32_t now)
{
	return (int)(now - f->contact) > f->period + f->period / 4;
}

bool gui_follow_turning(const struct gui_follow *f, uint32_t now)
{
	return f->period && !overdue(f, now);
}

/* The time constant now, in ms */
static int constant(const struct gui_follow *f, const struct gui_follow_pace *pace)
{
	int ms = f->period * pace->share / 100;

	if (overdue(f, f->last) || ms < pace->least)
		ms = pace->least;
	if (ms > pace->most)
		ms = pace->most;
	return ms > CONSTANTS ? ms / CONSTANTS : 1;
}

/* One step of the spring, exact for its length but for the exponential, a series that is off by
 * less than 1 in 1000 up to a whole time constant */
static void spring(struct gui_follow *f, int constant_ms)
{
	int64_t q = (int64_t)STEP_MS * ONE16 / constant_ms;
	int64_t q2 = q * q / ONE16;
	int64_t left =
		(int64_t)ONE16 * ONE16 / (ONE16 + q + q2 * 48 / 100 + q2 * q / ONE16 * 235 / 1000);
	int64_t away = (int64_t)(f->pos - f->target) * (ONE16 / GUI_FOLLOW_ONE);
	int64_t moved = ((int64_t)f->speed + away / constant_ms) * STEP_MS;

	f->speed = (int32_t)((f->speed - moved / constant_ms) * left / ONE16);
	away = (away + moved) * left / ONE16;
	f->pos = f->target + (int32_t)(away / (ONE16 / GUI_FOLLOW_ONE));
}

bool gui_follow_step(struct gui_follow *f, const struct gui_follow_pace *pace, uint32_t now)
{
	uint32_t behind = now - f->last;

	if (!f->running)
		return false;
	if (behind > 512) {
		gui_follow_set(f, f->target);
		return false;
	}
	for (; behind >= STEP_MS; behind -= STEP_MS) {
		int32_t from = f->pos - f->target;

		f->last += STEP_MS;
		spring(f, constant(f, pace));
		/* Within an eighth of a unit and slow, or past the target by its rounding */
		if ((abs(f->pos - f->target) <= GUI_FOLLOW_ONE / 8 && abs(f->speed) < ONE16 / 64) ||
		    (from > 0 && f->pos < f->target && f->speed <= 0) ||
		    (from < 0 && f->pos > f->target && f->speed >= 0)) {
			f->pos = f->target;
			f->speed = 0;
			f->running = false;
			return false;
		}
	}
	return true;
}

int32_t gui_follow_ahead(const struct gui_follow *f, unsigned ms)
{
	int64_t to = f->pos + (int64_t)f->speed * (int64_t)ms / (ONE16 / GUI_FOLLOW_ONE);

	if (!f->running)
		return f->pos;
	if (f->speed > 0 && f->pos <= f->target && to > f->target)
		return f->target;
	if (f->speed < 0 && f->pos >= f->target && to < f->target)
		return f->target;
	return (int32_t)to;
}
