// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Find raises on a dark screen and lowerings on a lit one in the watch's samples.
 */
#include "health/wrist.h"

#define VIEW_STABLE_MS	60U
#define LOWER_STABLE_MS 200U
#define BACK_STABLE_MS	300U
#define STILL_MG	250
#define LIGHT_MS	1000U /* a raise has lit the screen by then, or does not */

/* The poses in which the dial may be read once the screen is lit. Each has up in one direction, in
 * Q14, or not far from it: squares of cosines in Q24. The one of a raise is all that lights the
 * screen, so that no raise ends in a pose that is away.
 */
static const struct {
	int16_t y, z;
	uint32_t in, away;
} views[] = {
	{ 0, 16384, 11257681, 6931942 }, /* level: within 35 degrees, away from 50 */
	{ -9397, 13421, 8388608, 5519534 }, /* a raise: 45 and 55 */
	{ 11585, 11585, 13780701, 9845274 }, /* pitched by 45 the other way: 25 and 40 */
};

bool wrist_away(const struct wrist *w)
{
	return w->away || w->back;
}

bool wrist_following(const struct wrist *w)
{
	return w->consecutive || (w->back && !w->back_told) || raise_following(&w->raise);
}

/* Whether the dial is in one of the views. Sets w->away if it is clearly outside all. */
static bool look(struct wrist *w, const struct motion_sample *s)
{
	const uint64_t whole =
		(uint32_t)(s->x * s->x) + (uint32_t)(s->y * s->y) + (uint32_t)(s->z * s->z);
	bool in = false;

	w->away = true;
	for (unsigned i = 0; i < sizeof(views) / sizeof(views[0]); i++) {
		/* The sensor uses +/-4 g. */
		int32_t along = (s->y * views[i].y + s->z * views[i].z) / 16384;
		uint64_t part;

		if (along <= 0)
			continue;
		part = (uint64_t)(uint32_t)(along * along) << 24;
		in |= part >= whole * views[i].in;
		w->away &= part <= whole * views[i].away;
	}
	return in;
}

static enum wrist_event lit_sample(struct wrist *w, const struct motion_sample *s, uint32_t ms,
				   bool in)
{
	const uint32_t low = 1000 - STILL_MG;
	const uint32_t high = 1000 + STILL_MG;
	const uint32_t mag2 =
		(uint32_t)(s->x * s->x) + (uint32_t)(s->y * s->y) + (uint32_t)(s->z * s->z);
	unsigned duration = w->viewed ? LOWER_STABLE_MS : VIEW_STABLE_MS;
	bool pose = w->viewed ? w->away : in;

	if (!pose || mag2 < low * low || mag2 > high * high) {
		w->consecutive = 0;
		return WRIST_NONE;
	}
	if (!w->consecutive)
		w->since_ms = ms;
	if (++w->consecutive <= duration / MOTION_SAMPLE_MS)
		return WRIST_NONE;
	w->consecutive = 0;
	w->viewed = !w->viewed;
	return w->viewed ? WRIST_NONE : WRIST_LOWER;
}

/* Once for each time the dial is put back */
static bool put_back(struct wrist *w, uint32_t ms)
{
	bool before = w->back;

	w->back = w->raised && raise_undone(&w->raise);
	if (w->back && !before) {
		w->back_ms = ms;
		w->back_told = false;
	}
	if (!w->back || w->back_told || ms - w->back_ms < BACK_STABLE_MS)
		return false;
	w->back_told = true;
	return true;
}

enum wrist_event wrist_forget(struct wrist *w)
{
	w->initialized = false;
	return raise_forget(&w->raise) ? WRIST_TURN_OVER : WRIST_NONE;
}

enum wrist_event wrist_sample(struct wrist *w, const struct motion_sample *s, uint32_t ms,
			      bool enabled, bool dark, enum motion_boundary boundary)
{
	static const enum wrist_event events[] = {
		[RAISE_NONE] = WRIST_NONE,
		[RAISE_TURN] = WRIST_TURN,
		[RAISE_TURN_OVER] = WRIST_TURN_OVER,
		[RAISE_FOUND] = WRIST_RAISE,
	};
	bool first = !w->initialized || boundary == MOTION_RESET;
	enum wrist_event event, lower = WRIST_NONE;
	bool in;

	if (!enabled)
		return wrist_forget(w);
	if (first)
		w->viewed = w->raised = w->back = false;
	if (first || dark || boundary == MOTION_RESUME)
		w->consecutive = 0;
	w->initialized = true;
	in = look(w, s);
	event = events[raise_feed(&w->raise, s, ms, dark, boundary)];
	if (dark) {
		if (event == WRIST_RAISE)
			w->raised_ms = ms;
		w->raised = event == WRIST_RAISE || (w->raised && ms - w->raised_ms < LIGHT_MS);
		/* Who raised the wrist had the dial in view, however soon the arm goes down. */
		w->viewed = w->raised;
		w->back = false;
	} else {
		bool back = put_back(w, ms);

		lower = lit_sample(w, s, ms, in);
		if (!lower && back)
			lower = WRIST_BACK;
	}
	/* Never both: a turn ends with the first lit sample, a lowering takes longer. */
	return lower ? lower : event;
}
