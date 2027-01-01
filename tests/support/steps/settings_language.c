// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Settings' Language page, docs/architecture/system-surfaces.md, "Watch test",
 * for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=settings_language), as steps of the watch step runner (watch_steps.h):
 * from the face in English, Settings opened from the launcher, General and Language by their rows,
 * and Chinese by its own; then General and Settings' root by the chevron and the launcher and the
 * face by the crown, all in Chinese; and the same way back to English, as
 * tests/scripts/settings_language.bridge does on QEMU. The image starts without the phones the
 * watch is paired with, so the page has no row for a phone's language. The open page and the two
 * under it must change in place, each label as high as a line of the font it has, and no font may
 * lack a code point the text asks for. After each change the strip is swiped to hello0 and back:
 * its page, which was built before the change, must have the fonts of the language in use, and the
 * face those it declares. The run sets English first and at the end the language it found.
 */
#include "../watch_steps.h"

#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/settings.h"
#include "gui/gui.h"
#include "gui/text.h"
#include "lvgl.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include <errno.h>
#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#ifndef CONFIG_JANUS_TEST_APPS
#error "This watch test goes to the tests' applications: add -DCONFIG_JANUS_TEST_APPS=y"
#endif

/* Where the families of a text style's fonts are */
#define INSTRUMENT "S:fonts/instrument-sans/"
#define NOTO	   "S:fonts/noto-sans-sc/"

/* What a language says of Settings: its root's title and General's, with the rows of that; and the
 * family a text style has first in it */
struct words {
	const char *code, *settings, *general, *about, *datetime, *language, *family;
};

static const struct words en = { "en",		"Settings", "General", "About",
				 "Date & Time", "Language", INSTRUMENT };
static const struct words zh = { "zh", "设置", "通用", "关于", "日期与时间", "语言", NOTO };

/* The language of the volume as the run found it */
static struct dc_settings_locale s_found;

static bool in_use(const char *language)
{
	struct dc_settings_locale now;

	return dc_read(&dc_settings_locale, &now, sizeof(now)) == DC_OK &&
	       !strcmp(now.language, language);
}

/* The run starts in English, whatever the volume is in */
static int start(void)
{
	if (!s_found.language[0] &&
	    dc_read(&dc_settings_locale, &s_found, sizeof(s_found)) != DC_OK) {
		return -EIO;
	}
	return ws_set_language(en.code);
}

static int restore(void)
{
	return ws_set_language(s_found.language);
}

static bool restored(void)
{
	return in_use(s_found.language);
}

/* The page of Settings whose list has the row of that name, on top or under the page open */
static lv_obj_t *page_with(const char *row)
{
	lv_obj_t *obj = lv_obj_find_by_name(lv_screen_active(), row);

	while (obj && !lv_obj_find_by_name(obj, "title")) {
		obj = lv_obj_get_parent(obj);
	}
	return obj;
}

/* Whether the label of that name on a page, or one in the row of that name, is text */
static bool shows(lv_obj_t *page, const char *name, const char *text)
{
	lv_obj_t *obj = lv_obj_find_by_name(page, name), *label;

	if (obj && lv_obj_check_type(obj, &lv_label_class)) {
		return !strcmp(lv_label_get_text(obj), text);
	}
	for (uint32_t i = 0; obj && i < lv_obj_get_child_count(obj); i++) {
		label = lv_obj_get_child(obj, (int32_t)i);
		if (lv_obj_check_type(label, &lv_label_class) &&
		    !strcmp(lv_label_get_text(label), text)) {
			return true;
		}
	}
	return false;
}

/* The labels a page has on the screen, each of one line and as high as that needs, but for the
 * tiles of the root's icons, and those of them not as high as a line of their font */
struct lines {
	unsigned all, off;
};

static lv_obj_tree_walk_res_t count_line(lv_obj_t *obj, void *user)
{
	struct lines *lines = user;

	if (lv_obj_check_type(obj, &lv_label_class) && lv_obj_is_visible(obj) &&
	    lv_obj_get_style_height(obj, LV_PART_MAIN) == LV_SIZE_CONTENT) {
		lines->all++;
		if (lv_obj_get_content_height(obj) !=
		    lv_font_get_line_height(lv_obj_get_style_text_font(obj, LV_PART_MAIN))) {
			lines->off++;
		}
	}
	return LV_OBJ_TREE_WALK_NEXT;
}

/* What every window of Settings must show: its root and General, on top or under the page open, in
 * the language, the lines of the page on top as high as their fonts, and no code point missing */
