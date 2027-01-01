/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The time of a breathing session: from the ms since its start to what is seen and felt.
 *
 * Arithmetic only: it draws nothing, allocates nothing and keeps no state. What is on the screen,
 * the words and the pulses all come from these functions, so that they cannot drift apart, and a
 * frame that comes late is where it belongs (docs/architecture/breathing.md).
 *
 * A session is some seconds to become still, then breaths of the same length, #BREATHS_A_MINUTE
 * to a minute, each breathing in and then out. How far the flower is open runs on the curve
 * 6t^5 - 15t^4 + 10t^3 both ways, whose speed and acceleration are 0 at its ends: nothing jerks
 * where one turns into the other.
 */
#ifndef GUI_BREATH_H
#define GUI_BREATH_H

#include <stdbool.h>
#include <stdint.h>

/** Breaths in a minute: one lasts 60/7 s, which is no whole number of ms. */
#define BREATHS_A_MINUTE 7
/** How long breathing in takes, in ms; breathing out is the rest of the breath. */
#define BREATH_IN_MS 4000
/** The time to become still, before the first breath, in ms. */
#define BREATH_LEAD_MS 2600
/** A whole one: the flower fully open. */
#define BREATH_ONE 65536
/** How far open a flower at rest is, where no session runs. */
#define BREATH_REST_OPEN (BREATH_ONE * 72 / 100)
/** Circles of the flower. */
#define BREATH_PETALS 6

/** What the wearer does. */
enum breath_phase {
	/** Becomes still. */
	BREATH_BEFORE,
	/** Breathes in. */
	BREATH_IN,
	/** Breathes out. */
	BREATH_OUT,
	/** The session is over. */
	BREATH_OVER,
};

/** A moment of a session. */
struct breath {
	enum breath_phase phase;
	/** Breaths that have ended. */
	uint32_t done;
	/** How long the phase has gone on, and how long it still will, in ms; 0 and 0 when over. */
	uint32_t gone_ms, left_ms;
	/** How far open the flower is, 0 to #BREATH_ONE. */
	int32_t open;
	/** How much of the way from its place at rest to the middle is left, 0 to #BREATH_ONE. */
	int32_t rest;
	/** How opaque the word is that tells what to do, 0 to 255. */
	uint8_t word;
	/** The flower hardly moves, less than a pixel in a tenth of a second: a frame that comes
	 * late shows nowhere. */
	bool calm;
};

/** The flower as drawn, in 1/256 px. */
struct breath_flower {
	/** Radius of each circle. */
	int32_t radius;
	/** The circles' centers, from the middle of the widget. The first one is at the top while
	 * the flower is closed, and the others follow clockwise. */
	struct {
		int32_t x, y;
	} petal[BREATH_PETALS];
	/** Where the ring of the centers has its middle, down from the middle of the widget. */
	int32_t y;
	/** How far the outermost point of a circle is from there. */
	int32_t reach;
	/** From the middle of the ring towards the first circle, of length #BREATH_ONE. */
	int32_t axis_x, axis_y;
};

/** The sizes of a flower, in px. */
struct breath_size {
	/** Radius of an open circle, which is also how far its center then is from the middle. */
	int32_t radius;
	/** The same for the flower at rest. */
	int32_t rest_radius;
	/** Where the flower at rest has its middle, down from the widget's. */
	int32_t rest_y;
};

/**
 * @brief Tell when a breath begins.
 *
 * @param n The breath, 0 for the first.
 * @return The ms from the start of the session, rounded down.
 */
uint32_t breath_begins(uint32_t n);

/**
 * @brief Tell where a session is.
 *
 * @param b       Set to it.
 * @param gone_ms The time since its start, in ms.
 * @param minutes How long it is, the time to become still not counted: 1 to 60.
 */
void breath_at(struct breath *b, uint32_t gone_ms, uint32_t minutes);

/**
 * @brief The flower where no session runs, which is also a session's at its start.
 *
 * @param b Set to it.
 */
void breath_rest(struct breath *b);

/**
 * @brief Tell where the circles of the flower are.
 *
 * @param f    Set to them.
 * @param b    The moment.
 * @param size The flower's sizes.
 */
void breath_flower(struct breath_flower *f, const struct breath *b, const struct breath_size *size);

#endif /* GUI_BREATH_H */
