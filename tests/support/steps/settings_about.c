// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Settings' About page, docs/architecture/system-surfaces.md, "Watch test", for
 * the development RAM image of the HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=settings_about), as
 * steps of the watch step runner (watch_steps.h): Settings opened from the launcher, General and
 * About by their rows, the crown down its list and past its end, from where it comes back, the
 * chevron to General and to the root, whose list is where it was left, and the crown back to the
 * face, as tests/scripts/settings_about.bridge does on QEMU. About must show what
 * the system's topics hold at that moment, whatever that is on this watch, and at the end of its
 * list the storage's sizes, measured. The list's scroll indicator (gui/loader/indicator.h) is there
 * once the first detent has moved the list and gone 1.5 s later. The log never has the whole serial
 * number: its first and last two characters alone.
 */
#include "../watch_steps.h"

/* The gui's own header, as page_close.c has window management's */
#include "../../../gui/loader/indicator.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "gui/text.h"
#include "lvgl.h"
#include "wm/page_manager.h"

#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* The label of About of that name; the runner calls the checks with the page at rest */
static lv_obj_t *part(const char *name)
{
	lv_obj_t *host = pm_settle();

	return host ? lv_obj_find_by_name(host, name) : NULL;
}

/* Whether that label's text is the text given; if not, notes its name, never a text */
static bool shows(const char *name, const char *text, char *note, size_t size)
{
	lv_obj_t *label = part(name);

	if (label && !strcmp(lv_label_get_text(label), text)) {
		return true;
	}
	snprintk(note, size, "%s %s", name, label ? "is not its topic's" : "is not there");
	return false;
}

static bool drawn(const char *name)
{
	lv_obj_t *label = part(name);

	return label && lv_obj_get_style_opa_recursive(label, LV_PART_MAIN) != LV_OPA_TRANSP;
}

/* The storage's line against its topic: the sizes once measured, the dash alone before */
static bool storage(const struct dc_system_storage *s, char *note, size_t size)
{
	bool measured = s->state == DC_STORAGE_MEASURED;
	char used[16], total[16], text[40];

	gui_text_render("{n|bytes}", s->used_kib, used, sizeof(used));
	gui_text_render("{n|bytes}", s->total_kib, total, sizeof(total));
	snprintk(text, sizeof(text), "%s / %s", used, total);
	if (!shows("storage", text, note, size)) {
		return false;
	}
	if (drawn("storage") != measured || drawn("unmeasured") == measured) {
		snprintk(note, size, "storage state %u, drawn otherwise", s->state);
		return false;
	}
	snprintk(note, size, "storage %s", measured ? text : "not measured");
	return true;
}

/* About's five values, each what its topic holds */
static bool values(char *note, size_t size)
{
	struct dc_settings_device named;
	struct dc_system_device device;
	struct dc_system_storage store;
	size_t n;

	if (dc_read(&dc_settings_device, &named, sizeof(named)) != DC_OK ||
	    dc_read(&dc_system_device, &device, sizeof(device)) != DC_OK ||
	    dc_read(&dc_system_storage, &store, sizeof(store)) != DC_OK) {
		snprintk(note, size, "a topic has no value");
		return false;
	}
	if (!shows("name", named.name, note, size) ||
	    !shows("version", device.version, note, size) ||
	    !shows("model", device.model, note, size) ||
	    !shows("serial", device.serial, note, size) || !storage(&store, note, size)) {
		return false;
	}
	n = strlen(device.serial);
	if (!strcmp(device.serial, DC_SYSTEM_UNKNOWN)) {
		snprintk(note, size, "5 values, serial unknown");
	} else if (n <= 4) {
		snprintk(note, size, "5 values, serial of %u", (unsigned int)n);
	} else {
		snprintk(note, size, "5 values, serial %.2s..%s", device.serial,
			 device.serial + n - 2);
	}
	return true;
}

/* The end of the list: the storage, measured, its sizes on the screen */
static bool storage_shown(char *note, size_t size)
{
	struct dc_system_storage store;
	lv_obj_t *label = part("storage");

	if (dc_read(&dc_system_storage, &store, sizeof(store)) != DC_OK) {
		snprintk(note, size, "storage has no value");
		return false;
	}
	return storage(&store, note, size) && store.state == DC_STORAGE_MEASURED && label &&
	       lv_obj_is_visible(label);
}

/* The longest the indicator may show after the detent's window: 0.9 s after the list last
 * moved, the fade's 0.25 s, and the GUI's timers */
#define INDICATOR_MS 1500

/* When the steps saw About's scroll indicator whole, and when they first saw it gone */
static struct {
	uint32_t shown;
	uint32_t gone;
	bool went;
} s_indicator;

