/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The time of a heart that beats: where in its beat it is, and how large.
 *
 * Arithmetic only: it draws nothing, allocates nothing and asks no clock. What counts is how much
 * of a beat has passed, not how long it has lasted: another rate goes on from there, faster or
 * slower. So none is left out, none comes twice, and nothing jumps, whenever the rate changes and
 * however late a frame is.
 */
#ifndef GUI_HEARTBEAT_H
#define GUI_HEARTBEAT_H

#include <stdbool.h>
#include <stdint.h>

/** A whole beat, and a heart as large as it gets. */
#define HEARTBEAT_ONE 65536
/** How much of a beat it takes to swell. */
#define HEARTBEAT_FULL (HEARTBEAT_ONE * 16 / 100)
/** When in its beat it has shrunk again. It rests until the next. */
#define HEARTBEAT_REST (HEARTBEAT_ONE * 54 / 100)

/** A heart, initialized to zero: it is at rest. */
struct heartbeat {
	/** When the rate was last set, by the caller's clock in ms, and where its beat was. */
	uint32_t since, phase;
	/** Beats a minute, 0 at rest. */
	uint16_t rate;
	/** It stops with the end of this beat. */
	bool last;
};

/** A moment of it. */
struct heartbeat_now {
	/** Where in its beat it is, 0 to less than #HEARTBEAT_ONE, and beats that have ended since
	 * the rate was last set. */
	uint32_t phase, beats;
	/** How large it is, 0 at rest to #HEARTBEAT_ONE. */
	int32_t swell;
	/** In how many ms it has begun to swell, at least 1. 0: it rests not now, or for good. */
	uint32_t rest_ms;
	/** Whether it beats at all. */
	bool beats_on;
};

/**
 * @brief Give a heart another rate from now on.
 *
 * One at rest begins with a beat at once. One that is to rest first ends the beat it is in.
 *
 * @param h    The heart.
 * @param now  The time in ms, which may wrap around.
 * @param rate Beats a minute, 0 to rest.
 */
void heartbeat_set(struct heartbeat *h, uint32_t now, uint16_t rate);

/**
 * @brief Tell where a heart is.
 *
 * @param h   The heart.
 * @param now The time in ms, no earlier than that of the last heartbeat_set() and less than an hour
 *            later at any rate there is.
 * @return The moment.
 */
struct heartbeat_now heartbeat_at(const struct heartbeat *h, uint32_t now);

#endif /* GUI_HEARTBEAT_H */
