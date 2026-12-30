// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The edit of the pages for the date and for the time (docs/architecture/system-surfaces.md), one
 * for both, of which only one is open at a time. Clean, it is the clock's time and follows it, with
 * a page open or not, so that the page opens on the time it is. The first Picker that changes a
 * value makes it dirty: it then stays as it is until it is dropped, which makes it clean again.
 * Set asks the time service to set the clock to a dirty one, and the page closes once it has.
 *
 * A page sets what it shows. The rest is the clock's at that moment, not at the page's opening:
 * a new date leaves the time of day going, and a new time is one of today. While a phone sets the
 * clock (automatic.h) there is neither page.
 */

#include "datetime.h"

#include "automatic.h"
#include "../overlay/notice.h"
#include "datacenter/fields.h"
#include "datacenter/topics/time.h"
#include "datemath.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "osal/osal.h"
#include "wm/page_manager.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long the time service may take to reply */
#define REPLY_MS 2000

struct edit {
	int32_t year;
	int32_t month;
	/* The days of the month, which the day's Picker goes up to */
	int32_t max_day;
	int32_t day;
	int32_t hour;
	int32_t minute;
};

/* A page's subjects change in this order. max_day is ahead of day: a Picker whose limit goes up
 * keeps what it shows, so the day has to come after the limit that allows it */
static const struct dc_field edit_fields[] = {
	DC_FIELD(struct edit, year, DC_S32),	DC_FIELD(struct edit, month, DC_S32),
	DC_FIELD(struct edit, max_day, DC_S32), DC_FIELD(struct edit, day, DC_S32),
	DC_FIELD(struct edit, hour, DC_S32),	DC_FIELD(struct edit, minute, DC_S32),
};

DC_STATE_DEFINE(preferences_edit, "preferences/edit", struct edit, edit_fields);

/* What each Picker's onChange sets, and the values it can have */
static const struct {
	const char *event;
	size_t offset;
	int32_t first, last;
} pickers[] = {
	{ "setYear", offsetof(struct edit, year), DATE_YEAR_FIRST, DATE_YEAR_LAST },
	{ "setMonth", offsetof(struct edit, month), 1, 12 },
	{ "setDay", offsetof(struct edit, day), 1, 31 },
	{ "setHour", offsetof(struct edit, hour), 0, 23 },
	{ "setMinute", offsetof(struct edit, minute), 0, 59 },
};

static struct edit edit;
/* A Picker has changed the edit, which no longer follows the clock */
static bool dirty;
static dc_sub_t clock_sub;
/* The clock being set, without a reply yet */
static dc_call_t writing;

/* The edit with a day its month has, told once whatever changed */
static void publish(void)
{
	edit.max_day = date_month_days(edit.year, edit.month);
	edit.day = date_clamp_day(edit.year, edit.month, edit.day);
	dc_publish(&preferences_edit, &edit, sizeof(edit));
}

static int32_t year_within(int32_t year)
{
	return year < DATE_YEAR_FIRST ? DATE_YEAR_FIRST :
	       year > DATE_YEAR_LAST  ? DATE_YEAR_LAST :
					year;
}

static void follow(const struct dc_time_clock *now)
{
	/* A clock that was never set can be before the first year there is */
	edit = (struct edit){ .year = year_within(now->year),
			      .month = now->month,
			      .day = now->day,
			      .hour = now->hour,
			      .minute = now->minute };
	publish();
}

static void on_clock(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)user;
	if (!dirty)
		follow(data);
}

/* A clean edit, on the time it is */
static void discard(void)
{
	/* Before the time service has published any */
	struct dc_time_clock now = { .year = DATE_YEAR_FIRST, .month = 1, .day = 1 };

	dirty = false;
	dc_read(&dc_time_clock, &now, sizeof(now));
	follow(&now);
}

/* Nobody waits for the reply any more, which could close another page */
static void stop_waiting(void)
{
	if (writing)
		dc_call_cancel(writing);
	writing = NULL;
}

static void on_set(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	writing = NULL;
	/* The page stays with its edit, to be set again */
	if (status != DC_OK) {
		LOG_WRN("settings: the clock not set: %d", status);
		notice_show("@settings.time_failed");
		return;
	}
	/* On the new time, published before the reply, as the page goes. While a finger drags the
	 * page pm_back() refuses, and the page goes with the finger or stays, clean */
	discard();
	notice_show("@settings.time_set");
	(void)pm_back();
}

