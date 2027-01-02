// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The settings service, 0x0004: the tree of optional values, from and to the feature's set of them.
 */
#include "janus/session.h"

#include "companion/feature/settings.h"
#include "janus/companion/v1/settings.pb.h"

#include <errno.h>
#include <string.h>

#define GET 1
#define SET 2

_Static_assert(sizeof(((jcp_LocaleSettings *)0)->language) ==
			       sizeof(((struct feature_settings *)0)->language) &&
		       sizeof(((jcp_DeviceSettings *)0)->name) ==
			       sizeof(((struct feature_settings *)0)->name),
	       "the texts are copied as a whole");

static void to_tree(jcp_Settings *t, const struct feature_settings *f)
{
	t->has_display = true;
	t->display.has_brightness = f->has & FEATURE_BRIGHTNESS;
	t->display.brightness = f->brightness;
	t->display.has_raise_to_wake = f->has & FEATURE_RAISE_TO_WAKE;
	t->display.raise_to_wake = f->raise_to_wake;
	t->display.has_timeout_s = f->has & FEATURE_TIMEOUT;
	t->display.timeout_s = f->timeout_s;
	t->has_locale = true;
	t->locale.has_language = f->has & FEATURE_LANGUAGE;
	memcpy(t->locale.language, f->language, sizeof(t->locale.language));
	t->locale.has_hour12 = f->has & FEATURE_HOUR12;
	t->locale.hour12 = f->hour12;
	t->locale.has_automatic = f->has & FEATURE_AUTO_LANGUAGE;
	t->locale.automatic = f->auto_language;
	t->has_device = true;
	t->device.has_name = f->has & FEATURE_NAME;
	memcpy(t->device.name, f->name, sizeof(t->device.name));
	t->has_goals = true;
	t->goals.has_steps = f->has & FEATURE_STEP_GOAL;
	t->goals.steps = f->step_goal;
	t->has_time = true;
	t->time.has_automatic = f->has & FEATURE_AUTO_TIME;
	t->time.automatic = f->auto_time;
	t->has_quiet = true;
	t->quiet.has_automatic = f->has & FEATURE_QUIET_AUTOMATIC;
	t->quiet.automatic = f->quiet_automatic;
	t->quiet.has_from_min = f->has & FEATURE_QUIET_FROM;
	t->quiet.from_min = f->quiet_from_min;
	t->quiet.has_to_min = f->has & FEATURE_QUIET_TO;
	t->quiet.to_min = f->quiet_to_min;
	t->has_haptics = true;
	t->haptics.has_on = f->has & FEATURE_HAPTICS;
	t->haptics.on = f->haptics;
	t->has_sit = true;
	t->sit.has_on = f->has & FEATURE_SIT;
	t->sit.on = f->sit;
	t->sit.has_interval_min = f->has & FEATURE_SIT_INTERVAL;
	t->sit.interval_min = f->sit_interval_min;
	t->sit.has_from_min = f->has & FEATURE_SIT_FROM;
	t->sit.from_min = f->sit_from_min;
	t->sit.has_to_min = f->has & FEATURE_SIT_TO;
	t->sit.to_min = f->sit_to_min;
	t->has_heart = f->has & FEATURE_HEART;
	t->heart.has_on = f->has & FEATURE_HEART;
	t->heart.on = f->heart;
}

