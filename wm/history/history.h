/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the surfaces that show a history of the health service share: reading it whole, and the
 * local days and hours its quarters of an hour belong to. On the GUI thread; what computes is pure,
 * without a clock or a topic of its own.
 *
 * A bucket belongs to the hour and the day its own offset gives: the local time as it was counted.
 * So a journey, or a clock changed for the summer, leaves what was there before where it was.
 */

#ifndef JANUS_WM_HISTORY_HISTORY_H
#define JANUS_WM_HISTORY_HISTORY_H

#include "datacenter/datacenter.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What a page shows of a day and of a week */
#define HISTORY_HOURS 24
#define HISTORY_DAYS  7

/* The local day of a moment, in days since 1970-01-01, which is less than 0 just after the epoch
 * and west of Greenwich. Into hour, unless NULL, the hour of that day */
int32_t wm_history_day(uint32_t at, int offset_min, uint8_t *hour);

/* The key to ask a history with for a day and all after it: no bucket before it is of one of them,
 * whatever its offset */
uint32_t wm_history_from(int32_t day);

/* The day of the week of a day since 1970-01-01, and of a date as year * 10000 + month * 100 + day:
 * 0 is Sunday */
uint8_t wm_history_weekday(int32_t day);
uint8_t wm_history_date_weekday(uint32_t date);

/*
 * Give all buckets from a key on to add, a page at a time and the oldest first. query has struct
 * dc_health_history as its result's head, and buckets of size bytes. False if there is no history,
 * or if it did not stay the same one on the way: lost, or shortened by a clock set back. What add
 * was given then counts for nothing.
 */
bool wm_history_read(const struct dc_topic *query, uint32_t from, size_t size,
		     void (*add)(void *user, const void *buckets, size_t count), void *user);

#endif /* JANUS_WM_HISTORY_HISTORY_H */
