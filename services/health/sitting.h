/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reminder to get up, inside services/health only: hands what the motion stream or a sensor
 * with a counter of its own knows of walks and of a watch at rest to the rules in sit.c, once a
 * minute, and publishes health/sat.
 */
#ifndef SERVICES_HEALTH_SITTING_H
#define SERVICES_HEALTH_SITTING_H

#include "health/motion_hw.h"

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

#endif /* SERVICES_HEALTH_SITTING_H */
