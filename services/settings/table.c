// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The settings the settings service keeps: one line per state, with its defaults and range
 * check. A new setting is a new line here and its topics in datacenter/topics/settings.c.
 *
 * power/saver is not here: power keeps it itself, as turning it on has rules of its own.
 */
#include "settings/table.h"

#include "datacenter/topics/settings.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The defaults are those the simulator showed before there was a settings service */
static const struct dc_settings_display display_defaults = {
	.brightness = CONFIG_JANUS_SETTINGS_DEFAULT_BRIGHTNESS,
	.raise_to_wake = 1,
	.glass = 0,
#if CONFIG_JANUS_SCREEN_IDLE_MS >= 1000
	.timeout_s = CONFIG_JANUS_SCREEN_IDLE_MS / 1000,
#else
	.timeout_s = 15,
#endif
};

static const struct dc_settings_keys keys_defaults = {
	.side_app = "workout",
	.crown_long = DC_CROWN_LONG_NONE,
};

static const struct dc_settings_time time_defaults = {
	.zone = CONFIG_JANUS_TIME_DEFAULT_ZONE,
	.automatic = 1,
};

static const struct dc_settings_locale locale_defaults = {
	.language = CONFIG_JANUS_SETTINGS_DEFAULT_LANG,
#ifdef CONFIG_JANUS_SETTINGS_DEFAULT_HOUR12
	.hour12 = 1,
#endif
	.automatic = 1,
};

static const struct dc_settings_device device_defaults = {
	.name = CONFIG_JANUS_DEVICE_NAME,
};

static const struct dc_settings_health health_defaults = {
	.step_goal = CONFIG_JANUS_HEALTH_STEP_GOAL,
};

static const struct dc_settings_quiet quiet_defaults = {
	.automatic = 0,
	.from_min = 22 * 60,
	.to_min = 7 * 60,
};

static const struct dc_settings_haptics haptics_defaults = {
	.on = 1,
};

/* Nobody is told to get up who has not asked for it */
static const struct dc_settings_sit sit_defaults = {
	.on = 0,
	.interval_min = 60,
	.from_min = 9 * 60,
	.to_min = 21 * 60,
};

static const struct dc_settings_heart heart_defaults = {
	.on = 1,
};

/* Whether a string field is terminated within its array */
static bool terminated(const char *s, size_t size)
{
	return memchr(s, '\0', size) != NULL;
}

#define BIT(f) (1u << (f))

static uint32_t check_display(const void *value)
{
	const struct dc_settings_display *d = value;
	uint32_t bad = 0;

	if (d->brightness > 100)
		bad |= BIT(DC_DISPLAY_BRIGHTNESS);
	if (d->raise_to_wake > 1)
		bad |= BIT(DC_DISPLAY_RAISE_TO_WAKE);
	if (d->timeout_s > DC_DISPLAY_TIMEOUT_MAX_S)
		bad |= BIT(DC_DISPLAY_TIMEOUT_S);
	if (d->glass > 1)
		bad |= BIT(DC_DISPLAY_GLASS);
	return bad;
}

static uint32_t check_keys(const void *value)
{
	const struct dc_settings_keys *k = value;
	uint32_t bad = 0;

	if (!terminated(k->side_app, sizeof(k->side_app)))
		bad |= BIT(DC_KEYS_SIDE_APP);
	if (k->crown_long > DC_CROWN_LONG_FLASHLIGHT)
		bad |= BIT(DC_KEYS_CROWN_LONG);
	return bad;
}

/* A zone's form only: not empty, terminated. Whether it is known is the time service's call */
static uint32_t check_time(const void *value)
{
	const struct dc_settings_time *t = value;
	uint32_t bad = 0;

	if (t->zone[0] == '\0' || !terminated(t->zone, sizeof(t->zone)))
		bad |= BIT(DC_TIME_ZONE);
	if (t->automatic > 1)
		bad |= BIT(DC_TIME_AUTOMATIC);
	return bad;
}

