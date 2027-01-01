/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The movement of a second of light: what the accelerometer gives in batches of any length, by a
 * clock of its own, brought to the moments the light was measured at. Pure: no clock, no sensor.
 *
 * Each of the 50 moments gets the sample that was taken nearest to it, as it is and nothing
 * calculated from two. So nobody has to ask which of the two clocks is right: where one runs away
 * from the other, a sample is there twice now and then, or left out. Where there is none, as the
 * accelerometer waits for a movement, was started anew or is missing, the arm is where it was last
 * seen.
 */
#ifndef JANUS_HEALTH_ALIGN_H
#define JANUS_HEALTH_ALIGN_H

#include "health/pulse.h"

#include <stdbool.h>
#include <stdint.h>

/* How long a second of light waits for its movement, in ms from its end on */
#define ALIGN_WAIT_MS 2000U
/* Samples kept: the second itself, that wait, and two of the longest batches */
#define ALIGN_KEPT 256U

struct align {
	struct motion_sample kept[ALIGN_KEPT];
	/* When each was taken */
	uint32_t at[ALIGN_KEPT];
	/* The place of the next one, and how many there are */
	unsigned next, count;
	/* As the arm was at the end of the second before */
	struct motion_sample pose;
	bool posed;
	/* A second has waited and nothing came: the ones after it do not */
	bool silent;
};

/* Forget it all: the light begins */
void align_begin(struct align *a);

/* A batch, its first sample taken at this uptime and the others MOTION_SAMPLE_MS apart */
void align_motion(struct align *a, const struct motion_sample *samples, unsigned count,
		  uint32_t first);

/*
 * Whether more is to come for the second that begins at this uptime, which has waited for it for so
 * long since it ended
 */
bool align_waits(const struct align *a, uint32_t at_ms, uint32_t waited_ms);

/*
 * The movement of the second that begins at this uptime, sample 0 from that moment: once for each
 * second, in order. Returns how many of them there was no sample for.
 */
unsigned align_second(struct align *a, uint32_t at_ms, struct motion_sample out[PULSE_MOTION_HZ]);

#endif
