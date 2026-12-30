/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Temporary restrictions on the active user profile.
 */

/**
 * @file
 * @brief Derive temporary limits from user preferences without mutating them.
 */
#ifndef JANUS_POWER_PREFERENCES_H
#define JANUS_POWER_PREFERENCES_H

#include <stdbool.h>
#include <stdint.h>

/** Policy inputs and effective limits. */
struct power_preferences {
	uint16_t seconds; /**< Interactive timeout in seconds. */
	uint8_t percent; /**< Interactive brightness as a percentage. */
	bool wrist; /**< Enable raise and lower gestures. */
};

/**
 * @brief Compute limits for the current conditions from a fresh copy.
 * @param user Current preferences, including edits made during power saving.
 * @param saving Power saving is enabled.
 * @return Effective limits for display and motion consumers.
 */
static inline struct power_preferences power_effective(struct power_preferences user, bool saving)
{
	if (saving) {
		if (!user.seconds || user.seconds > 5)
			user.seconds = 5;
		if (user.percent > 25)
			user.percent = 25;
		user.wrist = false;
	}
	return user;
}

#endif
