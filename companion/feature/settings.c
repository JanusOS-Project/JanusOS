// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The settings a phone may see and change, from the settings service. They are in nine of its
 * states, each with a command of its own, so a change is checked here as a whole before the first
 * command goes out: the checks are those of services/settings/table.c, or stricter.
 */
#include "companion/feature/settings.h"

#include "companion/feature/activity.h"
#include "feature/languages.h"
#include "feature/text.h"
#include "host/host.h"

#include "datacenter/topics/settings.h"
#include "osal/log.h"
#include "resources/path.h"

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

/* How long the service may take to answer */
#define CALL_MS 2000

_Static_assert(sizeof(((struct feature_settings *)0)->language) ==
			       sizeof(((struct dc_settings_locale *)0)->language) &&
		       sizeof(((struct feature_settings *)0)->name) ==
			       sizeof(((struct dc_settings_device *)0)->name),
	       "the texts are copied as a whole");

static struct {
	/* Under way; and who asked, NULL if that session has ended */
	bool busy;
	feature_settings_done done;
	void *user;
	/* What is still to be set */
	struct feature_settings left;
} s_op;

static struct feature_language s_languages[FEATURE_LANGUAGES_MAX];
static unsigned int s_language_count;
static unsigned int s_language_revision;
static bool s_languages_read;

int feature_settings(struct feature_settings *out)
{
	struct dc_settings_display display;
	struct dc_settings_locale locale;
	struct dc_settings_device device;
	struct dc_settings_health health;
	struct dc_settings_time time;
	struct dc_settings_quiet quiet;
	struct dc_settings_haptics haptics;
	struct dc_settings_sit sit;
	struct dc_settings_heart heart;

	if (dc_read(&dc_settings_display, &display, sizeof(display)) != DC_OK ||
	    dc_read(&dc_settings_locale, &locale, sizeof(locale)) != DC_OK ||
	    dc_read(&dc_settings_device, &device, sizeof(device)) != DC_OK ||
	    dc_read(&dc_settings_health, &health, sizeof(health)) != DC_OK ||
	    dc_read(&dc_settings_time, &time, sizeof(time)) != DC_OK ||
	    dc_read(&dc_settings_quiet, &quiet, sizeof(quiet)) != DC_OK ||
	    dc_read(&dc_settings_haptics, &haptics, sizeof(haptics)) != DC_OK ||
	    dc_read(&dc_settings_sit, &sit, sizeof(sit)) != DC_OK ||
	    dc_read(&dc_settings_heart, &heart, sizeof(heart)) != DC_OK)
		return -EAGAIN;
	memset(out, 0, sizeof(*out));
	out->has = FEATURE_BRIGHTNESS | FEATURE_RAISE_TO_WAKE | FEATURE_TIMEOUT | FEATURE_LANGUAGE |
		   FEATURE_HOUR12 | FEATURE_NAME | FEATURE_STEP_GOAL | FEATURE_AUTO_TIME |
		   FEATURE_AUTO_LANGUAGE | FEATURE_QUIET_AUTOMATIC | FEATURE_QUIET_FROM |
		   FEATURE_QUIET_TO | FEATURE_HAPTICS | FEATURE_SIT | FEATURE_SIT_INTERVAL |
		   FEATURE_SIT_FROM | FEATURE_SIT_TO;
	/* The watch takes 0 for its own darkest, which is what a phone knows as 1 */
	out->brightness = display.brightness != 0 ? display.brightness : 1;
	out->raise_to_wake = display.raise_to_wake != 0;
	out->timeout_s = display.timeout_s;
	text_clean(out->language, sizeof(out->language), locale.language);
	out->hour12 = locale.hour12 != 0;
	text_clean(out->name, sizeof(out->name), device.name);
	out->step_goal = health.step_goal;
	out->auto_time = time.automatic != 0;
	out->auto_language = locale.automatic != 0;
	out->quiet_automatic = quiet.automatic != 0;
	out->quiet_from_min = quiet.from_min;
	out->quiet_to_min = quiet.to_min;
	out->haptics = haptics.on != 0;
	out->sit = sit.on != 0;
	out->sit_interval_min = sit.interval_min;
	out->sit_from_min = sit.from_min;
	out->sit_to_min = sit.to_min;
	/* The settings service has it on every watch */
	if (feature_has_heart()) {
		out->has |= FEATURE_HEART;
		out->heart = heart.on != 0;
	}
	return 0;
}

unsigned int feature_languages(const struct feature_language **out)
{
	unsigned int revision = resource_revision();

	if (!s_languages_read || revision != s_language_revision) {
		s_language_count = languages_read(s_languages, FEATURE_LANGUAGES_MAX);
		s_language_revision = revision;
		s_languages_read = true;
	}
	*out = s_languages;
	return s_language_count;
}

static bool is_installed(const char *code)
{
	const struct feature_language *list;
	unsigned int count = feature_languages(&list);

	for (unsigned int i = 0; i < count; i++) {
		if (strcmp(list[i].code, code) == 0)
			return true;
	}
	return false;
}

