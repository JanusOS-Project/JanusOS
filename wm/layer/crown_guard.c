// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Tell a turn of the crown from what a press turns it, see crown_guard.h.
 */
#include "crown_guard.h"

#include <stddef.h>

/* A state in which nothing has been added up yet */
static void enter(struct crown_guard *g, enum crown_state state, uint32_t now)
{
	g->state = state;
	g->since = now;
	g->sum = (struct wm_input){ .kind = WM_INPUT_CROWN_TURN };
	g->top = NULL;
}

/* The contacts so far go on as one, and the turn with them */
static bool let_go(struct crown_guard *g, struct wm_input *out)
{
	*out = g->sum;
	enter(g, CROWN_TURNING, g->since);
	return true;
}

/* How far the crown has turned, either way */
static int turned(const struct crown_guard *g)
{
	return g->sum.phases < 0 ? -g->sum.phases : g->sum.phases;
}

void crown_guard_key(struct crown_guard *g, bool down, uint32_t now)
{
	if (down)
		enter(g, CROWN_DOWN, now);
	else if (g->state == CROWN_DOWN)
		enter(g, CROWN_RELEASED, now);
}

void crown_guard_press(struct crown_guard *g, uint32_t now)
{
	if (g->state != CROWN_DOWN)
		enter(g, CROWN_RELEASED, now);
}

bool crown_guard_turn(struct crown_guard *g, const struct wm_input *ev, const void *top,
		      uint32_t now, struct wm_input *out)
{
	uint32_t pause = now - g->last;
	int before;

	if (g->state == CROWN_DOWN)
		return false;
	g->last = now;
	if (g->state == CROWN_TURNING && pause < CROWN_REST_MS) {
		*out = *ev;
		return true;
	}
	if (g->state == CROWN_TURNING ||
	    (g->state == CROWN_RELEASED && now - g->since >= CROWN_RELEASE_MS))
		enter(g, CROWN_REST, now);
	if (g->state == CROWN_REST || (g->state == CROWN_HELD && g->top != top))
		enter(g, CROWN_HELD, now);
	else if (g->top != top)
		enter(g, CROWN_RELEASED, g->since);
	g->top = top;
	before = turned(g);
	g->sum.steps += ev->steps;
	g->sum.phases += ev->phases;
	/* A detent's contacts are a turn, beside a press too. The steps are none: a finger that
	 * presses can bring the crown over a detent with a single contact */
	if (turned(g) >= WM_CROWN_DETENT)
		return let_go(g, out);
	if (g->state == CROWN_RELEASED)
		return false;
	/* There and back is nothing, and the next contact the first */
	if (turned(g) == 0) {
		enter(g, CROWN_REST, now);
		return false;
	}
	/* Less waits, unless it keeps coming or has waited for long enough */
	if ((now - g->since >= CROWN_ON_MS && turned(g) > before) || crown_guard_wait(g, now) == 0)
		return let_go(g, out);
	return false;
}

int32_t crown_guard_wait(const struct crown_guard *g, uint32_t now)
{
	uint32_t held = now - g->since;

	if (g->state != CROWN_HELD)
		return -1;
	return held < CROWN_HOLD_MS ? (int32_t)(CROWN_HOLD_MS - held) : 0;
}

bool crown_guard_due(struct crown_guard *g, const void *top, uint32_t now, struct wm_input *out)
{
	if (crown_guard_wait(g, now) != 0)
		return false;
	if (g->top != top) {
		enter(g, CROWN_REST, now);
		return false;
	}
	/* The turn has begun only now, and the next contact is part of it */
	g->last = now;
	return let_go(g, out);
}

void crown_guard_dark(struct crown_guard *g)
{
	if (g->state == CROWN_HELD || g->state == CROWN_TURNING)
		enter(g, CROWN_REST, g->since);
	else
		enter(g, g->state, g->since);
}
