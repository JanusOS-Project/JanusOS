/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The watch's clock and zone. On the companion's thread only.
 */
#ifndef COMPANION_FEATURE_TIME_H
#define COMPANION_FEATURE_TIME_H

#include <stdbool.h>
#include <stdint.h>

/** Farthest offset from UTC, in minutes, either way */
#define FEATURE_OFFSET_MAX_MIN 840

/** @brief The time a phone has. */
struct feature_time {
	/** UTC, in ms since 1970, at the moment of the call. From 2000 to 2099. */
	int64_t unix_ms;
	/** Local time minus UTC then, in minutes. */
	int utc_offset_min;
	/** The zone's IANA name, NUL-terminated, or empty if the phone does not say. */
	const char *zone;
};

/** @brief What became of the clock. */
struct feature_time_result {
	/** How far it was moved, in ms: positive if it was behind. */
	int64_t correction_ms;
	/**
	 * Whether the watch goes by the zone's rules, and changes to summer time by itself. If not,
	 * it has the offset only.
	 */
	bool zone_known;
};

/**
 * @brief The end of feature_time_set(), on the companion's thread.
 *
 * @param rc     0; -EPERM if the watch's user has begun to set the clock meanwhile, and it is as
 *               it was, with its zone; -EIO if the clock could not be set.
 * @param result With 0 only, else NULL.
 * @param user   As given.
 */
typedef void (*feature_time_done)(int rc, const struct feature_time_result *result, void *user);

/**
 * @brief Set clock and zone.
 *
 * The clock is set at the start of the next second, as it takes whole ones, so this ends about a
 * second later. A zone that the watch does not know, or for which it has another offset than
 * the phone, becomes a fixed offset.
 *
 * @param t    The time.
 * @param done Called once, unless this fails or the session of @p user ends before.
 * @param user The struct companion_session that asks.
 * @retval 0       Under way.
 * @retval -EINVAL Out of range. Nothing changes.
 * @retval -EPERM  The watch's user sets the clock: settings/time.automatic is off. Nothing changes.
 * @retval -EBUSY  Another one is under way.
 * @retval -EAGAIN The watch is starting and has no clock yet.
 * @retval -EIO    It could not be asked for.
 */
int feature_time_set(const struct feature_time *t, feature_time_done done, void *user);

/** @brief The time the watch shows. */
struct feature_clock {
	/** UTC, in ms since 1970. */
	int64_t unix_ms;
	/** Local time minus UTC, in minutes. */
	int utc_offset_min;
	/** The zone's IANA name, empty if the watch only has an offset. */
	char zone[32];
};

/**
 * @brief Get the time as of now.
 *
 * @param out Set to it.
 * @return 0, or -EAGAIN before there is a clock.
 */
int feature_clock(struct feature_clock *out);

#endif /* COMPANION_FEATURE_TIME_H */