/* A branch that is absent was zeroed: none of its values is there */
static void from_tree(struct feature_settings *f, const jcp_Settings *t)
{
	memset(f, 0, sizeof(*f));
	f->has = (t->display.has_brightness ? FEATURE_BRIGHTNESS : 0u) |
		 (t->display.has_raise_to_wake ? FEATURE_RAISE_TO_WAKE : 0u) |
		 (t->display.has_timeout_s ? FEATURE_TIMEOUT : 0u) |
		 (t->locale.has_language ? FEATURE_LANGUAGE : 0u) |
		 (t->locale.has_hour12 ? FEATURE_HOUR12 : 0u) |
		 (t->locale.has_automatic ? FEATURE_AUTO_LANGUAGE : 0u) |
		 (t->device.has_name ? FEATURE_NAME : 0u) |
		 (t->goals.has_steps ? FEATURE_STEP_GOAL : 0u) |
		 (t->time.has_automatic ? FEATURE_AUTO_TIME : 0u) |
		 (t->quiet.has_automatic ? FEATURE_QUIET_AUTOMATIC : 0u) |
		 (t->quiet.has_from_min ? FEATURE_QUIET_FROM : 0u) |
		 (t->quiet.has_to_min ? FEATURE_QUIET_TO : 0u) |
		 (t->haptics.has_on ? FEATURE_HAPTICS : 0u) | (t->sit.has_on ? FEATURE_SIT : 0u) |
		 (t->sit.has_interval_min ? FEATURE_SIT_INTERVAL : 0u) |
		 (t->sit.has_from_min ? FEATURE_SIT_FROM : 0u) |
		 (t->sit.has_to_min ? FEATURE_SIT_TO : 0u) | (t->heart.has_on ? FEATURE_HEART : 0u);
	f->brightness = t->display.brightness;
	f->raise_to_wake = t->display.raise_to_wake;
	f->timeout_s = t->display.timeout_s;
	memcpy(f->language, t->locale.language, sizeof(f->language));
	f->hour12 = t->locale.hour12;
	f->auto_language = t->locale.automatic;
	memcpy(f->name, t->device.name, sizeof(f->name));
	f->step_goal = t->goals.steps;
	f->auto_time = t->time.automatic;
	f->quiet_automatic = t->quiet.automatic;
	f->quiet_from_min = t->quiet.from_min;
	f->quiet_to_min = t->quiet.to_min;
	f->haptics = t->haptics.on;
	f->sit = t->sit.on;
	f->sit_interval_min = t->sit.interval_min;
	f->sit_from_min = t->sit.from_min;
	f->sit_to_min = t->sit.to_min;
	f->heart = t->heart.on;
}

enum jcp_status jcp_settings_give(pb_ostream_t *out)
{
	struct feature_settings settings;
	jcp_Settings tree = jcp_Settings_init_zero;

	if (feature_settings(&settings) != 0)
		return JCP_NOT_READY;
	to_tree(&tree, &settings);
	return jcp_encode(out, jcp_Settings_fields, &tree);
}

static enum jcp_status take_get(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	(void)s;
	(void)call;
	return jcp_decode_empty(in) ? JCP_OK : JCP_INVALID;
}

static enum jcp_status give_get(const struct jcp_call *call, pb_ostream_t *out)
{
	jcp_GetSettingsResponse response = jcp_GetSettingsResponse_init_zero;
	const struct feature_language *languages;
	struct feature_settings settings;
	unsigned int count;

	(void)call;
	if (feature_settings(&settings) != 0)
		return JCP_NOT_READY;
	response.has_settings = true;
	to_tree(&response.settings, &settings);
	_Static_assert(sizeof(response.languages) / sizeof(response.languages[0]) ==
				       FEATURE_LANGUAGES_MAX &&
			       sizeof(response.languages[0].code) == sizeof(languages->code) &&
			       sizeof(response.languages[0].name) == sizeof(languages->name),
		       "the list is copied as a whole");
	count = feature_languages(&languages);
	for (unsigned int i = 0; i < count; i++) {
		memcpy(response.languages[i].code, languages[i].code, sizeof(languages[i].code));
		memcpy(response.languages[i].name, languages[i].name, sizeof(languages[i].name));
	}
	response.languages_count = (pb_size_t)count;
	return jcp_encode(out, jcp_GetSettingsResponse_fields, &response);
}

static void on_set(int rc, void *user)
{
	jcp_answer(companion_session_data(user), JCP_SETTINGS, SET, rc == 0 ? JCP_OK : JCP_FAILED,
		   NULL);
}

static enum jcp_status take_set(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	struct feature_settings settings;
	jcp_Settings tree;

	(void)call;
	if (!jcp_decode(in, jcp_Settings_fields, &tree))
		return JCP_INVALID;
	from_tree(&settings, &tree);
	switch (feature_settings_set(&settings, on_set, s->host)) {
	case 0:
		return JCP_PENDING;
	case -EINVAL:
		return JCP_INVALID;
	case -EPERM:
		return JCP_DENIED;
	case -EBUSY:
		return JCP_BUSY;
	case -EAGAIN:
		return JCP_NOT_READY;
	default:
		return JCP_FAILED;
	}
}

static enum jcp_status give_set(const struct jcp_call *call, pb_ostream_t *out)
{
	(void)call;
	return jcp_settings_give(out);
}

const struct jcp_method jcp_settings_methods[] = {
	{ JCP_SETTINGS, GET, take_get, give_get, NULL },
	{ JCP_SETTINGS, SET, take_set, give_set, NULL },
	{ 0 },
};
