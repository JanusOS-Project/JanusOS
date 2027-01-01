/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The motion backend delivers one ordered stream in milligravity units.
 */
#ifndef JANUS_MOTION_HW_H
#define JANUS_MOTION_HW_H

#include <stdint.h>
#include <stdbool.h>

#define MOTION_SAMPLE_MS 20U

struct motion_sample {
	int16_t x, y, z; /* mg */
};

enum motion_boundary {
	MOTION_CONTINUE,
	MOTION_RESET, /* first use or lost samples */
	MOTION_RESUME, /* intentional pause with a known resting pose */
};

/* Samples are borrowed for the duration of this call on the collector thread.
 * First is the estimated uptime of sample zero in ms. A gap ends the previous stream.
 * Return true to request short batches while confirming a wrist gesture.
 */
typedef bool (*motion_sink_t)(const struct motion_sample *samples, unsigned count, uint32_t first,
			      enum motion_boundary boundary);

/* Start once after the data center is ready. Returns a negative errno when the sensor is there but
 * does not start. One that is not there yet is brought up on the collector thread, which tries
 * again for half a minute, and the stream begins then: a sink that hears nothing has no sensor. */
int motion_hw_start(motion_sink_t sink);

/* Short batches and no pause, even of an arm that is still, until it is taken back: a heart rate is
 * measured, which needs the movement soon. One caller, from any thread. */
void motion_hw_stay(bool on);

#endif
