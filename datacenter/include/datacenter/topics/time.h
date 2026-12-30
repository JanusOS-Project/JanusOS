/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Time topics, published by the time service.
 */
#ifndef DATACENTER_TOPICS_TIME_H
#define DATACENTER_TOPICS_TIME_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Local wall clock. */
struct dc_time_clock {
	/** Seconds since 1970-01-01 00:00 UTC. */
	uint32_t epoch;
	/** Local time minus UTC, in minutes. */
	int16_t utc_offset_min;
	/** Local year. */
	uint16_t year;
	/** Local month, 1 to 12. */
	uint8_t month;
	/** Local day of the month, 1 to 31. */
	uint8_t day;
	/** Local day of the week, 0 is Sunday. */
	uint8_t weekday;
	/** Local hour, 0 to 23. */
	uint8_t hour;
	/** Local minute. */
	uint8_t minute;
	/**
	 * osal_time_ms() when this minute began, at hh:mm:00. The second now is
	 * (osal_time_ms() - minute_uptime_ms) / 1000, subtracting unsigned so that it holds across
	 * the wrap of osal_time_ms(); 60 or more means the next minute has not been published yet.
	 * For C code: a binding would see it cut to int32_t.
	 */
	uint32_t minute_uptime_ms;
};

/**
 * State "time/clock": published at the start of every minute, and as soon as the time or the
 * time zone changes. There is no second: whoever shows one works it out from
 * minute_uptime_ms.
 */
extern const struct dc_topic dc_time_clock;

/** Arguments of "time/set". */
struct dc_time_set {
	/** The new time, seconds since 1970-01-01 00:00 UTC. */
	uint32_t epoch;
};

/**
 * Command "time/set": set the clock. Arguments: struct dc_time_set; no result. time/clock is
 * published again at once. Sent by the simulator at boot, and later by phone sync.
 */
extern const struct dc_topic dc_time_set;

/** Arguments of "time/set_local": the local date and time. */
struct dc_time_set_local {
	/** Local year, 2000 to 2099. */
	uint16_t year;
	/** Local month, 1 to 12. */
	uint8_t month;
	/** Local day of the month, 1 to its last. */
	uint8_t day;
	/** Local hour, 0 to 23. */
	uint8_t hour;
	/** Local minute. */
	uint8_t minute;
	/** Second, 0 to 59: 0 starts the minute. */
	uint8_t second;
};

/**
 * Command "time/set_local": set the clock to a time read off a clock in the zone of
 * settings/time, whose offset from UTC at that time applies, not the one in force now.
 * Arguments: struct dc_time_set_local; no result. A time that the start of summer time skips
 * is taken with the offset before the change, and so reads later by the change; one that its
 * end repeats is the first of the two. time/clock is published again before the reply.
 * #DC_EINVAL, changing nothing, for a date or time that does not exist or that the clock
 * cannot be set to.
 */
extern const struct dc_topic dc_time_set_local;

/** Key of "time/zone". */
struct dc_time_zone_key {
	/** An IANA name, NUL-terminated within the array. */
	char zone[32];
	/** The moment, seconds since the epoch. */
	uint32_t epoch;
};

/** What "time/zone" gives. */
struct dc_time_zone {
	/** Local time minus UTC then, in minutes, summer time included. */
	int16_t utc_offset_min;
};

/**
 * Query "time/zone": whether the watch knows a zone by its name, and with it when its offset from
 * UTC changes. Key: struct dc_time_zone_key; result: struct dc_time_zone. #DC_ENODATA if it does
 * not, as for the fixed offsets settings/time takes, which name no zone.
 */
extern const struct dc_topic dc_time_zone;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_TIME_H */
