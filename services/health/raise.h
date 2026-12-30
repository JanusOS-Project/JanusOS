/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Judge a turn of the dial toward the wearer by the whole turn, from gravity alone.
 */
#ifndef JANUS_HEALTH_RAISE_H
#define JANUS_HEALTH_RAISE_H

#include "health/motion_hw.h"

enum raise_event {
	RAISE_NONE,
	RAISE_TURN, /* the dial is about to come into view */
	RAISE_TURN_OVER, /* that turn came to nothing */
	RAISE_FOUND,
};

/* Which way is up, in the axes of the watch. The length is 1 << 14. */
struct raise_up {
	int16_t x, y, z;
};

struct raise {
	struct motion_sample last[4];
	struct raise_up up[4]; /* from the four samples up to each of the last four */
	struct motion_sample mean[4]; /* of four samples each, 80 ms apart */
	struct raise_up held[16]; /* from four of these means, 80 ms apart */
	struct raise_up from, top; /* where the last raise began, and the highest pose since */
	uint32_t moved; /* how much the arm turned lately */
	uint32_t arrived[3]; /* when the dial came into view, the latest first */
	uint32_t ms;
	uint32_t turn_ms;
	uint8_t samples, means, arrivals, steady;
	bool started, in_view, turned, turning, told, undone;
};

/* After RAISE_TURN either RAISE_FOUND or RAISE_TURN_OVER follows within this much sampled time.
 * It is less than the rest after which the collector stops the stream.
 */
#define RAISE_TURN_MS 1000U

/* Forget the stream. True if a turn was announced and has now come to nothing. */
bool raise_forget(struct raise *r);

/* The wearer is up: take the arm to be in use as in daily life, however long it lay before. */
void raise_awake(struct raise *r);

/* Whether a raise may follow soon, so that samples should not wait long in a batch. */
bool raise_following(const struct raise *r);

/* Whether the dial is back where the last raise found it, or lies flat after it was up. Told of the
 * last sample, on a lit screen. It means nothing if that raise did not light it.
 */
bool raise_undone(const struct raise *r);

/* Take the next sample. A turn that is too quick to foresee gives RAISE_FOUND alone. */
enum raise_event raise_feed(struct raise *r, const struct motion_sample *s, uint32_t ms, bool dark,
			    enum motion_boundary boundary);

#endif
