// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The ways to turn Do Not Disturb on, as "quiet/choices" has them. The ends of them are those of
 * the minute, so they are asked for anew as that changes. A tap turns it on and goes back.
 */
#include "control.h"
#include "../text/moment.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "gui/text.h"
#include "osal/log.h"

#include <stdio.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

static struct way {
	lv_obj_t *box, *name, *until;
	uint8_t choice;
	bool can;
} ways[DC_QUIET_CHOICES];
/* While the page is there: the minute, and the language with its clock */
static dc_sub_t clock_sub, locale_sub;

static const char *name_of(uint8_t choice)
{
	switch (choice) {
	case DC_QUIET_SET_HOUR:
		return "@quiet.for.hour";
	case DC_QUIET_SET_MORNING:
		return "@quiet.for.morning";
	case DC_QUIET_SET_ON:
		return "@quiet.for.good";
	case DC_QUIET_SET_PERIOD:
		return "@quiet.for.period";
	default:
		return NULL;
	}
}

static void tell(struct way *way, const struct dc_quiet_moment *end)
{
	char text[MOMENT_TEXT_MAX];

	if (way->can) {
		moment_text("quiet.until", end->day, end->minute, text, sizeof(text));
		(void)gui_text_set(way->until, text);
	} else {
		(void)gui_text_bind(way->until, "@quiet.no_clock");
	}
	(void)gui_text_bind(way->name, name_of(way->choice));
	gui_still_changed(way->box);
	lv_obj_set_style_opa(way->box, way->can ? LV_OPA_COVER : LV_OPA_50, 0);
	lv_obj_set_clickable(way->box, way->can);
}

/* Returns 0, or -1 without an answer: what is shown stays */
static int fill(void)
{
	struct dc_quiet_choices all;
	int rc = dc_query(&dc_quiet_choices, NULL, 0, &all, sizeof(all), NULL);

	if (rc != DC_OK || !all.count || all.count > DC_QUIET_CHOICES) {
		LOG_WRN("control: no choices of Do Not Disturb: %d", rc);
		return -1;
	}
	for (int i = 0; i < all.count; i++) {
		if (!name_of(all.list[i].choice))
			return -1;
	}
	for (int i = 0; i < DC_QUIET_CHOICES; i++) {
		struct way *way = &ways[i];

		if (lv_obj_is_hidden(way->box) != (i >= all.count)) {
			gui_still_changed(way->box);
			lv_obj_set_hidden(way->box, i >= all.count);
		}
		if (i >= all.count)
			continue;
		way->choice = all.list[i].choice;
		way->can = all.list[i].can;
		tell(way, &all.list[i].end);
	}
	return 0;
}

static void changed(const struct dc_topic *topic, const void *payload, void *user)
{
	(void)topic;
	(void)payload;
	(void)user;
	(void)fill();
}

static void chosen(lv_event_t *e)
{
	const struct way *way = lv_event_get_user_data(e);

	if (!control_takes() || !way->can)
		return;
	control_quiet_set(way->choice);
	control_back();
}

static void back(lv_event_t *e)
{
	(void)e;
	if (control_takes())
		control_back();
}

static int built(lv_obj_t *view)
{
	lv_obj_t *bar = lv_obj_find_by_name(view, "back");

	if (!bar || !lv_obj_add_event_cb(bar, back, LV_EVENT_CLICKED, NULL))
		return -1;
	for (int i = 0; i < DC_QUIET_CHOICES; i++) {
		struct way *way = &ways[i];
		char id[12];

		snprintf(id, sizeof(id), "way%d", i);
		way->box = lv_obj_find_by_name(view, id);
		snprintf(id, sizeof(id), "name%d", i);
		way->name = lv_obj_find_by_name(view, id);
		snprintf(id, sizeof(id), "until%d", i);
		way->until = lv_obj_find_by_name(view, id);
		if (!way->box || !way->name || !way->until ||
		    !lv_obj_add_event_cb(way->box, chosen, LV_EVENT_CLICKED, way))
			return -1;
	}
	return 0;
}

static void hide(void)
{
	dc_unsubscribe(clock_sub);
	dc_unsubscribe(locale_sub);
	clock_sub = locale_sub = NULL;
}

static int show(void)
{
	if (fill())
		return -1;
	/* Without these the page shows what it does now, which is right for the minute at least */
	clock_sub = dc_subscribe(&dc_time_clock, gui_dc_exec(), changed, NULL);
	locale_sub = dc_subscribe(&dc_settings_locale, gui_dc_exec(), changed, NULL);
	return 0;
}

const struct control_page control_quiet = {
	.name = "control_quiet",
	.xml = "S:system/control/quiet.xml",
	.built = built,
	.show = show,
	.hide = hide,
};
