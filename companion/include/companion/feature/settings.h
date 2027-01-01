/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The settings a phone may see and change. On the companion's thread only.
 */
#ifndef COMPANION_FEATURE_SETTINGS_H
#define COMPANION_FEATURE_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

/** @brief The settings, as bits for feature_settings::has. */
enum feature_setting {
	FEATURE_BRIGHTNESS = 1 << 0, /**< brightness */
	FEATURE_RAISE_TO_WAKE = 1 << 1, /**< raise_to_wake */
	FEATURE_TIMEOUT = 1 << 2, /**< timeout_s */
	FEATURE_LANGUAGE = 1 << 3, /**< language */
	FEATURE_HOUR12 = 1 << 4, /**< hour12 */
	FEATURE_NAME = 1 << 5, /**< name */
	FEATURE_STEP_GOAL = 1 << 6, /**< step_goal */
	FEATURE_AUTO_TIME = 1 << 7, /**< auto_time */
	FEATURE_AUTO_LANGUAGE = 1 << 8, /**< auto_language */
	FEATURE_QUIET_AUTOMATIC = 1 << 9, /**< quiet_automatic */
	FEATURE_QUIET_FROM = 1 << 10, /**< quiet_from_min */
	FEATURE_QUIET_TO = 1 << 11, /**< quiet_to_min */
	FEATURE_HAPTICS = 1 << 12, /**< haptics */
	FEATURE_SIT = 1 << 13, /**< sit */
	FEATURE_SIT_INTERVAL = 1 << 14, /**< sit_interval_min */
	FEATURE_SIT_FROM = 1 << 15, /**< sit_from_min */
	FEATURE_SIT_TO = 1 << 16, /**< sit_to_min */
	FEATURE_HEART = 1 << 17, /**< heart. Not on a watch without the sensor */
};

/** @brief Values of settings: those whose bit is in has. The others are 0. */
struct feature_settings {
	/** A set of enum feature_setting. */
	uint32_t has;
	/** The screen's brightness in percent, 1 to 100. */
	uint32_t brightness;
	/**
	 * Until the screen turns off, in seconds, at most an hour. 0 for the watch's own choice.
	 */
	uint32_t timeout_s;
	/** Steps to reach in a day, 100 to 100000. */
	uint32_t step_goal;
	/** Local minutes of the day at which Do Not Disturb begins and ends by itself, not equal */
	uint32_t quiet_from_min, quiet_to_min;
	/** Minutes without a walk until the reminder to get up, 15 to 240. */
	uint32_t sit_interval_min;
	/** Local minutes of the day between which it reminds. Not equal. */
	uint32_t sit_from_min, sit_to_min;
	/** Do Not Disturb begins and ends by itself every day. */
	bool quiet_automatic;
	/** The watch vibrates. */
	bool haptics;
	/** There is a reminder to get up. */
	bool sit;
	/** The heart rate is measured now and then while the watch is worn. */
	bool heart;
	/** Raising the wrist turns the screen on. */
	bool raise_to_wake;
	/** The 12-hour clock. */
	bool hour12;
	/** A phone sets clock and zone. If not, the user does: feature_time_set() is refused. */
	bool auto_time;
	/** The language is the phone's. If not, the user has chosen it. */
	bool auto_language;
	/** The language's code, one of feature_languages(). */
	char language[8];
	/** The watch's name, UTF-8, not empty, without control characters. */
	char name[32];
};

/**
 * @brief Get every setting the watch has.
 *
 * @param out Set to them.
 * @return 0, or -EAGAIN while they are being read.
 */
int feature_settings(struct feature_settings *out);

/** @brief The end of feature_settings_set(), on the companion's thread: 0, or -EIO. */
typedef void (*feature_settings_done)(int rc, void *user);

/**
 * @brief Change the settings that @p in has, all of them or none. One that the watch does not have
 * changes nothing, as one that it does not know.
 *
 * A language without auto_language beside it is the phone's own, which counts only while the user
 * leaves the language to the phone. With it, either value, it is what the user wants.
 *
 * @param in   The new values.
 * @param done Called once, unless this fails or the session of @p user ends before. Before this
 *             returns if there is nothing to change.
 * @param user The struct companion_session that asks.
 * @retval 0       Under way.
 * @retval -EINVAL A value is out of range. Nothing changes.
 * @retval -EPERM  The language is the phone's own, and the user has chosen one:
 *                 settings/locale.automatic is off. Nothing changes.
 * @retval -EBUSY  Another one is under way.
 * @retval -EAGAIN The settings are still being read.
 * @retval -EIO    It could not be asked for.
 */
int feature_settings_set(const struct feature_settings *in, feature_settings_done done, void *user);

/** Most languages listed */
#define FEATURE_LANGUAGES_MAX 16

/** @brief A language the watch can show. */
struct feature_language {
	/** Its code, as the setting takes it. */
	char code[8];
	/** Its name in itself. */
	char name[32];
};

/**
 * @brief The languages installed, at most #FEATURE_LANGUAGES_MAX.
 *
 * @param out Set to the list, which stays as it is until the next call.
 * @return How many there are.
 */
unsigned int feature_languages(const struct feature_language **out);

#endif /* COMPANION_FEATURE_SETTINGS_H */
