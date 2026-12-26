/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * From the quarters of an hour of health/history to the hours of today and the last seven days
 * (docs/architecture/steps.md). Pure computation, without a clock or a topic of its own; the tests
 * call it directly.
 *
 * A bucket belongs to the hour and the day its own offset gives: the local time as it was counted.
 * So a journey, or a clock changed for the summer, leaves what was walked before where it was.
 */

#ifndef JANUS_WM_STEPS_BUCKETS_H
#define JANUS_WM_STEPS_BUCKETS_H

#include "datacenter/topics/health.h"

#include <stddef.h>
#include <stdint.h>

#define STEPS_HOURS 24
#define STEPS_DAYS  7

struct steps_sums {
	/* The local day it is, in days since 1970-01-01 */
	int32_t today;
	/* Today's by the hour of the day. One that is there twice has both, one left out 0 */
	uint32_t hours[STEPS_HOURS];
	/* The last days', today's at the end */
	uint32_t days[STEPS_DAYS];
};

/* Nothing yet, at now, in seconds since the epoch, with that offset from UTC in minutes */
void steps_sums_begin(struct steps_sums *s, uint32_t now, int offset_min);

/* The key to ask health/history with: no bucket before it is one of these days, whatever its
 * offset */
uint32_t steps_sums_from(const struct steps_sums *s);

/* Add count buckets. One of another day than the seven, before them or after today, is left out:
 * after a flight to the west the watch has steps of a local day that is yet to come */
void steps_sums_add(struct steps_sums *s, const struct dc_health_bucket *buckets, size_t count);

/* The day of the week of days[i]: 0 is Sunday */
uint8_t steps_weekday(const struct steps_sums *s, size_t i);

/* The hour with the most steps, the first of several; -1 without any */
int steps_best_hour(const struct steps_sums *s);

/* The mean of the days from the first one with steps to today, rounded; 0 without any. A watch that
 * is two days old has a mean of two */
uint32_t steps_mean(const struct steps_sums *s);

/* A round number, half of which is one, too, that is not less than most: what the chart of the
 * hours goes up to. At least 1000, so that a few steps are a low bar */
uint32_t steps_scale(uint32_t most);

#endif /* JANUS_WM_STEPS_BUCKETS_H */
