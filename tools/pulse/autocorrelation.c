// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The other way to a heart rate, to compare services/health/pulse.c with: judge.py --module takes
 * it in its place. It is for a computer only and counts in floating point.
 *
 * The light of the last eight seconds is laid over itself, later and later. Where it fits best
 * after one beat there is a peak, and that of the movement is taken off before. The first peak
 * that is nearly as high as the highest is the beat, so that two beats are not taken for one. A
 * rate is followed as long as the next one is near it, and a new one needs to be seen a few times.
 * Its numbers were chosen with the same people as those of pulse.c.
 */
#include "health/pulse.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#define SECONDS 8
#define SPAN	(SECONDS * PULSE_HZ)
#define ENOUGH	4
/* Readings from one beat to the next, at the highest and the lowest rate */
#define SHORTEST 7
#define LONGEST	 43

/* A peak is the beat's from this part of the highest on, and near a rate that is followed from
 * this */
#define FIRST	 0.85
#define FOLLOWED 0.6
/* A shaking arm counts by half from this on, in mg */
#define QUIET 30.0
/* How much a rate may change in a second, and how often another one has to be seen */
#define STEP  4.0
#define AGREE 5
#define LEAVE 10
/* It is not sure at all of a peak this high, and as sure as can be from that on */
#define LOW  0.15
#define HIGH 0.6
/* Of how sure it was a second ago, how much stays */
#define STAYS 0.75

static uint16_t light[SPAN];
static double moved[SPAN][3];
static double followed, other, sure;
static int lit, seen;

/* How well the light, and the movement, fit themselves so many readings later: 1 for altogether */
static double fits[LONGEST + 2];

void pulse_begin(void)
{
	memset(light, 0xff, sizeof(light));
	memset(moved, 0, sizeof(moved));
	followed = other = sure = 0;
	lit = seen = 0;
}

static void take(const struct pulse_second *s)
{
	memmove(light, &light[PULSE_HZ], sizeof(light) - sizeof(s->light));
	memcpy(&light[SPAN - PULSE_HZ], s->light, sizeof(s->light));
	memmove(moved, moved[PULSE_HZ], sizeof(moved) - PULSE_HZ * sizeof(moved[0]));
	for (unsigned i = 0; i < PULSE_HZ; i++) {
		const struct motion_sample *m = &s->motion[2 * i];
		double *to = moved[SPAN - PULSE_HZ + i];

		to[0] = (m[0].x + m[1].x) / 2.0;
		to[1] = (m[0].y + m[1].y) / 2.0;
		to[2] = (m[0].z + m[1].z) / 2.0;
	}
	lit += lit < SECONDS;
}

/* fits[] of the last count readings. Returns how much the arm shakes, in mg squared */
static double find_fits(unsigned count)
{
	static double change[SPAN], there[SPAN], shake[SPAN][3];
	const uint16_t *of = &light[SPAN - count];
	double mean[3] = { 0 }, all = 0, pairs = 0, shakes = 0, active;

	for (unsigned i = 0; i < count; i++)
		for (unsigned a = 0; a < 3; a++)
			mean[a] += moved[SPAN - count + i][a] / count;
	for (unsigned i = 0; i < count; i++) {
		there[i] = i > 0 && of[i] != PULSE_MISSING && of[i - 1] != PULSE_MISSING &&
			   of[i] + of[i - 1] > 0;
		change[i] = there[i] > 0 ? 2.0 * (of[i] - of[i - 1]) / (of[i] + of[i - 1]) : 0;
		all += change[i] * change[i];
		pairs += there[i];
		for (unsigned a = 0; a < 3; a++) {
			shake[i][a] = moved[SPAN - count + i][a] - mean[a];
			shakes += shake[i][a] * shake[i][a];
		}
	}
	active = shakes / count / (shakes / count + QUIET * QUIET);
	for (unsigned lag = SHORTEST - 1; lag <= LONGEST + 1; lag++) {
		double own = 0, both = 0, moves = 0;

		for (unsigned i = lag; i < count; i++) {
			own += change[i] * change[i - lag];
			both += there[i] * there[i - lag];
			for (unsigned a = 0; a < 3; a++)
				moves += shake[i][a] * shake[i - lag][a];
		}
		own = both > 0 && all > 0 ? own / both * pairs / all : 0;
		moves = shakes > 0 ? moves * count / (count - lag) / shakes : 0;
		fits[lag] = own - active * fmax(moves, 0);
	}
	return shakes / count;
}

static bool is_peak(unsigned lag)
{
	return fits[lag] >= fits[lag - 1] && fits[lag] >= fits[lag + 1];
}

/* Beats a minute of a peak, which is between the readings */
static double rate_of(unsigned lag)
{
	double a = fits[lag - 1], b = fits[lag], c = fits[lag + 1], bend = a - 2 * b + c;

	return 60.0 * PULSE_HZ / (lag + (bend < 0 ? (a - c) / 2 / bend : 0));
}

/* The peak that is the beat's, 0 for none */
static unsigned find_beat(void)
{
	double highest = 0, best = 0;
	unsigned beat = 0;

	for (unsigned lag = SHORTEST; lag <= LONGEST; lag++)
		highest = is_peak(lag) ? fmax(highest, fits[lag]) : highest;
	for (unsigned lag = SHORTEST; lag <= LONGEST && beat == 0; lag++)
		beat = highest > 0 && is_peak(lag) && fits[lag] >= FIRST * highest ? lag : 0;
	for (unsigned lag = SHORTEST; lag <= LONGEST && followed > 0; lag++) {
		if (is_peak(lag) && fits[lag] > best && fits[lag] >= FOLLOWED * highest &&
		    fabs(rate_of(lag) - followed) <= STEP) {
			best = fits[lag];
			beat = lag;
		}
	}
	return beat;
}

struct pulse_rate pulse_feed(const struct pulse_second *s)
{
	struct pulse_rate rate = { 0 };
	double shakes, now = 0, clear = 0;
	unsigned beat;

	take(s);
	shakes = find_fits((unsigned)lit * PULSE_HZ);
	rate.moving = shakes >= 80 * 80;
	beat = find_beat();
	if (beat != 0) {
		now = rate_of(beat);
		clear = fmin(fmax((fits[beat] - LOW) / (HIGH - LOW), 0), 1);
	}
	if (followed > 0 && now > 0 && fabs(now - followed) <= STEP) {
		followed += (now - followed) / 2;
		sure = sure * STAYS + 100 * clear * (1 - STAYS);
		seen = 0;
	} else {
		sure *= STAYS;
		seen = now > 0 && fabs(now - other) <= STEP ? seen + 1 : 0;
		other = now;
		if (seen >= (followed > 0 ? LEAVE : AGREE)) {
			followed = now;
			sure = 60 * clear;
			seen = 0;
		}
	}
	if (lit >= ENOUGH && followed >= PULSE_BPM_MIN && followed <= PULSE_BPM_MAX && sure >= 1) {
		rate.bpm = (uint8_t)(followed + 0.5);
		rate.confidence = (uint8_t)sure;
	}
	return rate;
}
