// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Settings topics.
 */
#include "datacenter/topics/settings.h"

#include "datacenter/fields.h"

/*
 * In the order of the DC_DISPLAY_*, DC_KEYS_*, DC_TIME_*, DC_LOCALE_*, DC_DEVICE_* and DC_HEALTH_*
 * numbers: the set commands' masks follow them
 */
static const struct dc_field display_fields[] = {
	[DC_DISPLAY_BRIGHTNESS] = DC_FIELD(struct dc_settings_display, brightness, DC_U8),
	[DC_DISPLAY_RAISE_TO_WAKE] = DC_FIELD(struct dc_settings_display, raise_to_wake, DC_BOOL),
	[DC_DISPLAY_GLASS] = DC_FIELD(struct dc_settings_display, glass, DC_BOOL),
	[DC_DISPLAY_TIMEOUT_S] = DC_FIELD(struct dc_settings_display, timeout_s, DC_U16),
};

static const struct dc_field keys_fields[] = {
	[DC_KEYS_SIDE_APP] = DC_FIELD(struct dc_settings_keys, side_app, DC_STR),
	[DC_KEYS_CROWN_LONG] = DC_FIELD(struct dc_settings_keys, crown_long, DC_U8),
};

static const struct dc_field time_fields[] = {
	[DC_TIME_ZONE] = DC_FIELD(struct dc_settings_time, zone, DC_STR),
	[DC_TIME_AUTOMATIC] = DC_FIELD(struct dc_settings_time, automatic, DC_BOOL),
};

static const struct dc_field locale_fields[] = {
	[DC_LOCALE_LANGUAGE] = DC_FIELD(struct dc_settings_locale, language, DC_STR),
	[DC_LOCALE_HOUR12] = DC_FIELD(struct dc_settings_locale, hour12, DC_BOOL),
	[DC_LOCALE_AUTOMATIC] = DC_FIELD(struct dc_settings_locale, automatic, DC_BOOL),
};

static const struct dc_field device_fields[] = {
	[DC_DEVICE_NAME] = DC_FIELD(struct dc_settings_device, name, DC_STR),
};

static const struct dc_field health_fields[] = {
	[DC_HEALTH_STEP_GOAL] = DC_FIELD(struct dc_settings_health, step_goal, DC_U32),
};

static const struct dc_field quiet_fields[] = {
	[DC_QUIET_AUTOMATIC] = DC_FIELD(struct dc_settings_quiet, automatic, DC_BOOL),
	[DC_QUIET_FROM_MIN] = DC_FIELD(struct dc_settings_quiet, from_min, DC_U16),
	[DC_QUIET_TO_MIN] = DC_FIELD(struct dc_settings_quiet, to_min, DC_U16),
};

static const struct dc_field haptics_fields[] = {
	[DC_HAPTICS_ON] = DC_FIELD(struct dc_settings_haptics, on, DC_BOOL),
};

static const struct dc_field sit_fields[] = {
	[DC_SIT_ON] = DC_FIELD(struct dc_settings_sit, on, DC_BOOL),
	[DC_SIT_INTERVAL_MIN] = DC_FIELD(struct dc_settings_sit, interval_min, DC_U16),
	[DC_SIT_FROM_MIN] = DC_FIELD(struct dc_settings_sit, from_min, DC_U16),
	[DC_SIT_TO_MIN] = DC_FIELD(struct dc_settings_sit, to_min, DC_U16),
};

static const struct dc_field heart_fields[] = {
	[DC_HEART_ON] = DC_FIELD(struct dc_settings_heart, on, DC_BOOL),
};

DC_STATE_DEFINE(dc_settings_display, "settings/display", struct dc_settings_display,
		display_fields);
