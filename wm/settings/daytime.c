// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The edit of a time of day (docs/architecture/system-surfaces.md): one page for every beginning
 * and end of a period that there is, of which it has one at a time. The row that opens the page
 * says which with the press, ahead of the tap that opens it. Until a Picker changes it the edit is
 * the setting's and follows it.
 *
 * A period cannot begin when it ends: its settings refuse that, and a night of no length is
 * not what anybody means by it. Set says so on the page then, before anything is sent, until
 * a Picker is turned again.
 */

#include "daytime.h"

#include "../overlay/notice.h"
#include "change.h"
#include "datacenter/fields.h"
#include "datacenter/topics/settings.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "wm/page_manager.h"

#include <stdlib.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* The page, among Settings' */
#define PAGE "daytime"

struct daytime {
	int32_t hour;
	int32_t minute;
	/* 1 for the end of a period, 0 for its beginning */
	uint8_t end;
	/* 1 once Set was tapped on the time that the other one has */
	uint8_t same;
};

static const struct dc_field daytime_fields[] = {
	DC_FIELD(struct daytime, hour, DC_S32),
	DC_FIELD(struct daytime, minute, DC_S32),
	DC_FIELD(struct daytime, end, DC_BOOL),
	DC_FIELD(struct daytime, same, DC_BOOL),
};

DC_STATE_DEFINE(preferences_daytime, "preferences/daytime", struct daytime, daytime_fields);

/* What the rows can open the page for, by the data of their press */
static const struct end {
	const char *name;
	const struct dc_topic *state, *set;
	const char *field, *other;
	bool end;
} ends[] = {
	{ "quietFrom", &dc_settings_quiet, &dc_settings_quiet_set, "from_min", "to_min", false },
	{ "quietTo", &dc_settings_quiet, &dc_settings_quiet_set, "to_min", "from_min", true },
	{ "sitFrom", &dc_settings_sit, &dc_settings_sit_set, "from_min", "to_min", false },
	{ "sitTo", &dc_settings_sit, &dc_settings_sit_set, "to_min", "from_min", true },
};

/* The one the page is for, NULL without a page */
static const struct end *open;
static struct daytime edit;
/* A Picker has changed the edit, which no longer follows the setting */
static bool dirty;
static dc_sub_t quiet_sub, sit_sub;
/* The change without a reply yet */
static dc_call_t writing;

static void publish(void)
{
	dc_publish(&preferences_daytime, &edit, sizeof(edit));
}

/* The edit as the setting has it */
static void follow(void)
{
	const int64_t minute = change_read(open->state, open->field);

	edit = (struct daytime){ .hour = (int32_t)(minute / 60),
				 .minute = (int32_t)(minute % 60),
				 .end = open->end };
	publish();
}

static void on_setting(const struct dc_topic *topic, const void *data, void *user)
{
	(void)data;
	(void)user;
	if (open && open->state == topic && !dirty)
		follow();
}

static void stop_waiting(void)
{
	if (writing)
		dc_call_cancel(writing);
	writing = NULL;
}

static void tell_same(void)
{
	edit.same = 1;
	publish();
}

static bool is_same(void)
{
	return change_read(open->state, open->other) == edit.hour * 60 + edit.minute;
}

static void on_set(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	writing = NULL;
	if (status == DC_OK) {
		dirty = false;
		(void)pm_back();
		return;
	}
	/* The page stays with its edit, to be set again */
	LOG_WRN("settings: %s not set: %d", open->name, status);
	/* The phone has moved the other end here meanwhile */
	if (is_same())
		tell_same();
	else
		notice_show("@settings.automatic_failed");
}

/* One write at a time, and none of what is so already */
static void set(void)
{
	const int32_t minute = edit.hour * 60 + edit.minute;
	int rc;

	if (writing)
		return;
	if (minute == change_read(open->state, open->field)) {
		(void)pm_close(PAGE);
		return;
	}
	if (is_same()) {
		tell_same();
		return;
	}
	rc = change_send(open->set, open->field, minute, on_set, NULL, &writing);
	if (rc != DC_OK)
		on_set(rc, NULL, NULL);
}

/* A Picker's new value; the one the edit has already changes nothing */
static void change(int32_t *field, const char *text, int32_t last)
{
	char *end;
	const long value = strtol(text, &end, 10);

	if (end == text || *end || value < 0 || value > last || *field == value)
		return;
	*field = (int32_t)value;
	edit.same = 0;
	dirty = true;
	publish();
}

bool daytime_event(const struct rtm_event *event)
{
	const char *name = event->callback;

	if (!strcmp(name, "daytime")) {
		for (size_t i = 0; i < DC_ARRAY_SIZE(ends); i++) {
			if (strcmp(event->user_data, ends[i].name) != 0)
				continue;
			open = &ends[i];
			dirty = false;
			follow();
		}
		return true;
	}
	if (strcmp(name, "daytimeHour") != 0 && strcmp(name, "daytimeMinute") != 0 &&
	    strcmp(name, "daytimeSet") != 0)
		return false;
	/* A Picker's last turn can come here after its page has gone, and its edit with it */
	if (pm_depth() == 0 || !open)
		return true;
	if (!strcmp(name, "daytimeHour"))
		change(&edit.hour, event->user_data, 23);
	else if (!strcmp(name, "daytimeMinute"))
		change(&edit.minute, event->user_data, 59);
	else
		set();
	return true;
}

int daytime_enter(void)
{
	quiet_sub = dc_subscribe(&dc_settings_quiet, gui_dc_exec(), on_setting, NULL);
	sit_sub = dc_subscribe(&dc_settings_sit, gui_dc_exec(), on_setting, NULL);
	if (!quiet_sub || !sit_sub) {
		LOG_ERR("settings: no memory for %s", preferences_daytime.name);
		daytime_leave();
		return -1;
	}
	return 0;
}

void daytime_leave(void)
{
	stop_waiting();
	if (quiet_sub)
		dc_unsubscribe(quiet_sub);
	if (sit_sub)
		dc_unsubscribe(sit_sub);
	quiet_sub = NULL;
	sit_sub = NULL;
}

void daytime_closed(void)
{
	stop_waiting();
	open = NULL;
	dirty = false;
}