static bool settings_in(const struct words *words, char *note, size_t size)
{
	lv_obj_t *root = page_with("general"), *general = page_with("about");
	struct lines lines = { 0 };

	if (!root || !shows(root, "title", words->settings) ||
	    !shows(root, "general", words->general)) {
		snprintk(note, size, "the root is not in %s", words->code);
		return false;
	}
	if (pm_depth() && (!general || !shows(general, "title", words->general) ||
			   !shows(general, "about", words->about) ||
			   !shows(general, "datetime", words->datetime) ||
			   !shows(general, "language", words->language))) {
		snprintk(note, size, "General is not in %s", words->code);
		return false;
	}
	lv_obj_tree_walk(pm_depth() ? pm_settle() : root, count_line, &lines);
	snprintk(note, size, "%s, %u lines, %u off, %u missing", words->code, lines.all, lines.off,
		 ws_missing());
	return in_use(words->code) && lines.all && !lines.off && !ws_missing();
}

/* The Language page: a row for each language, and the check mark on the one in use alone */
static bool page_in(const struct words *words, char *note, size_t size)
{
	lv_obj_t *page = pm_settle();
	lv_obj_t *list = page ? lv_obj_find_by_name(page, "list") : NULL;
	uint32_t rows = list ? lv_obj_get_child_count(list) : 0;
	bool marked, wanted, found = false;
	lv_obj_t *row;

	for (uint32_t i = 0; i < rows; i++) {
		row = lv_obj_get_child(list, i);
		wanted = !strcmp(lv_obj_get_name(row), words->code);
		marked = lv_obj_get_style_opa_recursive(lv_obj_get_child(row, 1), LV_PART_MAIN) !=
			 LV_OPA_TRANSP;
		if (marked != wanted) {
			snprintk(note, size, "row %s is %smarked", lv_obj_get_name(row),
				 marked ? "" : "not ");
			return false;
		}
		found |= wanted;
	}
	if (!found) {
		snprintk(note, size, "%u rows, none for %s", (unsigned int)rows, words->code);
		return false;
	}
	return settings_in(words, note, size);
}

static bool root_en(char *note, size_t size)
{
	return settings_in(&en, note, size);
}

static bool root_zh(char *note, size_t size)
{
	return settings_in(&zh, note, size);
}

static bool page_en(char *note, size_t size)
{
	return page_in(&en, note, size);
}

static bool page_zh(char *note, size_t size)
{
	return page_in(&zh, note, size);
}

/* The launcher draws a gear for Settings and no text of it: the title it has for it, "@key", whose
 * first letter it would draw without the gear, is in the language */
static bool launcher_in(const struct words *words, char *note, size_t size)
{
	const struct apps_desc *settings = apps_lookup("preferences");
	const char *title = settings && settings->title ? gui_tr(settings->title + 1) : "";

	snprintk(note, size, "title %s, %u missing", title, ws_missing());
	return !strcmp(title, words->settings) && !ws_missing();
}

static bool launcher_en(char *note, size_t size)
{
	return launcher_in(&en, note, size);
}

static bool launcher_zh(char *note, size_t size)
{
	return launcher_in(&zh, note, size);
}

/* Whether the font of a label looks in a file of that family first */
static bool first_in(lv_obj_t *label, const char *family)
{
	const char *file = gui_font_file(lv_obj_get_style_text_font(label, LV_PART_MAIN));

	return file && !strncmp(file, family, strlen(family));
}

/* The labels of a page by the family their font has first; hello is the one that says so */
struct families {
	unsigned instrument, noto;
	lv_obj_t *hello;
};

static lv_obj_tree_walk_res_t count_family(lv_obj_t *obj, void *user)
{
	struct families *families = user;

	if (lv_obj_check_type(obj, &lv_label_class)) {
		families->instrument += first_in(obj, INSTRUMENT);
		families->noto += first_in(obj, NOTO);
		if (!strcmp(lv_label_get_text(obj), "Hello World")) {
			families->hello = obj;
		}
	}
	return LV_OBJ_TREE_WALK_NEXT;
}

/* Of the page in the middle of the strip */
static struct families middle(void)
{
	struct families families = { 0 };
	lv_obj_t *host = root_host(root_index());

	if (host) {
		lv_obj_tree_walk(host, count_family, &families);
	}
	return families;
}

/* The face, whose date and texts are the language's. The system's faces declare Instrument Sans
 * by its family, which is first then in every language */
static bool face_in(const struct words *words, char *note, size_t size)
{
	struct ws_labels labels = ws_labels();
	struct families families = middle();

	/* The last two: how many have Instrument Sans first, and how many Noto Sans SC */
	snprintk(note, size, "%u labels, %u Chinese, %u missing, %u/%u first", labels.all,
		 labels.han, ws_missing(), families.instrument, families.noto);
	return in_use(words->code) && labels.all && (words == &zh) == (labels.han > 0) &&
	       !ws_missing() && families.instrument && !families.noto;
}

/* hello0's title names a text style: the fonts of the language, once the strip has built its page
 * again */
