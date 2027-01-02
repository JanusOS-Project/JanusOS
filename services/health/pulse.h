/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate out of the light that comes back from the skin and the movement of the arm
 * (docs/architecture/heart-rate.md). Pure: no clock, no topic, no sensor, integers only.
 */
#ifndef JANUS_HEALTH_PULSE_H
#define JANUS_HEALTH_PULSE_H

#include "health/motion_hw.h"

#include <stdint.h>

/* Readings of the light in a second, and samples of the accelerometer in the same second */
#define PULSE_HZ	25U
#define PULSE_MOTION_HZ (1000U / MOTION_SAMPLE_MS)
/* In place of a reading that there is not: the sensor did something else then */
#define PULSE_MISSING 0xffffU
/* Below this a rate is not to be shown, kept or sent */
#define PULSE_SURE 50U
/* No rate outside of these is ever given */
#define PULSE_BPM_MIN 35U
#define PULSE_BPM_MAX 210U

/* One second of both, sample 0 of each from the same moment, the next second going on from it */
struct pulse_second {
	/* Raw counts: more light is more. The strength of the lamp may change between seconds, not
	 * within one, and then all counts change with it */
	uint16_t light[PULSE_HZ];
	struct motion_sample motion[PULSE_MOTION_HZ];
};

struct pulse_rate {
	/* Beats a minute of the last seconds, 0 for none */
	uint8_t bpm;
	/* 0 to 100: how likely it is that the heart is within 5 beats a minute of it */
	uint8_t confidence;
	/* The arm moved so much in the last seconds that this is not a rate at rest */
	uint8_t moving;
};

/* There is one pulse, its memory is static, and one thread calls these */

/* Begin anew: another time, or another arm. Nothing of before counts any more */
void pulse_begin(void);

/* The next second, once a second while measuring. It may take 10 ms of the processor at 48 MHz */
struct pulse_rate pulse_feed(const struct pulse_second *s);

#endif