/*
 * A language is a pack's name: not empty, lower-case letters and '-' ("en", "zh-hans"). Whether
 * there is a pack for it is the text engine's call, which falls back to English.
 */
static bool language_ok(const char *s, size_t size)
{
	if (s[0] == '\0' || !terminated(s, size))
		return false;
	for (; *s != '\0'; s++) {
		if ((*s < 'a' || *s > 'z') && *s != '-')
			return false;
	}
	return true;
}

static uint32_t check_locale(const void *value)
{
	const struct dc_settings_locale *l = value;
	uint32_t bad = 0;

	if (!language_ok(l->language, sizeof(l->language)))
		bad |= BIT(DC_LOCALE_LANGUAGE);
	if (l->hour12 > 1)
		bad |= BIT(DC_LOCALE_HOUR12);
	if (l->automatic > 1)
		bad |= BIT(DC_LOCALE_AUTOMATIC);
	return bad;
}

/*
 * The character at *p, *p then past it: 0, or -1 if what is there is not UTF-8. UTF-8 is the
 * shortest form of a Unicode scalar value: no longer form of it, no surrogate (U+D800 to
 * U+DFFF), nothing past U+10FFFF and no sequence cut short, by the NUL as by any other byte.
 */
static int utf8_next(const uint8_t **p, uint32_t *c)
{
	const uint8_t *s = *p;
	uint32_t min;
	int more;

	if (s[0] < 0x80) {
		more = 0;
		*c = s[0];
		min = 0;
	} else if ((s[0] & 0xe0) == 0xc0) {
		more = 1;
		*c = s[0] & 0x1f;
		min = 0x80;
	} else if ((s[0] & 0xf0) == 0xe0) {
		more = 2;
		*c = s[0] & 0x0f;
		min = 0x800;
	} else if ((s[0] & 0xf8) == 0xf0) {
		more = 3;
		*c = s[0] & 0x07;
		min = 0x10000;
	} else {
		return -1;
	}
	for (int i = 1; i <= more; i++) {
		if ((s[i] & 0xc0) != 0x80)
			return -1;
		*c = *c << 6 | (s[i] & 0x3f);
	}
	if (*c < min || *c > 0x10ffff || (*c >= 0xd800 && *c <= 0xdfff))
		return -1;
	*p = s + 1 + more;
	return 0;
}

/*
 * A name is text people read, in any script: not empty, valid UTF-8, and without control
 * characters, which would show as nothing or break a line: C0 (U+0000 to U+001F), U+007F and
 * C1 (U+0080 to U+009F).
 */
static bool name_ok(const char *s, size_t size)
{
	const uint8_t *p = (const uint8_t *)s;
	uint32_t c;

	if (s[0] == '\0' || !terminated(s, size))
		return false;
	while (*p != '\0') {
		if (utf8_next(&p, &c) != 0 || c < 0x20 || (c >= 0x7f && c <= 0x9f))
			return false;
	}
	return true;
}

static uint32_t check_device(const void *value)
{
	const struct dc_settings_device *d = value;

	return name_ok(d->name, sizeof(d->name)) ? 0 : BIT(DC_DEVICE_NAME);
}

static uint32_t check_health(const void *value)
{
	const struct dc_settings_health *h = value;

	return h->step_goal >= DC_STEP_GOAL_MIN && h->step_goal <= DC_STEP_GOAL_MAX ?
		       0 :
		       BIT(DC_HEALTH_STEP_GOAL);
}

/*
 * The fields out of range of a period of the day, given the bits of its two: both or none. One from
 * a moment until the same one could be none or a whole day, so it is neither. And a default beside
 * a moment that was stored could make just that.
 */
static uint32_t check_period(uint16_t from_min, uint16_t to_min, uint32_t both)
{
	return from_min < DC_DAY_MIN && to_min < DC_DAY_MIN && from_min != to_min ? 0 : both;
}

static uint32_t check_quiet(const void *value)
{
	const struct dc_settings_quiet *q = value;

	return (q->automatic > 1 ? BIT(DC_QUIET_AUTOMATIC) : 0) |
	       check_period(q->from_min, q->to_min, BIT(DC_QUIET_FROM_MIN) | BIT(DC_QUIET_TO_MIN));
}

