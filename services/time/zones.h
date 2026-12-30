/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time zone table: the offset from UTC of a zone, by its IANA name, at a given moment,
 * daylight saving time included. For a zone the table does not have there are fixed offsets, whose
 * names say what they are: "UTC+hh:mm" and "UTC-hh:mm", up to 14:00 either way. Pure computation;
 * the tests call it directly.
 */
#ifndef SERVICES_TIME_ZONES_H
#define SERVICES_TIME_ZONES_H

#include <stdbool.h>
#include <stdint.h>

/* Whether the table has zone, by its IANA name: a fixed offset is none. From any thread. */
bool time_zone_named(const char *zone);

/*
 * The offset of zone at utc_s, seconds since 1970-01-01 00:00 UTC: local time minus UTC, in
 * minutes, into *offset_min. 0, or -1 if the table has no such zone and it is no fixed offset,
 * *offset_min unchanged. From any thread.
 */
int time_zone_offset(const char *zone, int64_t utc_s, int16_t *offset_min);

/*
 * The moment a clock in zone reads local_s, its date and time counted in seconds as if they were
 * UTC, into *utc_s. Of the two moments a clock set back reads the same, the first; a time a clock
 * set forward skips, with the offset before the change. 0, or -1 as time_zone_offset(), *utc_s
 * unchanged. From any thread.
 */
int time_zone_utc(const char *zone, int64_t local_s, int64_t *utc_s);

#endif /* SERVICES_TIME_ZONES_H */
