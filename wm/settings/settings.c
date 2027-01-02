// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Settings, a system surface: no application code, its controller called by the app manager on
 * the GUI thread as it enters and leaves the foreground, its pages the system's, under
 * S:system/preferences/, the directory named after the destination. Values are the pages' to
 * bind to their topics; what a page changes comes here as an event on preferences/ui, and goes to
 * its service as a command, which nobody waits for any more once Settings has left, or into the
 * edit of a new date or time (datetime.c) or of a time of the day (daytime.c), or to who sets the
 * clock (automatic.c), or to whose the language is (language.c), or to the phone (phone.c), or to
 * Do Not Disturb (quiet.c), or changes one field of a setting (change.c).
 */

#include "settings.h"

#include "automatic.h"
#include "change.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/system.h"
#include "datetime.h"
#include "daytime.h"
#include "gui/gui.h"
#include "language.h"
#include "osal/log.h"
#include "phone.h"
#include "quiet.h"
#include "runtime/app.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

RTM_APP_EVENTS_DEFINE(preferences_ui, "preferences");

/* What this watch has that not every one does: a row about anything else is not there */
struct watch {
	/* A sensor for the heart rate */
	uint8_t heart;
};

static const struct dc_field watch_fields[] = {
	DC_FIELD(struct watch, heart, DC_BOOL),
};

DC_STATE_DEFINE(preferences_watch, "preferences/watch", struct watch, watch_fields);

static dc_sub_t events;

static void on_event(const struct dc_topic *topic, const void *data, void *user)
{
	const struct rtm_event *event = data;

	(void)topic;
	(void)user;
	if (!strcmp(event->callback, "language"))
		language_choose(event->user_data);
	else if (!strcmp(event->callback, "phoneLanguage"))
		language_follow_phone();
	else if (!strcmp(event->callback, "ringPhone") || !strcmp(event->callback, "forgetPhone"))
		phone_event(event->callback);
	else if (!strcmp(event->callback, "automatic"))
		automatic_toggle();
	else if (!change_event(event) && !daytime_event(event) && !quiet_page_event(event))
		datetime_event(event);
}

/*
 * About shows how much of the storage is in use: it is measured again now, ahead of the page.
 * Nobody waits for the reply, as the page follows system/storage, which the storage service
 * publishes; without one, the page shows what there is.
 */
static void refresh_storage(void)
{
	int rc =
		dc_call(&dc_system_storage_refresh, NULL, 0, NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);

	if (rc != DC_OK)
		LOG_WRN("settings: %s not sent: %d", dc_system_storage_refresh.name, rc);
}

/* The parts that hear of something while Settings is in front, in the order they begin in */
static const struct {
	int (*enter)(void);
	void (*leave)(void);
} parts[] = {
	{ datetime_enter, datetime_leave }, { automatic_enter, automatic_leave },
	{ language_enter, language_leave }, { change_enter, change_leave },
	{ daytime_enter, daytime_leave },   { quiet_page_enter, quiet_page_leave },
};

/* The first n of them, the last one first */
static void parts_leave(size_t n)
{
	while (n > 0)
		parts[--n].leave();
}

static int enter(void)
{
	const struct watch watch = { .heart = dc_has_value(&dc_health_hr_measure) };

	events = dc_subscribe(&preferences_ui, gui_dc_exec(), on_event, NULL);
	if (!events) {
		LOG_ERR("settings: no memory for %s", preferences_ui.name);
		return -1;
	}
	for (size_t i = 0; i < DC_ARRAY_SIZE(parts); i++) {
		if (parts[i].enter() == 0)
			continue;
		parts_leave(i);
		dc_unsubscribe(events);
		events = NULL;
		return -1;
	}
	dc_publish(&preferences_watch, &watch, sizeof(watch));
	refresh_storage();
	return 0;
}

static void leave(void)
{
	dc_unsubscribe(events);
	events = NULL;
	phone_leave();
	parts_leave(DC_ARRAY_SIZE(parts));
}

static void page_closed(const char *page)
{
	if (!strcmp(page, "date") || !strcmp(page, "time"))
		datetime_closed();
	else if (!strcmp(page, "daytime"))
		daytime_closed();
	else
		phone_closed(page);
}

static const struct apps_system controller = {
	.enter = enter,
	.leave = leave,
	.page_closed = page_closed,
};

static const struct dc_topic *const topics[] = { &preferences_edit,	&preferences_clock,
						 &preferences_language, &preferences_switches,
						 &preferences_daytime,	&preferences_quiet,
						 &preferences_watch };

static const struct apps_page pages[] = {
	{ "root", "S:system/preferences/root.xml" },
	{ "health", "S:system/preferences/health.xml" },
	{ "general", "S:system/preferences/general.xml" },
	{ "about", "S:system/preferences/about.xml" },
	{ "datetime", "S:system/preferences/datetime.xml" },
	{ "date", "S:system/preferences/date.xml" },
	{ "time", "S:system/preferences/time.xml" },
	{ "language", "S:system/preferences/language.xml" },
	{ "phone", "S:system/preferences/phone.xml" },
	{ "forget", "S:system/preferences/forget.xml" },
	{ "display", "S:system/preferences/display.xml" },
	{ "timeout", "S:system/preferences/timeout.xml" },
	{ "vibration", "S:system/preferences/vibration.xml" },
	{ "quiet", "S:system/preferences/quiet.xml" },
	{ "quiet_for", "S:system/preferences/quiet_for.xml" },
	{ "sit", "S:system/preferences/sit.xml" },
	{ "interval", "S:system/preferences/interval.xml" },
	{ "daytime", "S:system/preferences/daytime.xml" },
	{ "heart", "S:system/preferences/heart.xml" },
};

/* A launcher destination only, never a place of the root's strip */
const struct apps_desc settings_desc = {
	.name = "preferences",
	.pages = pages,
	.npages = DC_ARRAY_SIZE(pages),
	.topics = topics,
	.ntopics = DC_ARRAY_SIZE(topics),
	.events = &preferences_ui,
	.home = "root",
	.icon = "gear",
	.title = "@settings.title",
	.flags = APP_NO_ROOT,
	.system = &controller,
};
