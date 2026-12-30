/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the motion consumer sees and what comes of it, for those who write it down: the replay and
 * the recording (docs/architecture/motion-recording.md). Inside services/ only, and in the host's
 * build of the replay.
 */
#ifndef JANUS_HEALTH_OUTCOME_H
#define JANUS_HEALTH_OUTCOME_H

#include "health/motion_hw.h"

/* Kept in recordings: a new one goes at the end */
enum outcome_kind {
	OUTCOME_RESET, /* these two are a watcher's own, from the boundary of a batch */
	OUTCOME_RESUME,
	OUTCOME_WRIST, /* gestures are on, value 1, or off, from this batch on */
	OUTCOME_SCREEN, /* the screen is on or off, extra: the uptime of the change */
	OUTCOME_RAISE,
	OUTCOME_LOWER, /* extra: the uptime of the first sample away. value: 1 if put back */
	OUTCOME_CANCEL,
	OUTCOME_STEPS, /* value steps, at the last sample of the batch that confirmed them */
	OUTCOME_TURN, /* the dial turns toward the eyes, value 1, or that came to nothing, 0 */
	OUTCOME_WORN, /* the watch has left the charger, value 1, for this batch and on */
};

/* All on the collector's thread */
struct outcome_watcher {
	/* A batch, before the consumer has it */
	void (*batch)(const struct motion_sample *samples, unsigned count, uint32_t first,
		      enum motion_boundary boundary);
	/* What it saw or gave; ms is an uptime */
	void (*tell)(enum outcome_kind kind, uint32_t ms, uint16_t value, uint32_t extra);
	/* What it was told of the wrist and the screen; -1 to be told with the next batch */
	int wrist, screen;
	struct outcome_watcher *next;
};

/* Called once, before the collector starts: 0, or -1 */
int outcome_start(void);

/* Called before the collector starts. w stays. */
void outcome_watch(struct outcome_watcher *w);

/* The collector's sink in place of motion_consume(), which it calls: see motion_sink_t */
bool outcome_consume(const struct motion_sample *samples, unsigned count, uint32_t first,
		     enum motion_boundary boundary);

/* So many steps were counted just now, on the collector's thread from motion_consume() */
void outcome_steps(uint32_t steps);

/* The watch has left the charger, seen with the batch whose first sample is at ms. As above */
void outcome_worn(uint32_t ms);

#endif
