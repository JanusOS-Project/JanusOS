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
	 * be noticed. Any other name is refused.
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
 *   (screen not on, battery critical or unknown, feedback disabled).
 * - #DC_ENOENT: no motor, or it failed to start or to stop earlier in this boot.
 *
 * The request is checked against its own @c at_ms, so a caller may omit the callback, or
 * time out, and continue at once.
 */
extern const struct dc_topic dc_haptics_play;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_HAPTICS_H */