/* A period of the day as it would be, the moments that in does not have being those of now */
static bool is_period(const struct feature_settings *in, uint32_t from_bit, uint32_t from,
		      uint32_t from_now, uint32_t to_bit, uint32_t to, uint32_t to_now)
{
	if (!(in->has & (from_bit | to_bit)))
		return true;
	from = in->has & from_bit ? from : from_now;
	to = in->has & to_bit ? to : to_now;
	return from < DC_DAY_MIN && to < DC_DAY_MIN && from != to;
}

static bool is_valid(const struct feature_settings *in, const struct feature_settings *now)
{
	if (!is_period(in, FEATURE_QUIET_FROM, in->quiet_from_min, now->quiet_from_min,
		       FEATURE_QUIET_TO, in->quiet_to_min, now->quiet_to_min) ||
	    !is_period(in, FEATURE_SIT_FROM, in->sit_from_min, now->sit_from_min, FEATURE_SIT_TO,
		       in->sit_to_min, now->sit_to_min))
		return false;
	if ((in->has & FEATURE_SIT_INTERVAL) && (in->sit_interval_min < DC_SIT_INTERVAL_LEAST ||
						 in->sit_interval_min > DC_SIT_INTERVAL_MOST))
		return false;
	if ((in->has & FEATURE_BRIGHTNESS) && (in->brightness < 1 || in->brightness > 100))
		return false;
	if ((in->has & FEATURE_TIMEOUT) && in->timeout_s > DC_DISPLAY_TIMEOUT_MAX_S)
		return false;
	if ((in->has & FEATURE_STEP_GOAL) &&
	    (in->step_goal < DC_STEP_GOAL_MIN || in->step_goal > DC_STEP_GOAL_MAX))
		return false;
	if ((in->has & FEATURE_NAME) && !text_is_name(in->name, sizeof(in->name)))
		return false;
	return !(in->has & FEATURE_LANGUAGE) ||
	       (memchr(in->language, '\0', sizeof(in->language)) != NULL &&
		is_installed(in->language));
}

/* A language alone is the phone's own, which does not count once the user has chosen one */
static bool is_allowed(const struct feature_settings *in, const struct feature_settings *now)
{
	return !(in->has & FEATURE_LANGUAGE) || (in->has & FEATURE_AUTO_LANGUAGE) ||
	       now->auto_language;
}

static void on_set(int status, const void *result, void *user);

static int call(const struct dc_topic *set, const void *args, size_t size)
{
	return dc_call(set, args, size, host_exec(), on_set, NULL, CALL_MS, NULL) == DC_OK ? 0 :
											     -EIO;
}

static int set_display(const struct feature_settings *in)
{
	struct dc_settings_display_set a = { 0 };

	if (in->has & FEATURE_BRIGHTNESS)
		a.mask |= 1u << DC_DISPLAY_BRIGHTNESS;
	if (in->has & FEATURE_RAISE_TO_WAKE)
		a.mask |= 1u << DC_DISPLAY_RAISE_TO_WAKE;
	if (in->has & FEATURE_TIMEOUT)
		a.mask |= 1u << DC_DISPLAY_TIMEOUT_S;
	a.v.brightness = (uint8_t)in->brightness;
	a.v.raise_to_wake = in->raise_to_wake;
	a.v.timeout_s = (uint16_t)in->timeout_s;
	return call(&dc_settings_display_set, &a, sizeof(a));
}

static int set_locale(const struct feature_settings *in)
{
	struct dc_settings_locale_set a = { 0 };

	if (in->has & FEATURE_LANGUAGE)
		a.mask |= 1u << DC_LOCALE_LANGUAGE;
	if (in->has & FEATURE_HOUR12)
		a.mask |= 1u << DC_LOCALE_HOUR12;
	if (in->has & FEATURE_AUTO_LANGUAGE)
		a.mask |= 1u << DC_LOCALE_AUTOMATIC;
	memcpy(a.v.language, in->language, sizeof(a.v.language));
	a.v.hour12 = in->hour12;
	a.v.automatic = in->auto_language;
	return call(&dc_settings_locale_set, &a, sizeof(a));
}

static int set_device(const struct feature_settings *in)
{
	struct dc_settings_device_set a = { .mask = 1u << DC_DEVICE_NAME };

	memcpy(a.v.name, in->name, sizeof(a.v.name));
	return call(&dc_settings_device_set, &a, sizeof(a));
}

static int set_health(const struct feature_settings *in)
{
	const struct dc_settings_health_set a = {
		.mask = 1u << DC_HEALTH_STEP_GOAL,
		.v.step_goal = in->step_goal,
	};

	return call(&dc_settings_health_set, &a, sizeof(a));
}

static int set_time(const struct feature_settings *in)
{
	const struct dc_settings_time_set a = {
		.mask = 1u << DC_TIME_AUTOMATIC,
		.v.automatic = in->auto_time,
	};

	return call(&dc_settings_time_set, &a, sizeof(a));
}

