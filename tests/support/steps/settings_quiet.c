// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Settings' Do Not Disturb page, docs/architecture/system-surfaces.md, "Watch
 * test", for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=settings_quiet), as steps of the watch step runner (watch_steps.h): the
 * root's list to its end by the crown, the page, an hour chosen from the ways to turn it on and
 * turned off again, the period on and off, and an end of it turned and dropped. What the page
 * says is compared with what the quiet service and the settings have at that moment. The volatile
 * volume begins without a period, so Do Not Disturb is off, and nothing is left on.
 */
#include "../watch_steps.h"

/* Window management's own, as page_close.c has it */
#include "../../../wm/text/moment.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "lvgl.h"
#include "wm/page_manager.h"

#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_cell(WS_SETTINGS_CELL, x, y);
}

/* The part of the page on top of that name; the runner calls the checks with the page at rest */
static lv_obj_t *part(const char *name)
{
	lv_obj_t *host = pm_settle();

	return host ? lv_obj_find_by_name(host, name) : NULL;
}

/* Whether that label is on the screen with a sentence of the family about the moment; the note has
 * the sentence */
static bool says(const char *name, const char *family, uint8_t day, uint16_t minute, char *note,
		 size_t size)
{
	lv_obj_t *label = part(name);
	char text[MOMENT_TEXT_MAX];

	(void)moment_text(family, day, minute, text, sizeof(text));
	snprintk(note, size, "%s: %s", name, text);
	return label && lv_obj_is_visible(label) && !strcmp(lv_label_get_text(label), text) &&
	       !ws_missing();
}

static bool quiet_is(uint8_t on, struct dc_quiet_now *now)
{
	return dc_read(&dc_quiet_now, now, sizeof(*now)) == DC_OK && now->on == on;
}

/* Off: the row that opens the choices, and nothing to come without a period */
static bool off(char *note, size_t size)
{
	struct dc_quiet_now now;

	return quiet_is(0, &now) &&
	       says("now_off_state", "quiet.from", now.day, now.minute, note, size);
}

static bool on(char *note, size_t size)
{
	struct dc_quiet_now now;

	return quiet_is(1, &now) &&
	       says("now_on_state", "quiet.until", now.day, now.minute, note, size);
}

/* The page with the choices: the end of the hour, as the service has it now */
static bool hour_offered(char *note, size_t size)
{
	struct dc_quiet_choices choices;

	if (dc_query(&dc_quiet_choices, NULL, 0, &choices, sizeof(choices), NULL) != DC_OK ||
	    !choices.count || choices.list[0].choice != DC_QUIET_SET_HOUR) {
		snprintk(note, size, "no hour to choose");
		return false;
	}
	return says("hour_end", "quiet.until", choices.list[0].end.day, choices.list[0].end.minute,
		    note, size);
}

/* The switch of the period, and the setting */
static bool period_is(bool wanted, char *note, size_t size)
{
	struct dc_settings_quiet quiet = { 0 };
	lv_obj_t *sw = part("daily_switch");

	(void)dc_read(&dc_settings_quiet, &quiet, sizeof(quiet));
	snprintk(note, size, "every day %u", quiet.automatic);
	return quiet.automatic == wanted && sw && lv_obj_has_state(sw, LV_STATE_CHECKED) == wanted;
}

static bool period_on(char *note, size_t size)
{
	return period_is(true, note, size);
}

static bool period_off(char *note, size_t size)
{
	return period_is(false, note, size);
}

/* The beginning is 22:00 as before, whatever the page has shown */
static bool still_ten(char *note, size_t size)
{
	struct dc_settings_quiet quiet = { 0 };

	(void)dc_read(&dc_settings_quiet, &quiet, sizeof(quiet));
	snprintk(note, size, "from %u:%02u", quiet.from_min / 60, quiet.from_min % 60);
	return quiet.from_min == 22 * 60;
}

/* Settings' root, its list the crown's */
#define ROOT(what_, event_)                                                              \
	.what = (what_), .event = (event_), .layer = "launched", .front = "preferences", \
	.target = "list", .label = "title", .text = "Settings"

/* A page of Settings, so many deep */
#define PAGE(what_, event_, depth_, target_, title_, check_)                        \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences", \
	.depth = (depth_), .target = (target_), .label = "title", .text = (title_), \
	.check = (check_)

/* The Do Not Disturb page, after a tap on that row of it */
#define QUIET(what_, id_, check_) \
	{ PAGE(what_, WS_TAP, 1, "list", "Do Not Disturb", check_), .id = (id_), .any_value = true }

/* A press of the crown that leaves the launcher or the face on top, no destination in front */
#define PRESS(what_, taker_, layer_) \
	{ .what = (what_),           \
	  .event = WS_PRESS,         \
	  .taker = (taker_),         \
	  .layer = (layer_),         \
	  .front = ws_none }

static const struct ws_step s_steps[] = {
	PRESS("1 face crown press", "root", "launcher"),
	{ ROOT("2 tap settings", WS_TAP), .at = settings_cell },
	/* 3: past the end of the list, felt last, from where it comes back */
	{ ROOT("3 settings turn +40", WS_TURN), .contacts = WS_DETENTS(40), .taker = "launched",
	  .from_end = true, .pulse = "edge", .several = true },
	/* 4 to 7: the page, the ways to turn it on, an hour, which closes them, and off */
	QUIET("4 tap do not disturb", "quiet", off),
	{ PAGE("5 tap off", WS_TAP, 2, "list", "Do Not Disturb", hour_offered), .id = "now_off" },
	QUIET("6 tap for an hour", "hour", on),
	QUIET("7 tap on", "now_on", off),
	/* 8 to 10: the period on and off, on the list's end */
	{ PAGE("8 page turn +40", WS_TURN, 1, "list", "Do Not Disturb", NULL),
	  .contacts = WS_DETENTS(40), .taker = "app", .from_end = true, .pulse = "edge",
	  .several = true },
	QUIET("9 tap every day", "daily", period_on),
	QUIET("10 tap every day", "daily", period_off),
	/* 11 to 13: its beginning an hour on, and dropped */
	{ PAGE("11 tap from", WS_TAP, 2, "hour", "From", still_ten), .id = "from", .value = 22 },
	{ PAGE("12 hour +1", WS_TURN, 2, "hour", "From", still_ten), .contacts = WS_DETENTS(1),
	  .taker = "app", .value = 23, .pulse = "detent" },
	QUIET("13 tap cancel", "cancel", still_ten),
	/* 14 to 17: the chevron, the root where it was left, and the crown back to the face */
	{ ROOT("14 tap back", WS_TAP), .id = "back", .from_end = true },
	PRESS("15 settings crown press", "launched", "launcher"),
	PRESS("16 launcher crown press", "launcher", "launcher"),
	PRESS("17 launcher crown press", "launcher", "root"),
};

const struct ws_test ws_table = {
	.name = "settings quiet test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
