// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The pulses felt as something on the screen passes its marks (gui/ticks.h).
 */
#include "gui/ticks.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"

#include <string.h>

/* The least time from one pulse to the next, a little over the service's own, so that it drops
 * none: which one is left out is decided here */
#define GAP_MS CONFIG_JANUS_GUI_TICK_GAP_MS

/* Fire and forget: nothing waits for the service, and a system without one hears nothing */
static void pulse(struct gui_ticks *t, const char *pattern, uint32_t now)
{
	struct dc_haptics_play a = { .at_ms = now };

	strcpy(a.pattern, pattern);
	(void)dc_call(&dc_haptics_play, &a, sizeof(a), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);
	t->pulsed = now;
	t->felt = true;
}

void gui_ticks_start(struct gui_ticks *t, int32_t mark)
{
	t->mark = mark;
	t->end = 0;
}

void gui_ticks_pass(struct gui_ticks *t, int32_t mark, uint32_t now)
{
	if (mark == t->mark)
		return;
	t->mark = mark;
	t->end = 0;
	/* The first mark after a pulse that the motor can tell from it: at an even speed that is
	 * every so many marks */
	if (!t->felt || now - t->pulsed >= GAP_MS)
		pulse(t, "detent", now);
}

void gui_ticks_end(struct gui_ticks *t, int end, uint32_t now)
{
	if (t->end == end)
		return;
	t->end = (int8_t)end;
	pulse(t, "edge", now);
}
