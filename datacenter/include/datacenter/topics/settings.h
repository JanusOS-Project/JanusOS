/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Settings topics, owned by the settings service, which also persists them.
 */
#ifndef DATACENTER_TOPICS_SETTINGS_H
#define DATACENTER_TOPICS_SETTINGS_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What a long press on the crown does. */
enum dc_crown_long {
	DC_CROWN_LONG_NONE, /**< Nothing. */
	DC_CROWN_LONG_WORKOUT, /**< Start a workout. */
	DC_CROWN_LONG_FLASHLIGHT, /**< Turn the flashlight on. */
};

/** Fields of struct dc_settings_display, by number: bit i of a display_set mask is field i. */
enum {
	DC_DISPLAY_BRIGHTNESS, /**< brightness */
	DC_DISPLAY_RAISE_TO_WAKE, /**< raise_to_wake */
	DC_DISPLAY_GLASS, /**< glass */
	DC_DISPLAY_TIMEOUT_S, /**< timeout_s */
};

/** Longest dc_settings_display::timeout_s. */
#define DC_DISPLAY_TIMEOUT_MAX_S 3600

/** Display settings. */
struct dc_settings_display {
	/** Brightness, 0 to 100. */
	uint8_t brightness;
	/** 1 to turn the screen on when the wrist is raised. */
	uint8_t raise_to_wake;
	/** 1 for the glass material, when the theme supports it. */
	uint8_t glass;
	/**
	 * Seconds before the screen turns off, at most #DC_DISPLAY_TIMEOUT_MAX_S. Zero uses the
	 * port default.
	 */
	uint16_t timeout_s;
};

