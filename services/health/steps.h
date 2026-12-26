/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Per-stream filter and step state for the health service.
 */
#ifndef JANUS_HEALTH_STEPS_H
#define JANUS_HEALTH_STEPS_H

#include "health/motion_hw.h"
#include "health/walk.h"
#include <stepcount.h>

struct step_stream {
	struct stepcount state;
	struct walk walk;
	int32_t sum[3];
	uint8_t used;
	/* Steps since the stream started; their day is activity.c's business */
	uint32_t total;
	/*
	 * How long there was a walk since then, up to its last sign, and how long there has been
	 * none since: a pause that the walk outlives belongs to it, as its steps do
	 */
	uint32_t walked_ms;
	uint16_t pause_ms;
};

/*
 * The steps these samples confirm; walked_ms goes on with them. The first of a walk come together,
 * once it is one, so they may be as old as WALK_HELD looks of 0.96 s. A gap ends the stream: what
 * was not confirmed is dropped. Start with zeroed storage.
 */
unsigned steps_feed(struct step_stream *s, const struct motion_sample *samples, unsigned count,
		    bool gap);
#endif
