/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Light and movement made by rule, in integers and the same every time: a pulse with its
 * harmonics, breathing, steps, noise, and what goes wrong with a sensor. It tells whether the
 * rules are kept, not how good they are: recordings of people do (docs/development/pulse.md).
 */
#ifndef TESTS_PULSE_MADE_H
#define TESTS_PULSE_MADE_H

#include "health/pulse.h"

#include <stdbool.h>
#include <stdint.h>

/* The two readings of each second that the driver of the watch's sensor gives up */
#define MADE_GAP_1 6
#define MADE_GAP_2 18

/* A rate is that of so many seconds, as with the recordings */
#define MADE_SECONDS 8

/* What there is now. It may be changed between two seconds. Strengths are from peak to peak */
struct made {
	/* Counts of the light, and of its noise, which is there on top of everything */
	int light, noise;

	/* The pulse: hundredths of a beat a minute, and how many more of them each second; 1 /
	 * 10000 of the light; and percent of that in the second harmonic */
	int bpm, faster, pulse, second;
	/* How much earlier or later a beat comes, percent of its length at most */
	int uneven;

	/* Breaths a minute in hundredths, 1 / 10000 of the light */
	int breaths, breathing;

	/* Steps a minute in hundredths, mg at the wrist, and 1 / 10000 of the light that they
	 * move */
	int steps, shake, stepping;
	/* Of the light's, percent that go with the swing of the arm, once in two steps */
	int swing;

	/* The arm taken from one place to another all the time, mg, and 1 / 10000 of the light */
	int waving, waved;

	/* Readings that there are not: one bit for each */
	uint32_t missing;

	/* Where everything is. Phases go around in 1 << 32 */
	uint32_t seed, beat, breath, step, wave, at;
	int off, waves;
	/* The heart's rate in each of the last seconds, as it was with its uneven beats */
	int was[MADE_SECONDS];
};

/* An arm that lies, with a pulse of so many beats a minute, as most people have it */
struct made made_rest(int bpm);

void made_second(struct made *m, struct pulse_second *s);

/* Beats a minute of the last seconds */
int made_heart(const struct made *m);

/* 0 to n - 1, by m's seed */
uint32_t made_random(struct made *m, uint32_t n);

#endif