DC_STATE_DEFINE(dc_settings_keys, "settings/keys", struct dc_settings_keys, keys_fields);
DC_STATE_DEFINE(dc_settings_time, "settings/time", struct dc_settings_time, time_fields);
DC_STATE_DEFINE(dc_settings_locale, "settings/locale", struct dc_settings_locale, locale_fields);
DC_STATE_DEFINE(dc_settings_device, "settings/device", struct dc_settings_device, device_fields);
DC_STATE_DEFINE(dc_settings_health, "settings/health", struct dc_settings_health, health_fields);
DC_STATE_DEFINE(dc_settings_quiet, "settings/quiet", struct dc_settings_quiet, quiet_fields);
DC_STATE_DEFINE(dc_settings_haptics, "settings/haptics", struct dc_settings_haptics,
		haptics_fields);
DC_STATE_DEFINE(dc_settings_sit, "settings/sit", struct dc_settings_sit, sit_fields);
DC_STATE_DEFINE(dc_settings_heart, "settings/heart", struct dc_settings_heart, heart_fields);
DC_SET_DEFINE(dc_settings_display_set, "settings/display_set", struct dc_settings_display,
	      display_fields);
DC_SET_DEFINE(dc_settings_keys_set, "settings/keys_set", struct dc_settings_keys, keys_fields);
DC_SET_DEFINE(dc_settings_time_set, "settings/time_set", struct dc_settings_time, time_fields);
DC_SET_DEFINE(dc_settings_locale_set, "settings/locale_set", struct dc_settings_locale,
	      locale_fields);
DC_SET_DEFINE(dc_settings_device_set, "settings/device_set", struct dc_settings_device,
	      device_fields);
DC_SET_DEFINE(dc_settings_health_set, "settings/health_set", struct dc_settings_health,
	      health_fields);
DC_SET_DEFINE(dc_settings_quiet_set, "settings/quiet_set", struct dc_settings_quiet, quiet_fields);
DC_SET_DEFINE(dc_settings_haptics_set, "settings/haptics_set", struct dc_settings_haptics,
	      haptics_fields);
DC_SET_DEFINE(dc_settings_sit_set, "settings/sit_set", struct dc_settings_sit, sit_fields);
DC_SET_DEFINE(dc_settings_heart_set, "settings/heart_set", struct dc_settings_heart, heart_fields);

/* The headers' argument structs are what the commands take */
_Static_assert(sizeof(struct dc_settings_display_set) ==
		       DC_SET_ARGS_SIZE(struct dc_settings_display),
	       "settings/display_set arguments");
_Static_assert(sizeof(struct dc_settings_keys_set) == DC_SET_ARGS_SIZE(struct dc_settings_keys),
	       "settings/keys_set arguments");
_Static_assert(sizeof(struct dc_settings_time_set) == DC_SET_ARGS_SIZE(struct dc_settings_time),
	       "settings/time_set arguments");
_Static_assert(sizeof(struct dc_settings_locale_set) == DC_SET_ARGS_SIZE(struct dc_settings_locale),
	       "settings/locale_set arguments");
_Static_assert(sizeof(struct dc_settings_device_set) == DC_SET_ARGS_SIZE(struct dc_settings_device),
	       "settings/device_set arguments");
_Static_assert(sizeof(struct dc_settings_health_set) == DC_SET_ARGS_SIZE(struct dc_settings_health),
	       "settings/health_set arguments");
_Static_assert(sizeof(struct dc_settings_quiet_set) == DC_SET_ARGS_SIZE(struct dc_settings_quiet),
	       "settings/quiet_set arguments");
_Static_assert(sizeof(struct dc_settings_haptics_set) ==
		       DC_SET_ARGS_SIZE(struct dc_settings_haptics),
	       "settings/haptics_set arguments");
_Static_assert(sizeof(struct dc_settings_sit_set) == DC_SET_ARGS_SIZE(struct dc_settings_sit),
	       "settings/sit_set arguments");
_Static_assert(sizeof(struct dc_settings_heart_set) == DC_SET_ARGS_SIZE(struct dc_settings_heart),
	       "settings/heart_set arguments");
