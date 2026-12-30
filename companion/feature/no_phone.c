// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A watch that knows no phone. Nobody but its user sets its clock and chooses its language then,
 * whatever settings/time.automatic and settings/locale.automatic say, and the next phone is to
 * begin with both on. So they go back on here and nowhere else: when the last phone is forgotten,
 * when the watch starts without one, and when one was turned off just as the phone went. Whichever
 * of the topics comes last finds the others.
 *
 * What the phone has set goes on, the clock and its zone, but for the language: the phone's goes
 * with the phone, and the watch speaks its own default again. One that the user has chosen stays,
 * with a phone or without. A watch that starts without a phone has none to forget, so it keeps the
 * language it finds. Until the link has read its bonds there is no telling whether there is a phone
 * (feature/phone.c), and nothing happens.
 */
#include "host/host.h"

#include "datacenter/topics/phone.h"
#include "datacenter/topics/settings.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

/* How long the settings service may take */
#define CALL_MS 2000

_Static_assert(sizeof(CONFIG_JANUS_SETTINGS_DEFAULT_LANG) <=
		       sizeof(((struct dc_settings_locale *)0)->language),
	       "CONFIG_JANUS_SETTINGS_DEFAULT_LANG is at most 7 bytes");

/* A phone has been known, and the language has not been looked at since it went */
static bool s_had_phone;

/* Nobody waits for the reply: what the command changes comes back here with its topic */
static void change(const struct dc_topic *set, const void *args, size_t size)
{
	if (dc_call(set, args, size, NULL, NULL, NULL, CALL_MS, NULL) != DC_OK)
		LOG_ERR("no phone: %s not sent", set->name);
}

static void leave_clock(void)
{
	const struct dc_settings_time_set on = {
		.mask = 1u << DC_TIME_AUTOMATIC,
		.v.automatic = 1,
	};
	struct dc_settings_time now;

	if (dc_read(&dc_settings_time, &now, sizeof(now)) == DC_OK && !now.automatic)
		change(&dc_settings_time_set, &on, sizeof(on));
}

static void leave_language(void)
{
	struct dc_settings_locale_set to = { .v.automatic = 1 };
	struct dc_settings_locale now;
	bool gone = s_had_phone;

	/* The settings are still being read: they come here once they are */
	if (dc_read(&dc_settings_locale, &now, sizeof(now)) != DC_OK)
		return;
	/* Once for each phone: from now on a language is one that was chosen without it */
	s_had_phone = false;
	snprintf(to.v.language, sizeof(to.v.language), "%s", CONFIG_JANUS_SETTINGS_DEFAULT_LANG);
	if (!now.automatic)
		to.mask = 1u << DC_LOCALE_AUTOMATIC;
	else if (gone && strcmp(now.language, to.v.language) != 0)
		to.mask = 1u << DC_LOCALE_LANGUAGE;
	else
		return;
	change(&dc_settings_locale_set, &to, sizeof(to));
}

static void on_change(const struct dc_topic *t, const void *data, void *user)
{
	struct dc_phone_link link;

	(void)t;
	(void)data;
	(void)user;
	if (dc_read(&dc_phone_link, &link, sizeof(link)) != DC_OK)
		return;
	if (link.state == DC_PHONE_AWAY || link.state == DC_PHONE_CONNECTED)
		s_had_phone = true;
	if (link.state != DC_PHONE_NONE)
		return;
	leave_clock();
	leave_language();
}

int feature_no_phone_start(void)
{
	static const struct dc_topic *const topics[] = { &dc_phone_link, &dc_settings_time,
							 &dc_settings_locale };

	for (size_t i = 0; i < DC_ARRAY_SIZE(topics); i++) {
		if (dc_subscribe(topics[i], host_exec(), on_change, NULL) == NULL)
			return -ENOMEM;
	}
	return 0;
}