/*
 * The local time it is, to the second: time/clock is of the start of its minute, or of the moment
 * it was set, and the minute after it is not published yet if that is a minute ago
 */
static struct dc_time_set_local now_is(void)
{
	struct dc_time_clock c = { .year = DATE_YEAR_FIRST, .month = 1, .day = 1 };
	uint32_t s = 0, minutes;
	int32_t year, day;
	uint8_t month;

	if (dc_read(&dc_time_clock, &c, sizeof(c)) == DC_OK)
		s = (osal_time_ms() - c.minute_uptime_ms) / 1000;
	minutes = c.hour * 60u + c.minute + s / 60;
	year = year_within(c.year);
	month = c.month;
	day = date_clamp_day(year, month, c.day) + (int32_t)(minutes / (24 * 60));
	while (day > date_month_days(year, month)) {
		day -= date_month_days(year, month);
		if (++month > 12) {
			month = 1;
			year = year_within(year + 1);
		}
	}
	return (struct dc_time_set_local){ .year = (uint16_t)year,
					   .month = month,
					   .day = (uint8_t)day,
					   .hour = (uint8_t)(minutes / 60 % 24),
					   .minute = (uint8_t)(minutes % 60),
					   .second = (uint8_t)(s % 60) };
}

/* Set, on the page for the date or the one for the time: one write at a time, and none for a clean
 * edit, as nothing has changed and a write of the time would put the clock back to its minute */
static void set_clock(bool date)
{
	struct dc_time_set_local to = now_is();
	int rc;

	if (writing)
		return;
	/* A phone sets the clock by now, and this page is about to hear of it */
	if (!dirty || automatic_mode() == CLOCK_AUTOMATIC) {
		(void)pm_close(date ? "date" : "time");
		return;
	}
	if (date) {
		to.year = (uint16_t)edit.year;
		to.month = (uint8_t)edit.month;
		to.day = (uint8_t)edit.day;
	} else {
		to.hour = (uint8_t)edit.hour;
		to.minute = (uint8_t)edit.minute;
		to.second = 0;
	}
	rc = dc_call(&dc_time_set_local, &to, sizeof(to), gui_dc_exec(), on_set, NULL, REPLY_MS,
		     &writing);
	if (rc != DC_OK)
		on_set(rc, NULL, NULL);
}

int datetime_enter(void)
{
	clock_sub = dc_subscribe(&dc_time_clock, gui_dc_exec(), on_clock, NULL);
	if (!clock_sub) {
		LOG_ERR("settings: no memory for %s", dc_time_clock.name);
		return -1;
	}
	discard();
	return 0;
}

/* An edit the page still shows stays on it until it is gone, and datetime_closed() drops it */
void datetime_leave(void)
{
	stop_waiting();
	dc_unsubscribe(clock_sub);
	clock_sub = NULL;
}

void datetime_closed(void)
{
	stop_waiting();
	discard();
}

void datetime_taken(void)
{
	stop_waiting();
	(void)pm_close("date");
	(void)pm_close("time");
}

/* A Picker's new value. The one the edit has already, as a finger that rests on a Picker can
 * send, changes nothing, and a clean edit goes on following the clock */
static void change(int32_t *field, int32_t value)
{
	if (*field == value)
		return;
	*field = value;
	dirty = true;
	publish();
}

void datetime_event(const struct rtm_event *event)
{
	char *end;
	long value;

	/* A Picker's last turn can come here after its page has gone, and its edit with it */
	if (pm_depth() == 0)
		return;
	if (!strcmp(event->callback, "setDate") || !strcmp(event->callback, "setTime")) {
		set_clock(!strcmp(event->callback, "setDate"));
		return;
	}
	for (size_t i = 0; i < DC_ARRAY_SIZE(pickers); i++) {
		if (strcmp(event->callback, pickers[i].event) != 0)
			continue;
		value = strtol(event->user_data, &end, 10);
		if (end != event->user_data && !*end && value >= pickers[i].first &&
		    value <= pickers[i].last)
			change((int32_t *)((char *)&edit + pickers[i].offset), value);
		return;
	}
}