/* How much of the list's indicator shows now, of LV_OPA_COVER for all of it */
static lv_opa_t indicator_level(void)
{
	lv_obj_t *list = part("list");
	struct indicator_view view;

	return list && indicator_look(list, &view) ? view.level : LV_OPA_TRANSP;
}

/* The detent has moved the list: the indicator whole */
static bool indicator_shown(char *note, size_t size)
{
	lv_opa_t level = indicator_level();

	s_indicator.shown = lv_tick_get();
	snprintk(note, size, "indicator at %u of 255", level);
	return level == LV_OPA_COVER;
}

/* The indicator gone: the first turn that sees it so is when it went */
static bool indicator_gone(void)
{
	if (indicator_level() != LV_OPA_TRANSP) {
		return false;
	}
	if (!s_indicator.went) {
		s_indicator.gone = lv_tick_get();
		s_indicator.went = true;
	}
	return true;
}

/* It went within INDICATOR_MS of the detent's window */
static bool indicator_went(char *note, size_t size)
{
	uint32_t after = s_indicator.gone - s_indicator.shown;

	snprintk(note, size, "indicator gone %u ms after", after);
	return s_indicator.went && after <= INDICATOR_MS;
}

/* About in front, its title on the screen wherever its list is, the crown's target */
#define ABOUT                                                                                   \
	.layer = "app", .front = "preferences", .depth = 2, .target = "list", .label = "title", \
	.text = "About"
#define ABOUT_TURN(what_, detents_, value_, end_, pulse_, check_) \
	{ .what = (what_),                                        \
	  .event = WS_TURN,                                       \
	  .contacts = WS_DETENTS(detents_),                       \
	  .taker = "app",                                         \
	  ABOUT,                                                  \
	  .value = (value_),                                      \
	  .from_end = (end_),                                     \
	  .pulse = (pulse_),                                      \
	  .several = (detents_) > 1,                              \
	  .check = (check_) }

/* A press of the crown that leaves the launcher or the face on top, no destination in front */
#define PRESS(what_, taker_, layer_, view_) \
	{ .what = (what_),                  \
	  .event = WS_PRESS,                \
	  .taker = (taker_),                \
	  .layer = (layer_),                \
	  .front = ws_none,                 \
	  .view = (view_) }

static const struct ws_step s_steps[] = {
	/* 1: the press on the face opens the launcher */
	PRESS("1 face crown press", "root", "launcher", 0),
	/* 2: a tap on Settings' icon slides it to the middle and opens Settings' root, whose
	 * list is the crown's */
	{ .what = "2 tap settings",
	  .event = WS_TAP,
	  .at = settings_cell,
	  .layer = "launched",
	  .front = "preferences",
	  .target = "list",
	  .label = "title",
	  .text = "Settings" },
	/* 3, 4: General, the last of its rows */
	WS_TO_GENERAL("Settings", "General"),
	/* 5: whose About row opens About over it, at the start of its list */
	{ .what = "5 tap about", .event = WS_TAP, .id = "about", ABOUT, .check = values },
	/* 6: a detent's step down the list, which shows the indicator */
	ABOUT_TURN("6 about turn +1", 1, 56, false, "detent", indicator_shown),
	/* 7: nothing more, the list where it is: the indicator gone 1.5 s later at most */
	{ .what = "7 indicator goes",
	  .event = WS_NOTHING,
	  ABOUT,
	  .value = 56,
	  .until = indicator_gone,
	  .check = indicator_went },
	/* 8, 9: a turn past the list's end, felt last, from where it comes back; and another one
	 * there, which is not felt again */
	ABOUT_TURN("8 about turn +40", 40, 0, true, "edge", storage_shown),
	ABOUT_TURN("9 about turn +1", 1, 0, true, NULL, storage_shown),
	/* 10: the chevron closes About, whose title bar has stayed where it was: General */
	{ .what = "10 tap back",
	  .event = WS_TAP,
	  .id = "back",
	  .layer = "app",
	  .front = "preferences",
	  .depth = 1,
	  .target = "list",
	  .label = "title",
	  .text = "General" },
	/* 11: and General's closes that: Settings' root, its list at the end as before */
	{ .what = "11 tap back again",
	  .event = WS_TAP,
	  .id = "back",
	  .layer = "launched",
	  .front = "preferences",
	  .target = "list",
	  .from_end = true,
	  .label = "title",
	  .text = "Settings" },
	/* 12: the press is a launched destination's back: the launcher as it was under Settings,
	 * whose icon is in the middle */
	PRESS("12 settings crown press", "launched", "launcher", 2),
	/* 13: and the next one opens the face */
	PRESS("13 launcher crown press", "launcher", "root", 0),
};

const struct ws_test ws_table = {
	.name = "settings about test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
