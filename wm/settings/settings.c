// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Settings, a system surface: no application code, its controller called by the app manager on
 * the GUI thread as it enters and leaves the foreground, its pages the system's, under
 * S:system/preferences/, the directory named after the destination. Values are the pages' to
 * bind to their topics; what a page changes comes here as an event on preferences/ui, and goes to
 * its service as a command, which nobody waits for any more once Settings has left, or into the
 * edit of a new date or time (datetime.c), or to who sets the clock (automatic.c), or to whose the
 * language is (language.c), or to the phone (phone.c).
 */

#include "settings.h"

#include "automatic.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "datetime.h"
#include "gui/gui.h"
#include "language.h"
#include "osal/log.h"
#include "phone.h"
#include "runtime/app.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

RTM_APP_EVENTS_DEFINE(preferences_ui, "preferences");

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
	else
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

static int enter(void)
{
	events = dc_subscribe(&preferences_ui, gui_dc_exec(), on_event, NULL);
	if (!events) {
		LOG_ERR("settings: no memory for %s", preferences_ui.name);
		return -1;
	}
	if (datetime_enter() == 0) {
		if (automatic_enter() == 0) {
			if (language_enter() == 0) {
				refresh_storage();
				return 0;
			}
			automatic_leave();
		}
		datetime_leave();
	}
	dc_unsubscribe(events);
	events = NULL;
	return -1;
}

static void leave(void)
{
	dc_unsubscribe(events);
	events = NULL;
	phone_leave();
	language_leave();
	automatic_leave();
	datetime_leave();
}

static void page_closed(const char *page)
{
	if (!strcmp(page, "date") || !strcmp(page, "time"))
		datetime_closed();
	else
		phone_closed(page);
}

static const struct apps_system controller = {
	.enter = enter,
	.leave = leave,
	.page_closed = page_closed,
};

static const struct dc_topic *const topics[] = { &preferences_edit, &preferences_clock,
						 &preferences_language };

static const struct apps_page pages[] = {
	{ "root", "S:system/preferences/root.xml" },
	{ "about", "S:system/preferences/about.xml" },
	{ "datetime", "S:system/preferences/datetime.xml" },
	{ "date", "S:system/preferences/date.xml" },
	{ "time", "S:system/preferences/time.xml" },
	{ "language", "S:system/preferences/language.xml" },
	{ "phone", "S:system/preferences/phone.xml" },
	{ "forget", "S:system/preferences/forget.xml" },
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
