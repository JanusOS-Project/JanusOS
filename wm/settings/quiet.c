// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Do Not Disturb as Settings shows it (docs/architecture/quiet.md): what the quiet service says, in
 * words. Whether it is on, until when, which ways there are to turn it on and what each comes to
 * is the service's to say. This makes the texts, and makes them again whenever one can be another:
 * at each minute, in another language and with another clock.
 *
 * The switch goes off at once with a tap, as the others do (change.c), and back if the service
 * refuses. Turning it on needs a choice, which has a page of its own: that closes as soon as it is
 * on, whoever did it.
 */

#include "quiet.h"

#include "../overlay/notice.h"
#include "../text/moment.h"
#include "datacenter/fields.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "wm/page_manager.h"

#include <stdint.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long the quiet service may take to reply */
#define REPLY_MS 2000
/*
 * Room for a sentence of the two families shown here, whose longest has 34 bytes. A topic of a
 * destination has at most 256 bytes (CONFIG_JANUS_APP_PUBLISH_MAX)
 */
#define TEXT_MAX 60
/* The page with the choices, among Settings' */
#define CHOICES "quiet_for"

struct quiet {
	/* Whether it is on, as a Switch has it */
	uint8_t on;
	/* Whether there is a way until the period ends, in the place of the two others */
	uint8_t period;
	/* Whether anybody has set the clock */
	uint8_t clock;
	/* Until when it is on, or when it will be */
	char state[TEXT_MAX];
	/* Until when each choice comes to */
	char hour[TEXT_MAX];
	char morning[TEXT_MAX];
	char ends[TEXT_MAX];
};

static const struct dc_field quiet_fields[] = {
	DC_FIELD(struct quiet, on, DC_BOOL),	DC_FIELD(struct quiet, period, DC_BOOL),
	DC_FIELD(struct quiet, clock, DC_BOOL), DC_FIELD(struct quiet, state, DC_STR),
	DC_FIELD(struct quiet, hour, DC_STR),	DC_FIELD(struct quiet, morning, DC_STR),
	DC_FIELD(struct quiet, ends, DC_STR),
};

_Static_assert(sizeof(struct quiet) <= CONFIG_JANUS_APP_PUBLISH_MAX, "a destination's topic");

DC_STATE_DEFINE(preferences_quiet, "preferences/quiet", struct quiet, quiet_fields);

/* The choices by the data of their row's tap, "off" among them */
static const struct {
	const char *name;
	uint8_t choice;
} ways[] = {
	{ "off", DC_QUIET_SET_OFF },	     { "hour", DC_QUIET_SET_HOUR },
	{ "morning", DC_QUIET_SET_MORNING }, { "good", DC_QUIET_SET_ON },
	{ "period", DC_QUIET_SET_PERIOD },
};

static const struct dc_topic *const heard[] = { &dc_quiet_now, &dc_settings_quiet,
						&dc_settings_locale, &dc_time_clock };
static dc_sub_t subs[DC_ARRAY_SIZE(heard)];
/* The choice without a reply yet */
static dc_call_t choosing;
static uint8_t chosen;

static void until(char *text, uint8_t day, uint16_t minute)
{
	(void)moment_text("quiet.until", day, minute, text, TEXT_MAX);
}

static void show(void)
{
	struct dc_quiet_choices choices = { 0 };
	struct dc_quiet_now is = { 0 };
	struct quiet now, was;

	/* The padding too: the whole is compared */
	memset(&now, 0, sizeof(now));
	now.clock = 1;
	(void)dc_read(&dc_quiet_now, &is, sizeof(is));
	/* Off as soon as that was tapped */
	now.on = is.on && !(choosing && chosen == DC_QUIET_SET_OFF);
	if (is.on)
		until(now.state, is.day, is.minute);
	else
		(void)moment_text("quiet.from", is.day, is.minute, now.state, sizeof(now.state));
	(void)dc_query(&dc_quiet_choices, NULL, 0, &choices, sizeof(choices), NULL);
	for (uint8_t i = 0; i < choices.count; i++) {
		const uint8_t day = choices.list[i].end.day;
		const uint16_t minute = choices.list[i].end.minute;

		if (choices.list[i].choice == DC_QUIET_SET_HOUR) {
			until(now.hour, day, minute);
		} else if (choices.list[i].choice == DC_QUIET_SET_MORNING) {
			now.clock = choices.list[i].can;
			until(now.morning, day, minute);
		} else if (choices.list[i].choice == DC_QUIET_SET_PERIOD) {
			now.period = 1;
			until(now.ends, day, minute);
		}
	}
	if (dc_read(&preferences_quiet, &was, sizeof(was)) != DC_OK ||
	    memcmp(&was, &now, sizeof(now)) != 0)
		dc_publish(&preferences_quiet, &now, sizeof(now));
	if (is.on)
		(void)pm_close(CHOICES);
}

static void on_topic(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	show();
}

static void on_chosen(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	choosing = NULL;
	if (status != DC_OK) {
		LOG_WRN("settings: do not disturb not changed: %d", status);
		notice_show("@settings.automatic_failed");
	}
	show();
}

static void drop(void)
{
	if (choosing)
		dc_call_cancel(choosing);
	choosing = NULL;
}

/* One choice at a time, the newest */
static void choose(uint8_t choice)
{
	const struct dc_quiet_set args = { .choice = choice };
	int rc;

	drop();
	chosen = choice;
	rc = dc_call(&dc_quiet_set, &args, sizeof(args), gui_dc_exec(), on_chosen, NULL, REPLY_MS,
		     &choosing);
	if (rc != DC_OK)
		on_chosen(rc, NULL, NULL);
	else
		show();
}

bool quiet_page_event(const struct rtm_event *event)
{
	/* The choices open: what the service says of them by now */
	if (!strcmp(event->callback, "quietChoices")) {
		show();
		return true;
	}
	if (strcmp(event->callback, "quietSet") != 0)
		return false;
	/* A tap can come here after its page has gone */
	for (size_t i = 0; pm_depth() != 0 && i < DC_ARRAY_SIZE(ways); i++)
		if (!strcmp(event->user_data, ways[i].name))
			choose(ways[i].choice);
	return true;
}

int quiet_page_enter(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(heard); i++) {
		subs[i] = dc_subscribe(heard[i], gui_dc_exec(), on_topic, NULL);
		if (!subs[i]) {
			LOG_ERR("settings: no memory for %s", preferences_quiet.name);
			quiet_page_leave();
			return -1;
		}
	}
	show();
	return 0;
}

/* A choice on its way goes on without anybody here who waits for it */
void quiet_page_leave(void)
{
	drop();
	for (size_t i = 0; i < DC_ARRAY_SIZE(heard); i++) {
		if (subs[i])
			dc_unsubscribe(subs[i]);
		subs[i] = NULL;
	}
}
