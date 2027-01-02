/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reminder to get up, inside services/health only: hands what the motion stream or a sensor
 * with a counter of its own knows of walks and of a watch at rest to the rules in sit.c, once a
 * minute, and publishes health/sat. And what it knows of how the watch lies, for the heart rate.
 */
#ifndef SERVICES_HEALTH_SITTING_H
#define SERVICES_HEALTH_SITTING_H

#include "health/motion_hw.h"

#include "datacenter/topics/power.h"

#include <stdbool.h>
#include <stdint.h>

/* Called once by health_start() after activity_start(), before anything that measures: 0, or -1 */
int sitting_start(void);

/*
 * A batch of the motion stream, and how much longer there has been a walk by it. From the
 * collector's thread.
 */
void sitting_motion(uint32_t walked_ms, const struct motion_sample *samples, unsigned count);

/*
 * What a sensor that only counts steps reads. It says nothing of a watch that lies on a table. On
 * the system work queue.
 */
void sitting_counter(uint32_t count);

/* The rest from any thread but an interrupt, once sitting_start() is back */

/* How the watch lies now, the mean of half a second. False while no motion stream has said so */
bool sitting_pose(struct motion_sample *pose);
/* Whether a watch in one pose lies as it did in the other. No arm comes back to it so exactly */
bool sitting_same(const struct motion_sample *a, const struct motion_sample *b);
/* Whether the arm has moved in the last seconds. Without a motion stream nobody knows, and not */
bool sitting_moves(void);

/* Whether a watch whose battery is like that is on a charger */
bool sitting_on_charger(const struct dc_power_battery *b);

#endif /* SERVICES_HEALTH_SITTING_H */
