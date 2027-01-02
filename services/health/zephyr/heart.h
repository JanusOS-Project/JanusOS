/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the heart rate's backend (heart.c) shares with the accelerometer's (motion.c), and what it
 * knows of a second besides, for whoever writes it down.
 */
#ifndef SERVICES_HEALTH_ZEPHYR_HEART_H
#define SERVICES_HEALTH_ZEPHYR_HEART_H

#include "health/motion_hw.h"

#include <stdint.h>

/* A batch of the accelerometer's, on the collector's thread: nothing if no light is on */
void heart_motion(const struct motion_sample *samples, unsigned count, uint32_t first);

struct heart_extra {
	/* Counts without light and with the second lamp alone, PULSE_MISSING for none */
	uint16_t dark, lamp;
	/* Samples of the movement that there were none for: the last pose is in their place */
	uint16_t held;
};

/* Of the second that the sink is being called with, and only from there */
const struct heart_extra *heart_extra(void);

#endif
