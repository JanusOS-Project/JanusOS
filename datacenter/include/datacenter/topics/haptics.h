/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Haptics topics, owned by the haptics service (services/haptics/).
 *
 * The system's requests for feedback on the vibration motor. Applications have no route to
 * them: the runtime gives an application its own state topics only.
 */
#ifndef DATACENTER_TOPICS_HAPTICS_H
#define DATACENTER_TOPICS_HAPTICS_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Arguments of "haptics/play". */
struct dc_haptics_play {
	/**
	 * The pattern, NUL-terminated within the array: "detent" for one selected step, "edge"
	 * for reaching the end of a non-cyclic range, "alert", longer, for something that has to
	 * be noticed, "search", as long, for a phone that looks for the watch: the only one that
	 * "settings/haptics" does not silence. Any other name is refused.
	 */
	char pattern[8];
	/** The sender's osal_time_ms() when it asked, modulo 2^32. Zero is a valid time. */
	uint32_t at_ms;
};

/**
 * Command "haptics/play": one pulse of the vibration motor. Arguments: struct dc_haptics_play;
 * no result. Handled on the system work queue, which replies once:
 *
 * - #DC_OK: the pulse started.
 * - #DC_EINVAL: the pattern is unknown or not terminated.
 * - #DC_EBUSY: dropped, never queued: the request is a minimum interval old or more, came
 *   within an interval of the last pulse's start, the motor runs, or feedback is suppressed
 *   (screen not on, battery critical or unknown, feedback disabled but for "search").
 * - #DC_ENOENT: no motor, or it failed to start or to stop earlier in this boot.
 *
 * The request is checked against its own @c at_ms, so a caller may omit the callback, or
 * time out, and continue at once.
 */
extern const struct dc_topic dc_haptics_play;

/** Most pulses in a score. */
#define DC_HAPTICS_PULSES 24

/** Arguments of "haptics/score". */
struct dc_haptics_score {
	/** osal_time_ms() at which the first round begins, modulo 2^32. May lie in the past. */
	uint32_t start_ms;
	/** Length of a round in ms, #DC_HAPTICS_ROUND_LEAST_MS to #DC_HAPTICS_ROUND_MOST_MS. */
	uint16_t round_ms;
	/** How many rounds, 1 to 255. */
	uint8_t rounds;
	/** Pulses in a round. 0 ends the score that plays; the rest is then not looked at. */
	uint8_t count;
	/** The pulses, in order, each over before the next one begins and within the round. */
	struct {
		/** When it begins, in ms from the start of the round. */
		uint16_t at_ms;
		/** How long the motor runs, in ms, at most CONFIG_JANUS_HAPTICS_ALERT_MS. */
		uint16_t on_ms;
	} pulse[DC_HAPTICS_PULSES];
};

/** Shortest round of a score, in ms. */
#define DC_HAPTICS_ROUND_LEAST_MS 1000
/** Longest one. */
#define DC_HAPTICS_ROUND_MOST_MS 60000

/**
 * Command "haptics/score": a rhythm that the haptics service plays by itself, so that it goes on
 * while the screen is off and its sender sleeps. A new one replaces the one that plays. Arguments:
 * struct dc_haptics_score; no result. A pulse that is due while the battery forbids it, while
 * another one runs, or more than 40 ms ago is left out, and the score goes on. The switch
 * "settings/haptics" silences it and does not end it.
 *
 * - #DC_OK: it plays, or it is over already, or it was ended.
 * - #DC_EINVAL: a number is out of range or the pulses are not in order.
 * - #DC_ENOENT: no motor.
 */
extern const struct dc_topic dc_haptics_score;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_HAPTICS_H */