static int set_quiet(const struct feature_settings *in)
{
	struct dc_settings_quiet_set a = { 0 };

	if (in->has & FEATURE_QUIET_AUTOMATIC)
		a.mask |= 1u << DC_QUIET_AUTOMATIC;
	if (in->has & FEATURE_QUIET_FROM)
		a.mask |= 1u << DC_QUIET_FROM_MIN;
	if (in->has & FEATURE_QUIET_TO)
		a.mask |= 1u << DC_QUIET_TO_MIN;
	a.v.automatic = in->quiet_automatic;
	a.v.from_min = (uint16_t)in->quiet_from_min;
	a.v.to_min = (uint16_t)in->quiet_to_min;
	return call(&dc_settings_quiet_set, &a, sizeof(a));
}

static int set_haptics(const struct feature_settings *in)
{
	const struct dc_settings_haptics_set a = {
		.mask = 1u << DC_HAPTICS_ON,
		.v.on = in->haptics,
	};

	return call(&dc_settings_haptics_set, &a, sizeof(a));
}

static int set_sit(const struct feature_settings *in)
{
	struct dc_settings_sit_set a = { 0 };

	if (in->has & FEATURE_SIT)
		a.mask |= 1u << DC_SIT_ON;
	if (in->has & FEATURE_SIT_INTERVAL)
		a.mask |= 1u << DC_SIT_INTERVAL_MIN;
	if (in->has & FEATURE_SIT_FROM)
		a.mask |= 1u << DC_SIT_FROM_MIN;
	if (in->has & FEATURE_SIT_TO)
		a.mask |= 1u << DC_SIT_TO_MIN;
	a.v.on = in->sit;
	a.v.interval_min = (uint16_t)in->sit_interval_min;
	a.v.from_min = (uint16_t)in->sit_from_min;
	a.v.to_min = (uint16_t)in->sit_to_min;
	return call(&dc_settings_sit_set, &a, sizeof(a));
}

static int set_heart(const struct feature_settings *in)
{
	const struct dc_settings_heart_set a = {
		.mask = 1u << DC_HEART_ON,
		.v.on = in->heart,
	};

	return call(&dc_settings_heart_set, &a, sizeof(a));
}

/*
 * The commands, and the settings each one changes. The locale's is the first: it goes out as
 * is_allowed() has just looked, and not after a wait in which the user could choose a language
 */
static const struct {
	uint32_t settings;
	int (*set)(const struct feature_settings *in);
} s_steps[] = {
	{ FEATURE_LANGUAGE | FEATURE_HOUR12 | FEATURE_AUTO_LANGUAGE, set_locale },
	{ FEATURE_BRIGHTNESS | FEATURE_RAISE_TO_WAKE | FEATURE_TIMEOUT, set_display },
	{ FEATURE_NAME, set_device },
	{ FEATURE_STEP_GOAL, set_health },
	{ FEATURE_AUTO_TIME, set_time },
	{ FEATURE_QUIET_AUTOMATIC | FEATURE_QUIET_FROM | FEATURE_QUIET_TO, set_quiet },
	{ FEATURE_HAPTICS, set_haptics },
	{ FEATURE_SIT | FEATURE_SIT_INTERVAL | FEATURE_SIT_FROM | FEATURE_SIT_TO, set_sit },
	{ FEATURE_HEART, set_heart },
};

/* The next command: 1 if one is under way, 0 if none is left, or -EIO */
static int next(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_steps); i++) {
		if (!(s_op.left.has & s_steps[i].settings))
			continue;
		if (s_steps[i].set(&s_op.left) != 0)
			return -EIO;
		s_op.left.has &= ~s_steps[i].settings;
		return 1;
	}
	return 0;
}

static void finish(int rc)
{
	s_op.busy = false;
	if (rc != 0)
		LOG_WRN("cannot change the settings (%d)", rc);
	if (s_op.user != NULL)
		s_op.done(rc, s_op.user);
}

static void on_set(int status, const void *result, void *user)
{
	int rc = status == DC_OK ? next() : -EIO;

	(void)result;
	(void)user;
	if (rc <= 0)
		finish(rc);
}

int feature_settings_set(const struct feature_settings *in, feature_settings_done done, void *user)
{
	struct feature_settings now;
	int rc;

	if (feature_settings(&now) != 0)
		return -EAGAIN;
	if (!is_valid(in, &now))
		return -EINVAL;
	if (s_op.busy)
		return -EBUSY;
	if (!is_allowed(in, &now))
		return -EPERM;
	s_op.left = *in;
	/* One that this watch does not have is left alone */
	s_op.left.has &= now.has;
	s_op.done = done;
	s_op.user = user;
	rc = next();
	if (rc < 0)
		return rc;
	s_op.busy = rc > 0;
	/* There was nothing to change */
	if (rc == 0)
		finish(0);
	return 0;
}

/* What has been asked for is done to its end: a change is never left half made */
void feature_settings_ended(struct companion_session *s)
{
	if (s_op.busy && s_op.user == s)
		s_op.user = NULL;
}