static uint32_t check_haptics(const void *value)
{
	const struct dc_settings_haptics *h = value;

	return h->on > 1 ? BIT(DC_HAPTICS_ON) : 0;
}

static uint32_t check_heart(const void *value)
{
	const struct dc_settings_heart *h = value;

	return h->on > 1 ? BIT(DC_HEART_ON) : 0;
}

static uint32_t check_sit(const void *value)
{
	const struct dc_settings_sit *s = value;
	uint32_t bad =
		check_period(s->from_min, s->to_min, BIT(DC_SIT_FROM_MIN) | BIT(DC_SIT_TO_MIN));

	if (s->on > 1)
		bad |= BIT(DC_SIT_ON);
	if (s->interval_min < DC_SIT_INTERVAL_LEAST || s->interval_min > DC_SIT_INTERVAL_MOST)
		bad |= BIT(DC_SIT_INTERVAL_MIN);
	return bad;
}

const struct stg_item stg_items[] = {
	{ &dc_settings_display, &dc_settings_display_set, "display", &display_defaults,
	  check_display },
	{ &dc_settings_keys, &dc_settings_keys_set, "keys", &keys_defaults, check_keys },
	{ &dc_settings_time, &dc_settings_time_set, "time", &time_defaults, check_time },
	{ &dc_settings_locale, &dc_settings_locale_set, "locale", &locale_defaults, check_locale },
	{ &dc_settings_device, &dc_settings_device_set, "device", &device_defaults, check_device },
	{ &dc_settings_health, &dc_settings_health_set, "health", &health_defaults, check_health },
	{ &dc_settings_quiet, &dc_settings_quiet_set, "quiet", &quiet_defaults, check_quiet },
	{ &dc_settings_haptics, &dc_settings_haptics_set, "haptics", &haptics_defaults,
	  check_haptics },
	{ &dc_settings_sit, &dc_settings_sit_set, "sit", &sit_defaults, check_sit },
	{ &dc_settings_heart, &dc_settings_heart_set, "heart", &heart_defaults, check_heart },
};

const size_t stg_item_count = DC_ARRAY_SIZE(stg_items);

_Static_assert(DC_ARRAY_SIZE(stg_items) <= STG_ITEM_MAX, "settings table");
_Static_assert(sizeof(struct dc_settings_display) <= sizeof(union stg_value), "display");
_Static_assert(sizeof(struct dc_settings_keys) <= sizeof(union stg_value), "keys");
_Static_assert(sizeof(struct dc_settings_time) <= sizeof(union stg_value), "time");
_Static_assert(sizeof(struct dc_settings_locale) <= sizeof(union stg_value), "locale");
_Static_assert(sizeof(struct dc_settings_device) <= sizeof(union stg_value), "device");
_Static_assert(sizeof(struct dc_settings_health) <= sizeof(union stg_value), "health");
_Static_assert(sizeof(struct dc_settings_quiet) <= sizeof(union stg_value), "quiet");
_Static_assert(sizeof(struct dc_settings_haptics) <= sizeof(union stg_value), "haptics");
_Static_assert(sizeof(struct dc_settings_sit) <= sizeof(union stg_value), "sit");
_Static_assert(sizeof(struct dc_settings_heart) <= sizeof(union stg_value), "heart");
_Static_assert(CONFIG_JANUS_HEALTH_STEP_GOAL >= DC_STEP_GOAL_MIN &&
		       CONFIG_JANUS_HEALTH_STEP_GOAL <= DC_STEP_GOAL_MAX,
	       "CONFIG_JANUS_HEALTH_STEP_GOAL out of range");
/* Its NUL included: neither empty nor cut short */
_Static_assert(sizeof(CONFIG_JANUS_DEVICE_NAME) > 1 &&
		       sizeof(CONFIG_JANUS_DEVICE_NAME) <= sizeof(device_defaults.name),
	       "CONFIG_JANUS_DEVICE_NAME is 1 to 31 bytes");