static bool strip_in(const struct words *words)
{
	struct families families = middle();

	return in_use(words->code) && families.hello && first_in(families.hello, words->family);
}

static bool strip_note(const struct words *words, char *note, size_t size)
{
	struct families families = middle();

	snprintk(note, size, "%s, %u Instrument, %u Noto first, %u missing", words->code,
		 families.instrument, families.noto, ws_missing());
	return strip_in(words) && !ws_missing();
}

static bool strip_en(void)
{
	return strip_in(&en);
}

static bool strip_zh(void)
{
	return strip_in(&zh);
}

static bool hello0_en(char *note, size_t size)
{
	return strip_note(&en, note, size);
}

static bool hello0_zh(char *note, size_t size)
{
	return strip_note(&zh, note, size);
}

static bool face_en(char *note, size_t size)
{
	return face_in(&en, note, size);
}

static bool face_zh(char *note, size_t size)
{
	return face_in(&zh, note, size);
}

static bool en_in_use(void)
{
	return in_use(en.code);
}

static bool zh_in_use(void)
{
	return in_use(zh.code);
}

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* A press of the crown, with no destination in front after it */
#define PRESS(what_, taker_, layer_, view_, check_) \
	{ .what = (what_),                          \
	  .event = WS_PRESS,                        \
	  .taker = (taker_),                        \
	  .layer = (layer_),                        \
	  .front = ws_none,                         \
	  .view = (view_),                          \
	  .check = (check_) }

/* A tap that leaves Settings' root in front, its list the crown's target */
#define ROOT(what_, title_, check_)                                                    \
	.what = (what_), .event = WS_TAP, .layer = "launched", .front = "preferences", \
	.target = "list", .label = "title", .text = (title_), .check = (check_)

/* A tap on the object id_ that leaves General or the Language page over it in front, its list the
 * crown's target */
#define PAGE(what_, id_, depth_, title_, check_)                                               \
	.what = (what_), .event = WS_TAP, .id = (id_), .layer = "app", .front = "preferences", \
	.depth = (depth_), .target = "list", .label = "title", .text = (title_), .check = (check_)

/* From the face in one language to the face in the other, whose windows start at first_ */
#define SWITCH(from, to, from_settings, from_general, from_language, to_settings, to_general,      \
	       to_language, first_)                                                                \
	PRESS(#from " face crown press", "root", "launcher", 0, launcher_##from),                  \
		{ ROOT(#from " tap settings", from_settings, root_##from), .at = settings_cell },  \
		WS_TO_GENERAL(from_settings, from_general),                                        \
		{ PAGE(#from " tap language", "language", 2, from_language, page_##from) },        \
		{ PAGE(#from " tap " #to, #to, 2, to_language, page_##to), .until = to##_in_use }, \
		{ PAGE(#to " tap back", "back", 1, to_general, root_##to) },                       \
		{ ROOT(#to " tap back again", to_settings, root_##to), .id = "back",               \
		  .from_end = true },                                                              \
		PRESS(#to " settings crown press", "launched", "launcher", (first_) + 1,           \
		      launcher_##to),                                                              \
		PRESS(#to " launcher crown press", "launcher", "launcher", (first_),               \
		      launcher_##to),                                                              \
		PRESS(#to " face", "launcher", "root", (first_), face_##to)

/* From the face to hello0 beside it, whose page was there before the change, and back */
#define STRIP(in_)                                                                          \
	{ .what = #in_ " swipe to hello0",                                                  \
	  .event = WS_SWIPE,                                                                \
	  .layer = "root",                                                                  \
	  .app = "hello0",                                                                  \
	  .front = "hello0",                                                                \
	  .until = strip_##in_,                                                             \
	  .check = hello0_##in_ },                                                          \
	{                                                                                   \
		.what = #in_ " swipe to the face", .event = WS_EDGE_SWIPE, .layer = "root", \
		.front = ws_none, .check = face_##in_                                       \
	}

static const struct ws_step s_steps[] = {
	/* 1: the face in English */
	{ .what = "en face",
	  .event = WS_ACTION,
	  .action = start,
	  .until = en_in_use,
	  .layer = "root",
	  .check = face_en },
	/* 2 to 12: to Chinese; the launcher is as Settings found it, then as the face opened it */
	SWITCH(en, zh, "Settings", "General", "Language", "设置", "通用", "语言", 2),
	/* 13 and 14: hello0 in Chinese */
	STRIP(zh),
	/* 15 to 25: and back */
	SWITCH(zh, en, "设置", "通用", "语言", "Settings", "General", "Language", 15),
	/* 26 and 27: hello0 in English */
	STRIP(en),
	/* 28: the language found */
	{ .what = "restore",
	  .event = WS_ACTION,
	  .action = restore,
	  .until = restored,
	  .layer = "root" },
};

const struct ws_test ws_table = {
	.name = "settings language test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
