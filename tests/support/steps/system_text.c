// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of the system's text on the RAM image's volume, docs/development/ram-image.md,
 * "The volume", on the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=system_text), as steps of the watch step runner (watch_steps.h): the
 * language set to Chinese, then to English again, and in each the face, the launcher, Settings,
 * General and About, as tests/scripts/ram_image_text.bridge does on QEMU. In Chinese the labels on
 * the screen must have Chinese in them and in English none; no font may lack a code point the text
 * asks for, and a line of body text is as high in both as with the whole Chinese family. The
 * windows of About note what staging held at most. It ends in English, as the volume starts.
 */
#include "../watch_steps.h"

#include "gui/preload.h"
#include "lvgl.h"
#include "wm/page_manager.h"

#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

/* A line of the body style, the envelope of Instrument Sans and Noto Sans SC at 24 px
 * (docs/architecture/text-fonts.md, "Line metrics") */
#define BODY_LINE 34

/* The language last asked for */
static const char *s_language;

static int set_language(const char *language)
{
	s_language = language;
	return ws_set_language(language);
}

static int chinese(void)
{
	return set_language("zh");
}

static int english(void)
{
	return set_language("en");
}

/* The labels on the screen are in the language last asked for */
static bool translated(void)
{
	struct ws_labels labels = ws_labels();

	return !strcmp(s_language, "zh") ? labels.han > 0 : labels.all > 0 && !labels.han;
}

/* The screen is in the language last asked for, and no code point has been missing in the run */
static bool text_drawn(char *note, size_t size)
{
	struct ws_labels labels = ws_labels();

	snprintk(note, size, "%u labels, %u Chinese, %u missing", labels.all, labels.han,
		 ws_missing());
	return translated() && !ws_missing();
}

/* The launcher, whose cells have icons and letters alone: only that nothing is missing */
static bool none_missing(char *note, size_t size)
{
	snprintk(note, size, "%u missing", ws_missing());
	return !ws_missing();
}

/* About, the page that stages the most: a line of body text, the device name's, is as high as
 * with the whole family; notes what staging has held at most */
static bool body_line(char *note, size_t size)
{
	lv_obj_t *host = pm_settle();
	lv_obj_t *label = host ? lv_obj_find_by_name(host, "name") : NULL;
	struct gui_preload_stats staged;
	int line = 0;

	if (label) {
		line = lv_font_get_line_height(lv_obj_get_style_text_font(label, LV_PART_MAIN));
	}
	gui_preload_stats(&staged);
	snprintk(note, size, "%u missing, line %d px, staged %u", ws_missing(), line,
		 (unsigned int)staged.peak);
	return translated() && !ws_missing() && line == BODY_LINE;
}

static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* The face, the launcher, Settings, General, About and back to the face in one language, whose
 * windows start at first_: the launcher is as it was under Settings */
#define LANGUAGE(name_, set_, title_, general_, about_, first_)                      \
	{ .what = name_ " face",                                                     \
	  .event = WS_ACTION,                                                        \
	  .action = (set_),                                                          \
	  .until = translated,                                                       \
	  .layer = "root",                                                           \
	  .check = text_drawn },                                                     \
		{ .what = name_ " face crown press",                                 \
		  .event = WS_PRESS,                                                 \
		  .taker = "root",                                                   \
		  .layer = "launcher",                                               \
		  .front = ws_none,                                                  \
		  .check = none_missing },                                           \
		{ .what = name_ " tap settings",                                     \
		  .event = WS_TAP,                                                   \
		  .at = settings_cell,                                               \
		  .layer = "launched",                                               \
		  .front = "preferences",                                            \
		  .target = "list",                                                  \
		  .label = "title",                                                  \
		  .text = (title_),                                                  \
		  .check = text_drawn },                                             \
		WS_TO_GENERAL(title_, general_),                                     \
		{ .what = name_ " tap about",                                        \
		  .event = WS_TAP,                                                   \
		  .id = "about",                                                     \
		  .layer = "app",                                                    \
		  .front = "preferences",                                            \
		  .depth = 2,                                                        \
		  .target = "list",                                                  \
		  .label = "title",                                                  \
		  .text = (about_),                                                  \
		  .check = body_line },                                              \
		{ .what = name_ " about crown press",                                \
		  .event = WS_PRESS,                                                 \
		  .taker = "app",                                                    \
		  .layer = "launcher",                                               \
		  .front = ws_none,                                                  \
		  .view = (first_) + 2 },                                            \
	{                                                                            \
		.what = name_ " face again", .event = WS_PRESS, .taker = "launcher", \
		.layer = "root", .front = ws_none, .check = text_drawn               \
	}

static const struct ws_step s_steps[] = {
	LANGUAGE("zh", chinese, "设置", "通用", "关于", 1),
	LANGUAGE("en", english, "Settings", "General", "About", 9),
};

const struct ws_test ws_table = {
	.name = "system text test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
