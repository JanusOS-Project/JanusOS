/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Which contacts of the crown are a turn, and which a finger's that presses it. That finger turns
 * the crown a little before the press is seen, while it holds the key down, and as it lets go.
 *
 * The rules alone (docs/architecture/input.md, "A turn that belongs to a press"). The caller,
 * wm_input() (input.c), gives the time with every call, in ms of a clock that may wrap, and hands
 * on what comes out.
 */
#ifndef WM_LAYER_CROWN_GUARD_H
#define WM_LAYER_CROWN_GUARD_H

#include "wm/input.h"

#include <stdint.h>

/* Measured on a watch as it is worn (docs/architecture/input.md has the numbers). All in ms. */

/* How long less than a detent waits for a press, from its first contact on: a finger that is about
 * to press turns the crown by one to three contacts at once and is then still, for up to 314 until
 * the key is down. */
#define CROWN_HOLD_MS 350
/* From how long after its first contact on one more the same way shows a turn that goes on, which
 * then waits no longer. The contacts of a finger that is about to press were over within 39, to
 * which comes the time from one poll of the port to the next: 10, and a frame's while one is
 * drawn. */
#define CROWN_ON_MS 70
/* How long after its last contact a turn is over, so that the next contacts wait again. Between two
 * contacts of a turn were up to 182, and from its last to the first of a finger that came to press
 * 323 and more. */
#define CROWN_REST_MS 300
/* How long after a press, and after the key has come up again, less than a detent is the finger's:
 * until it has let go of the crown. That took it up to 121, and no turn began before 240. */
#define CROWN_RELEASE_MS 200

enum crown_state {
	CROWN_REST, /* Nothing is going on */
	CROWN_HELD, /* The first contacts wait */
	CROWN_TURNING, /* A turn is going on */
	CROWN_DOWN, /* The key is down */
	CROWN_RELEASED, /* It was pressed, or has come up, a moment ago */
};

/* All 0 is at rest */
struct crown_guard {
	enum crown_state state;
	/* HELD: when the first contact came. RELEASED: when the key was pressed or came up */
	uint32_t since;
	/* When the last contact came, or later, when those that waited went on */
	uint32_t last;
	/* HELD and RELEASED: the contacts so far, and what was on top as they began. HELD: never
	 * nothing */
	struct wm_input sum;
	const void *top;
};

/* The key went down or came up */
void crown_guard_key(struct crown_guard *g, bool down, uint32_t now);

/* A press was told, whether or not the key was */
void crown_guard_press(struct crown_guard *g, uint32_t now);

/* The crown turned by ev with top on top. True if a turn is to go there now: *out, which is ev or
 * what waited with it */
bool crown_guard_turn(struct crown_guard *g, const struct wm_input *ev, const void *top,
		      uint32_t now, struct wm_input *out);

/* How long until crown_guard_due() is to be asked, in ms; negative if nothing waits */
int32_t crown_guard_wait(const struct crown_guard *g, uint32_t now);

/* Whether what waited is to go on now, to top: *out. False too if it is not time yet, or if it was
 * for another than top, and is then dropped */
bool crown_guard_due(struct crown_guard *g, const void *top, uint32_t now, struct wm_input *out);

/* The screen is dark: nothing that waited goes on, and no turn */
void crown_guard_dark(struct crown_guard *g);

#endif /* WM_LAYER_CROWN_GUARD_H */
