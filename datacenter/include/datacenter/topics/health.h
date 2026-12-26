/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Health topics, owned by the health service.
 */
#ifndef DATACENTER_TOPICS_HEALTH_H
#define DATACENTER_TOPICS_HEALTH_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Latest heart rate reading. */
struct dc_health_hr {
	/** Beats per minute, 0 when there is no reading. */
	uint16_t bpm;
	/** How much to trust the reading, 0 to 100. */
	uint8_t confidence;
	/** When it was measured, seconds since the epoch. */
	uint32_t at;
};

/** Today's activity. */
struct dc_health_steps {
	/** Steps since midnight, those before a restart included if the history is stored. */
	uint32_t steps;
	/** Daily step goal, settings/health.step_goal. */
	uint32_t goal;
	/** Distance in metres. */
	uint32_t meters;
	/** Active energy in kilocalories. */
	uint32_t kcal;
};

/** Seconds a bucket of "health/history" lasts. Each starts at a multiple of it. */
#define DC_HEALTH_BUCKET_S 900

/** The steps of one quarter of an hour. */
struct dc_health_bucket {
	/** When it started, seconds since the epoch, a multiple of #DC_HEALTH_BUCKET_S. */
	uint32_t start;
	/** Steps counted in it, at least 1. */
	uint32_t steps;
	/** Local time minus UTC when they were counted, in minutes. */
	int16_t utc_offset_min;
};

/**
 * What "health/history" gives: this, then @c count of struct dc_health_bucket, the oldest first.
 * A quarter of an hour without steps has none.
 */
struct dc_health_history {
	/** Another number than before: the history was lost in between. Never 0. */
	uint32_t id;
	/** No bucket that starts before this and at or after the key is missing. */
	uint32_t covered_until;
	/**
	 * The key to go on with: with @c more, the first bucket that did not fit; without, the
	 * bucket that is still counting. Before the key if the clock has gone back since.
	 */
	uint32_t next;
	/** Buckets that follow. */
	uint16_t count;
	/** 1 if there are more now. */
	uint8_t more;
};

/** Where a heart rate measurement started from the UI is. */
enum dc_hr_measure_state {
	DC_HR_IDLE, /**< Not measuring. */
	DC_HR_MEASURING, /**< Measuring, keep the wrist still. */
	DC_HR_DONE, /**< Finished; the result is in "health/hr". */
	DC_HR_FAILED, /**< No usable signal. */
};

/** Heart rate measurement in progress. */
struct dc_health_hr_measure {
	/** An enum dc_hr_measure_state. */
	uint8_t state;
};

/** A confirmed wrist raise while the display was blank. */
struct dc_health_raise {
	/** Estimated uptime of the confirming sample, in milliseconds modulo 2^32. */
	uint32_t at_ms;
};

/** Event "health/raise". */
extern const struct dc_topic dc_health_raise;

/**
 * A wrist that has begun to turn toward its wearer while the display was blank. A raise may
 * follow within about a second. If it does not, a second event says so.
 */
struct dc_health_turn {
	/** Estimated uptime of the deciding sample, in milliseconds modulo 2^32. */
	uint32_t at_ms;
	/** 1 when the turn told of before has come to nothing. */
	uint8_t over;
};

/** Event "health/turn". */
extern const struct dc_topic dc_health_turn;

/**
 * An arm that went down on a lit display: a viewing pose followed by a sustained turn away, or a
 * raise taken back.
 */
struct dc_health_lower {
	/** Estimated uptime of the first sample in that pose in ms, modulo 2^32. */
	uint32_t since_ms;
	/** Estimated uptime of the confirming sample on the same clock. */
	uint32_t at_ms;
	/** Retract a pending event with this timestamp after a reversal or discontinuity. */
	uint8_t cancel;
	/**
	 * 1 when the dial is back where the raise found it that lit the display. That may be a pose
	 * in which it can be read, so it says nothing about a watch that was used since.
	 */
	uint8_t put_back;
};

/** Event "health/lower". */
extern const struct dc_topic dc_health_lower;

/** The wearer has not walked for as long as "settings/sit" says. */
struct dc_health_sat {
	/** For how many minutes. */
	uint16_t minutes;
};

/**
 * Event "health/sat": once per stretch without a walk, and again after each further interval. Only
 * while it is switched on, on the arm and within its period of the day. Whether to say so at this
 * moment is for whoever shows it.
 */
extern const struct dc_topic dc_health_sat;

/** The day's steps have reached the goal. */
struct dc_health_goal {
	/** The goal reached. */
	uint32_t steps;
};

/**
 * Event "health/goal": at most once a day, when a step makes the total reach the goal. Not when the
 * goal is lowered below the total, and not again after a restart.
 */
extern const struct dc_topic dc_health_goal;

/** State "health/hr". */
extern const struct dc_topic dc_health_hr;
/** State "health/steps". */
extern const struct dc_topic dc_health_steps;
/**
 * Query "health/history": the steps of the last days in quarters of an hour. Key: uint32_t, seconds
 * since the epoch, and the buckets that start at or after it are given, as many as fit. Result:
 * struct dc_health_history. #DC_ENODATA until the stored ones are read and the clock is one that
 * somebody has set; #DC_EINVAL for a buffer without room for the struct and one bucket.
 */
extern const struct dc_topic dc_health_history;
/** State "health/hr_measure". */
extern const struct dc_topic dc_health_hr_measure;
/** Command "health/hr_start": measure the heart rate now. No arguments, no result. */
extern const struct dc_topic dc_health_hr_start;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_HEALTH_H */
