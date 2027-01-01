/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The day's activity and its history. On the companion's thread only.
 */
#ifndef COMPANION_FEATURE_ACTIVITY_H
#define COMPANION_FEATURE_ACTIVITY_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Whether the watch has a heart rate sensor. Without one it has no history of it and no
 * setting for it, and a phone is told of neither.
 *
 * @return Whether it has.
 */
bool feature_has_heart(void);

/** @brief What the watch shows for its local day. What it cannot measure is not there. */
struct feature_today {
	/** Year * 10000 + month * 100 + day. */
	uint32_t day;
	/** Steps since midnight. */
	uint32_t steps;
	/** Steps to reach in a day, 0 before the settings are there. */
	uint32_t step_goal;
	/** Metres walked. */
	uint32_t distance_m;
	/** Active energy. */
	uint32_t active_kcal;
	/** The last heart rate measured, of any day, in beats a minute. */
	uint32_t bpm;
	/** When it was measured, seconds since 1970. */
	uint32_t bpm_at;
	/** Which of them the watch has. */
	bool has_steps, has_distance, has_active, has_bpm;
};

/**
 * @brief Get the day's activity as of now.
 *
 * @param out Set to it.
 * @return 0, or -EAGAIN before there is a clock.
 */
int feature_today(struct feature_today *out);

/** Seconds a bucket lasts, and starts at a multiple of */
#define FEATURE_BUCKET_S 900

/** @brief The heart rate of a quarter of an hour, in beats per minute. */
struct feature_heart {
	/** The lowest and the highest reading, and their mean. */
	uint8_t low, high, mean;
	/** The mean of those at rest, 0 if there is none. */
	uint8_t resting;
	/** How many readings, at least 1. */
	uint16_t count;
};

/** @brief A quarter of an hour of a history: the steps' or the heart rate's. */
struct feature_bucket {
	/** When it started, seconds since 1970. */
	uint32_t start;
	union {
		/** Steps counted, at least 1. */
		uint32_t steps;
		/** The heart rate. */
		struct feature_heart heart;
	};
	/** Local time minus UTC at that time, in minutes. */
	int16_t utc_offset_min;
};

/** @brief A walk through a history, from a moment on. Its members are the feature's. */
struct feature_history {
	/** The heart rate's, and not the steps'. */
	bool heart;
	/** Another number than before: the watch has lost its history. */
	uint32_t id;
	/** The buckets read ahead, and the one the walk is at. */
	struct feature_bucket ahead[8];
	/** How many of them there are. */
	uint8_t count;
	/** Which one the walk is at. */
	uint8_t at;
	/** Whether more follow them. */
	bool more;
	/** Up to when they are complete, seconds since 1970. */
	uint32_t covered_until;
	/** Where to go on. */
	uint32_t next;
};

/**
 * @brief Begin with the first bucket of the steps that starts at or after a moment.
 *
 * @param h    The walk.
 * @param from The moment, seconds since 1970.
 * @return 0, or -EAGAIN while the watch has no history: it is starting, or nobody has set its
 * clock.
 */
int feature_history_begin(struct feature_history *h, uint32_t from);

/**
 * @brief Begin with the first bucket of the heart rate that starts at or after a moment.
 *
 * @param h    The walk.
 * @param from The moment, seconds since 1970.
 * @return As feature_history_begin(), or -ENODEV: the watch has no sensor for it.
 */
int feature_heart_begin(struct feature_history *h, uint32_t from);

/** @brief The resting rate of a day. */
struct feature_resting {
	/** As feature_today::day. */
	uint32_t day;
	/** Beats per minute, at least 1. */
	uint32_t bpm;
};

/** Most days of which the watch still knows the resting rate */
#define FEATURE_RESTING_MAX 7

/**
 * @brief Get the resting rates of the days that the watch still knows, today's first.
 *
 * @param out Set to them.
 * @return How many there are. A day without one is left out.
 */
unsigned int feature_resting(struct feature_resting out[FEATURE_RESTING_MAX]);

/**
 * @brief Get the bucket the walk is at.
 *
 * @param h The walk.
 * @return The bucket, until the next step, or NULL behind the last one.
 */
const struct feature_bucket *feature_history_at(const struct feature_history *h);

/**
 * @brief Go on to the next bucket.
 *
 * @param h The walk.
 */
void feature_history_step(struct feature_history *h);

/** @brief Where a walk stands, for whoever goes on with it later. */
struct feature_history_end {
	/** No bucket that starts before this is missing among those the walk has passed. */
	uint32_t covered_until;
	/**
	 * Where to begin the next time: the bucket the walk is at, or the one still counting.
	 * Before the moment it began at, if the clock has gone back since that was given out.
	 */
	uint32_t next;
	/** Whether the walk stopped before the end. */
	bool more;
};

/**
 * @brief End the walk where it is.
 *
 * @param h   The walk.
 * @param end Set to where it stands.
 */
void feature_history_end(const struct feature_history *h, struct feature_history_end *end);

#endif /* COMPANION_FEATURE_ACTIVITY_H */
