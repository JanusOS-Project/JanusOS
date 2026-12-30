/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Wrist gesture stream owned by the health collector.
 */
#ifndef JANUS_HEALTH_WRIST_H
#define JANUS_HEALTH_WRIST_H

#include "health/motion_hw.h"
#include "health/raise.h"

enum wrist_event {
	WRIST_NONE,
	WRIST_RAISE,
	WRIST_LOWER,
	WRIST_TURN, /* the dial has begun to turn toward the wearer, a raise may follow */
	WRIST_TURN_OVER, /* that turn came to nothing */
	WRIST_BACK, /* the raise that lit the screen is undone */
};

struct wrist {
	struct raise raise;
	bool initialized;
	bool raised; /* a raise is about to light the screen, or has lit it */
	bool viewed;
	bool away;
	bool back, back_told;
	uint8_t consecutive;
	uint32_t since_ms;
	uint32_t raised_ms, back_ms;
};

/* A pending lower must be cancelled when the arm is no longer down: neither away from all views nor
 * put back.
 */
bool wrist_away(const struct wrist *w);
/* A gesture is forming. Batches should be short until it is decided. */
bool wrist_following(const struct wrist *w);

/* Return one gesture per confirmed transition. On WRIST_LOWER, since_ms
 * identifies the start of the run of away samples, on WRIST_BACK back_ms the start of the pose. A
 * gap discards both poses. WRIST_BACK is for a look at a watch that nobody used.
 * After WRIST_TURN exactly one of WRIST_RAISE and WRIST_TURN_OVER follows, within
 * RAISE_TURN_MS of samples, also when gestures are disabled or samples were lost.
 * Whoever acts on it needs a limit of its own for a sensor that fails.
 */
enum wrist_event wrist_sample(struct wrist *w, const struct motion_sample *sample, uint32_t ms,
			      bool enabled, bool dark, enum motion_boundary boundary);

/* Start anew with the next sample, as when gestures are disabled for one. */
enum wrist_event wrist_forget(struct wrist *w);

#endif
