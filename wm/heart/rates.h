/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * From the quarters of an hour of health/hr_history to the lowest and the highest heart rate of
 * each hour of today, and the limits of a chart (docs/architecture/heart-rate.md, "The page"). Pure
 * computation, without a clock or a topic of its own; the tests call it directly. A bucket belongs
 * to the hour and the day its own offset gives (history.h).
 */

#ifndef JANUS_WM_HEART_RATES_H
#define JANUS_WM_HEART_RATES_H

#include "../history/history.h"
#include "datacenter/topics/health.h"

#include <stddef.h>
#include <stdint.h>

/* Today's, in beats per minute. 0: no reading in that hour. One that is there twice has both */
struct heart_hours {
	/* The local day it is, in days since 1970-01-01 */
	int32_t today;
	uint8_t low[HISTORY_HOURS], high[HISTORY_HOURS];
};

/* Nothing yet, at now, in seconds since the epoch, with that offset from UTC in minutes */
void heart_hours_begin(struct heart_hours *h, uint32_t now, int offset_min);

/* Add count buckets. Those of another day are left out */
void heart_hours_add(struct heart_hours *h, const struct dc_health_hr_bucket *buckets,
		     size_t count);

/* The lowest and the highest of several rates, those of 0 left out; 0 and 0 if that is all */
struct heart_range {
	uint8_t low, high;
};
struct heart_range heart_range(const uint8_t *lows, const uint8_t *highs, size_t count);

/* The limits of a chart and its middle, all round numbers */
struct heart_axis {
	uint16_t bottom, middle, top;
};

/*
 * The narrowest there is around a range: below the lowest, so that a column that begins there
 * stands off the foot, and no lower than the highest. For a range of 0 that of a common day.
 */
struct heart_axis heart_axis(struct heart_range range);

/* A rate as an entry of a series that begins at the foot of the chart: 0 for 0 alone */
uint16_t heart_entry(const struct heart_axis *axis, uint8_t rate);

#endif /* JANUS_WM_HEART_RATES_H */