/** Arguments of "settings/display_set": only the fields marked in mask change. */
struct dc_settings_display_set {
	/** Bit i set: field i (DC_DISPLAY_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_display v;
};

/** Fields of struct dc_settings_keys, by number: bit i of a keys_set mask is field i. */
enum {
	DC_KEYS_SIDE_APP, /**< side_app */
	DC_KEYS_CROWN_LONG, /**< crown_long */
};

/** Key settings. */
struct dc_settings_keys {
	/** App launched by the side button. */
	char side_app[24];
	/** An enum dc_crown_long. */
	uint8_t crown_long;
};

/** Arguments of "settings/keys_set": only the fields marked in mask change. */
struct dc_settings_keys_set {
	/** Bit i set: field i (DC_KEYS_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_keys v;
};

/** Fields of struct dc_settings_time, by number: bit i of a time_set mask is field i. */
enum {
	DC_TIME_ZONE, /**< zone */
	DC_TIME_AUTOMATIC, /**< automatic */
};

/** Time settings. */
struct dc_settings_time {
	/**
	 * Time zone, an IANA name such as "Europe/London", or a fixed offset from UTC,
	 * "UTC+hh:mm" or "UTC-hh:mm" up to 14:00, for a zone whose name "time/zone" does not
	 * know. The time service works the offset from UTC out from it; any other name counts as
	 * its default zone.
	 */
	char zone[32];
	/**
	 * 1, the default, if a phone sets the clock and the zone, 0 if its user does. It says
	 * something only while the watch knows a phone (phone/link): the companion sets it back
	 * to 1 whenever the watch knows none.
	 */
	uint8_t automatic;
};

/** Arguments of "settings/time_set": only the fields marked in mask change. */
struct dc_settings_time_set {
	/** Bit i set: field i (DC_TIME_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_time v;
};

/** Fields of struct dc_settings_locale, by number: bit i of a locale_set mask is field i. */
enum {
	DC_LOCALE_LANGUAGE, /**< language */
	DC_LOCALE_HOUR12, /**< hour12 */
	DC_LOCALE_AUTOMATIC, /**< automatic */
};

/** Language and clock format. */
struct dc_settings_locale {
	/**
	 * Language of the interface, the name of a language pack such as "en" or "zh". One without
	 * a pack falls back to English, as any text missing from a pack does.
	 */
	char language[8];
	/** 1 for the 12-hour clock, 0 for the 24-hour clock. */
	uint8_t hour12;
	/**
	 * 1, the default, if the language is the phone's, which sets it, 0 if the watch's user has
	 * chosen it. It says something only while the watch knows a phone (phone/link): the
	 * companion sets it back to 1 whenever the watch knows none.
	 */
	uint8_t automatic;
};

/** Arguments of "settings/locale_set": only the fields marked in mask change. */
struct dc_settings_locale_set {
	/** Bit i set: field i (DC_LOCALE_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_locale v;
};

/** Fields of struct dc_settings_device, by number: bit i of a device_set mask is field i. */
enum {
	DC_DEVICE_NAME, /**< name */
};

/** The device's own settings. */
struct dc_settings_device {
	/**
	 * The name the device goes by, UTF-8: not empty and without control characters.
	 * CONFIG_JANUS_DEVICE_NAME while none is set.
	 */
	char name[32];
};

/** Arguments of "settings/device_set": only the fields marked in mask change. */
struct dc_settings_device_set {
	/** Bit i set: field i (DC_DEVICE_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_device v;
};

/** Fields of struct dc_settings_health, by number: bit i of a health_set mask is field i. */
enum {
	DC_HEALTH_STEP_GOAL, /**< step_goal */
};

/** Smallest daily step goal. */
#define DC_STEP_GOAL_MIN 100
/** Largest daily step goal. */
#define DC_STEP_GOAL_MAX 100000

/** Health settings. */
struct dc_settings_health {
	/**
	 * Steps to reach in a day, #DC_STEP_GOAL_MIN to #DC_STEP_GOAL_MAX.
	 * CONFIG_JANUS_HEALTH_STEP_GOAL while none is set.
	 */
	uint32_t step_goal;
};

/** Arguments of "settings/health_set": only the fields marked in mask change. */
struct dc_settings_health_set {
	/** Bit i set: field i (DC_HEALTH_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_health v;
};

/** Minutes in a day. A moment of the day is a minute of it, from 0 to one less. */
#define DC_DAY_MIN 1440

/** Fields of struct dc_settings_quiet, by number: bit i of a quiet_set mask is field i. */
enum {
	DC_QUIET_AUTOMATIC, /**< automatic */
	DC_QUIET_FROM_MIN, /**< from_min */
	DC_QUIET_TO_MIN, /**< to_min */
};

/** Do Not Disturb by the time of day. Whether it is on now is "quiet/now". */
struct dc_settings_quiet {
	/** 1 to have it on every day from from_min until to_min. */
	uint8_t automatic;
	/** The local minute of the day it begins at. Not to_min. */
	uint16_t from_min;
	/** The local minute of the day it ends at; below from_min on the next day. */
	uint16_t to_min;
};

/** Arguments of "settings/quiet_set": only the fields marked in mask change. */
struct dc_settings_quiet_set {
	/** Bit i set: field i (DC_QUIET_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_quiet v;
};

/** Fields of struct dc_settings_haptics, by number: bit i of a haptics_set mask is field i. */
enum {
	DC_HAPTICS_ON, /**< on */
};

/** Whether the watch vibrates. */
struct dc_settings_haptics {
	/** 1 to let the motor run, 0 to keep it still whatever asks for it. */
	uint8_t on;
};

/** Arguments of "settings/haptics_set": only the fields marked in mask change. */
struct dc_settings_haptics_set {
	/** Bit i set: field i (DC_HAPTICS_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_haptics v;
};

/** Fields of struct dc_settings_sit, by number: bit i of a sit_set mask is field i. */
enum {
	DC_SIT_ON, /**< on */
	DC_SIT_INTERVAL_MIN, /**< interval_min */
	DC_SIT_FROM_MIN, /**< from_min */
	DC_SIT_TO_MIN, /**< to_min */
};

/** Shortest time without a walk before the watch says so, in minutes. */
#define DC_SIT_INTERVAL_LEAST 15
/** Longest one. */
#define DC_SIT_INTERVAL_MOST 240

/** The reminder to get up. */
struct dc_settings_sit {
	/** 1 to be reminded. 0 until somebody asks for it. */
	uint8_t on;
	/** Minutes without a walk, #DC_SIT_INTERVAL_LEAST to #DC_SIT_INTERVAL_MOST. */
	uint16_t interval_min;
	/** The local minute of the day from which on it reminds. Not to_min. */
	uint16_t from_min;
	/** The local minute of the day until which it does; below from_min on the next day. */
	uint16_t to_min;
};

/** Arguments of "settings/sit_set": only the fields marked in mask change. */
struct dc_settings_sit_set {
	/** Bit i set: field i (DC_SIT_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_sit v;
};

/** Fields of struct dc_settings_heart, by number: bit i of a heart_set mask is field i. */
enum {
	DC_HEART_ON, /**< on */
};

/**
 * The heart rate through the day. It is there on every watch: whether this one has the sensor is
 * for "health/hr_measure" to say, and a page or a phone leaves the setting out without it.
 */
struct dc_settings_heart {
	/** 1 to measure now and then while the watch is worn. 0: only while its page is open. */
	uint8_t on;
};

/** Arguments of "settings/heart_set": only the fields marked in mask change. */
struct dc_settings_heart_set {
	/** Bit i set: field i (DC_HEART_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_settings_heart v;
};

/** State "settings/display". */
extern const struct dc_topic dc_settings_display;
/** State "settings/keys". */
extern const struct dc_topic dc_settings_keys;
/** State "settings/time". */
extern const struct dc_topic dc_settings_time;
/** State "settings/locale". */
extern const struct dc_topic dc_settings_locale;
/** State "settings/device". */
extern const struct dc_topic dc_settings_device;
/** State "settings/health". */
extern const struct dc_topic dc_settings_health;
/** State "settings/quiet". */
extern const struct dc_topic dc_settings_quiet;
/** State "settings/haptics". */
extern const struct dc_topic dc_settings_haptics;
/** State "settings/sit". */
extern const struct dc_topic dc_settings_sit;
/** State "settings/heart". */
extern const struct dc_topic dc_settings_heart;
/**
 * Command "settings/display_set": change some display settings. Arguments: struct
 * dc_settings_display_set; no result. #DC_EINVAL, changing nothing, for a mask of 0, a bit
 * past the fields or a value out of range; #DC_ENODATA while the settings are still being read
 * at boot. The new settings/display is published before the reply.
 */
extern const struct dc_topic dc_settings_display_set;
/** Command "settings/keys_set": as settings/display_set. Arguments: struct dc_settings_keys_set. */
extern const struct dc_topic dc_settings_keys_set;
/**
 * Command "settings/time_set": as settings/display_set; a zone must not be empty. Arguments:
 * struct dc_settings_time_set.
 */
extern const struct dc_topic dc_settings_time_set;
/**
 * Command "settings/locale_set": as settings/display_set; a language must not be empty and
 * holds only lower-case letters and '-'. Arguments: struct dc_settings_locale_set.
 */
extern const struct dc_topic dc_settings_locale_set;
/**
 * Command "settings/device_set": as settings/display_set; a name must be valid UTF-8, not empty
 * and without control characters (U+0000 to U+001F and U+007F to U+009F). Arguments: struct
 * dc_settings_device_set.
 */
extern const struct dc_topic dc_settings_device_set;
/**
 * Command "settings/health_set": as settings/display_set. Arguments: struct dc_settings_health_set.
 */
extern const struct dc_topic dc_settings_health_set;
/**
 * Command "settings/quiet_set": as settings/display_set; the two moments must differ once both are
 * as asked. Arguments: struct dc_settings_quiet_set.
 */
extern const struct dc_topic dc_settings_quiet_set;
/**
 * Command "settings/haptics_set": as settings/display_set. Arguments: struct
 * dc_settings_haptics_set.
 */
extern const struct dc_topic dc_settings_haptics_set;
/** Command "settings/sit_set": as settings/quiet_set. Arguments: struct dc_settings_sit_set. */
extern const struct dc_topic dc_settings_sit_set;
/**
 * Command "settings/heart_set": as settings/display_set. Arguments: struct dc_settings_heart_set.
 */
extern const struct dc_topic dc_settings_heart_set;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_SETTINGS_H */
