/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Whether somebody walks: the gate between the step counter, which counts the strokes of any
 * movement, and the day's steps. docs/architecture/services.md, "Steps".
 */
#ifndef JANUS_HEALTH_WALK_H
#define JANUS_HEALTH_WALK_H

#include <stdbool.h>
#include <stdint.h>

/* Readings of the acceleration looked at together, 12.5 a second: 5.12 s */
#define WALK_WINDOW 64U
/*
 * Looks, one every 0.96 s, that steps wait for a walk to be confirmed or to go on. A walk is
 * confirmed 6 to 7 s after its first step at best, and the first steps of many are less regular.
 */
#define WALK_HELD 11U
/* Readings that have shown a walk by the time it is confirmed: 6.1 s */
#define WALK_CONFIRM 76U

/* What is remembered of one stream. Start with zeroed storage, again after every gap. */
struct walk {
	/* The magnitude of the acceleration, 1024 is 1 g. The oldest is at ring[at] once full */
	int16_t ring[WALK_WINDOW];
	uint8_t at, filled;
	/* Readings since the last look */
	uint8_t used;
	/* Looks in a row that showed a walk, and looks since the last that did */
	uint8_t run, since;
	/* Steps that may not be any, by the look they came before, the newest first */
	uint8_t held[WALK_HELD];
	bool walking;
};

/*
 * One reading, as the square of its magnitude with 8192 for 1 g, and the steps the counter found
 * with it. Returns the steps that are now known to belong to a walk: those of the seconds before
 * come together with its confirmation, later ones at once.
 */
unsigned walk_feed(struct walk *w, uint32_t squared, unsigned steps);

#endif
