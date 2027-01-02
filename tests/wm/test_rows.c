// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: what Settings' lists of pages have, and where their rows go: the root six rows, each
 * with an icon the font has on a round tile of a color of its own, General and Health a row for
 * each page below them, in this order and in both languages. Each row opens the page it names,
 * which the log says as it closes, and going back from one over another finds both lists where they
 * were left. Any of these pages can be the one a stack starts from, and its rows open theirs there
 * too.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "gui/preload.h"
#include "settings/settings.h"
#include "src/misc/lv_text_private.h"
#include "wm/page_manager.h"

#include <stdio.h>
#include <string.h>

#define PREFERENCES "S:system/preferences/"

/* The lists' rows from the top, each named after its page. What a page's title says is the row's
 * words, or shorter ones */
static const struct line {
	const char *list, *page;
	/* The root's alone: the icon, and the color under it */
	uint32_t icon, tile;
	const char *en, *zh, *title_en, *title_zh;
} lines[] = {
	{ "root", "phone", 0xe32c, 0x208239, "Phone", "手机", "Phone", "手机" },
	{ "root", "quiet", 0xe51c, 0x5e5ce6, "Do Not Disturb", "勿扰", "Do Not Disturb", "勿扰" },
	{ "root", "display", 0xe518, 0x0071e3, "Display & Brightness", "显示与亮度", "Display",
	  "显示与亮度" },
	{ "root", "vibration", 0xe62d, 0xd70015, "Vibration", "振动", "Vibration", "振动" },
	{ "root", "health", 0xe87d, 0xd62e7c, "Health", "健康", "Health", "健康" },
	{ "root", "general", 0xe8b8, 0x6e6e73, "General", "通用", "General", "通用" },
	{ "health", "sit", 0, 0, "Reminder to Get Up", "久坐提醒", "Get Up", "久坐提醒" },
	{ "health", "heart", 0, 0, "Heart Rate", "心率", "Heart Rate", "心率" },
	{ "general", "about", 0, 0, "About", "关于", "About", "关于" },
	{ "general", "datetime", 0, 0, "Date & Time", "日期与时间", "Date & Time", "日期与时间" },
	{ "general", "language", 0, 0, "Language", "语言", "Language", "语言" },
};

/* Whether the page is one of those lists */
static bool is_list(const char *page)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(lines); i++) {
		if (strcmp(lines[i].list, page) == 0)
			return true;
	}
	return false;
}

static void failed(const char *page, const char *what)
{
	printf("  FAIL: %s: %s\n", page, what);
	test_failures++;
}

/* The round tile with the line's icon, whole, in white */
static void icon(const struct line *l, lv_obj_t *tile)
{
	const lv_font_t *font = lv_obj_get_style_text_font(tile, LV_PART_MAIN);
	lv_font_glyph_dsc_t glyph = { 0 };
	const char *text = lv_label_get_text(tile);
	uint32_t at = 0;

	if (lv_text_encoded_next(text, &at) != l->icon || text[at] != '\0')
		failed(l->page, "another icon");
	if (!lv_font_get_glyph_dsc(font, &glyph, l->icon, 0) || glyph.is_placeholder)
		failed(l->page, "the font has no such icon");
	CHECK_EQ(lv_obj_get_width(tile), 48);
	CHECK_EQ(lv_obj_get_height(tile), 48);
	CHECK(lv_obj_get_style_radius(tile, LV_PART_MAIN) >= 24);
	CHECK_EQ(lv_obj_get_style_bg_opa(tile, LV_PART_MAIN), LV_OPA_COVER);
	CHECK_EQ(lv_color_to_u32(lv_obj_get_style_text_color(tile, LV_PART_MAIN)) & 0xffffff,
		 0xffffff);
	if ((lv_color_to_u32(lv_obj_get_style_bg_color(tile, LV_PART_MAIN)) & 0xffffff) != l->tile)
		failed(l->page, "another color under the icon");
}

/* The page has the list's rows and no other, in this order, one under the other and alike */
static void has_rows(lv_obj_t *page, const char *list, bool chinese)
{
	lv_obj_t *rows = part(page, "list");
	int32_t y = 0, x = -1;
	uint32_t n = 0;

	if (rows == NULL)
		return;
	lv_obj_update_layout(page);
	for (size_t i = 0; i < DC_ARRAY_SIZE(lines); i++) {
		const struct line *l = &lines[i];
		lv_obj_t *row = lv_obj_get_child(rows, (int32_t)n), *words;
		const char *name = row != NULL ? lv_obj_get_name(row) : NULL;

		if (strcmp(l->list, list) != 0)
			continue;
		if (name == NULL || strcmp(name, l->page) != 0 ||
		    lv_obj_get_child_count(row) != 2) {
			failed(list, "other rows");
			return;
		}
		/* An icon before the words, or a chevron after them */
		words = lv_obj_get_child(row, l->icon != 0);
		if (l->icon != 0)
			icon(l, lv_obj_get_child(row, 0));
		if (strcmp(lv_label_get_text(words), chinese ? l->zh : l->en) != 0)
			failed(l->page, "other words");
		if (x < 0)
			x = lv_obj_get_x(words);
		CHECK_EQ(lv_obj_get_x(words), x);
		CHECK_EQ(lv_obj_get_y(row), y);
		CHECK_EQ(lv_obj_get_height(row), 84);
		y += 94;
		n++;
	}
	CHECK_EQ(lv_obj_get_child_count(rows), n);
}

/* Each row of the list on the page: its page, with the rows that one has, and back */
static void opens(lv_obj_t *page, const char *list)
{
	char closed[64];
	lv_obj_t *over;

	for (size_t i = 0; page != NULL && i < DC_ARRAY_SIZE(lines); i++) {
		const struct line *l = &lines[i];

		if (strcmp(l->list, list) != 0)
			continue;
		over = open_page(page, l->page);
		if (over == NULL)
			continue;
		shows(over, "title", l->title_en, __LINE__);
		publish_language("zh");
		run_for(50);
		shows(over, "title", l->title_zh, __LINE__);
		has_rows(page, list, true);
		publish_language("en");
		run_for(50);
		if (is_list(l->page)) {
			has_rows(over, l->page, false);
			opens(over, l->page);
		}
		lv_snprintf(closed, sizeof(closed), "pm: close " PREFERENCES "%s.xml", l->page);
		go_back(page, over, closed);
	}
}

static int32_t scrolled(lv_obj_t *page)
{
	return lv_obj_get_scroll_y(part(page, "list"));
}

/* A page over one of a row that the root's list had to be moved for, and one over a list that was
 * moved as well: each list is as it was left */
static void stays(lv_obj_t *root)
{
	static const struct {
		const char *first, *second;
	} ways[] = { { "general", "language" }, { "quiet", "to" } };
	lv_obj_t *first, *second;
	int32_t at, under;

	for (size_t i = 0; i < DC_ARRAY_SIZE(ways); i++) {
		/* From the end of the root's list: Do Not Disturb's row is not in view there */
		lv_obj_scroll_to_view(part(root, "general"), LV_ANIM_OFF);
		first = open_page(root, ways[i].first);
		second = open_page(first, ways[i].second);
		if (second == NULL)
			return;
		at = scrolled(root);
		CHECK(at > 0);
		/* Its own list is longer than the panel, General's is not */
		under = scrolled(first);
		CHECK_EQ(under > 0, i == 1);
		CHECK_EQ(pm_depth(), 2);
		tap(second, "back");
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK(pm_depth() == 1 && pm_settle() == first);
		CHECK_EQ(scrolled(first), under);
		CHECK_EQ(scrolled(root), at);
		/* By a finger from the edge this time */
		swipe(5, 250, PANEL_W / 2, 0, 8, 50, false);
		run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
		CHECK_EQ(pm_depth(), 0);
		CHECK(!lv_obj_is_hidden(root));
		CHECK_EQ(scrolled(root), at);
	}
}

/* A stack that starts from a page: there is none under it to go back to */
static struct pm_page *start_from(const char *name)
{
	static const char owner[] = "rows";
	char path[64];
	enum gui_load state = GUI_LOADING;
	struct pm_page *base;

	lv_snprintf(path, sizeof(path), PREFERENCES "%s.xml", name);
	for (unsigned int i = 0; i < 500 && state == GUI_LOADING; i++) {
		state = gui_preload(owner, path);
		osal_sleep_ms(2);
	}
	CHECK_EQ(state, GUI_READY);
	base = pm_page_build(&settings_desc, name);
	gui_preload_release(owner);
	if (base == NULL) {
		failed(name, "is not built");
		return NULL;
	}
	pm_page_show(base);
	run_for(50);
	CHECK_EQ(pm_depth(), 0);
	return base;
}

/* The row about the heart rate only on a watch with the sensor, as Settings finds it when it comes
 * to the front; the others stay where they are. test_registry() has published what says so */
static void only_with_sensor(void)
{
	static const uint8_t none[8];
	const struct dc_topic *watch = NULL;
	struct pm_page *base = start_from("health");
	lv_obj_t *page, *row;

	for (size_t i = 0; i < settings_desc.ntopics; i++)
		if (!strcmp(settings_desc.topics[i]->name, "preferences/watch"))
			watch = settings_desc.topics[i];
	CHECK(watch && watch->size <= sizeof(none));
	if (!watch || base == NULL)
		return;
	page = pm_page_host(base);
	row = part(page, "heart");
	CHECK_EQ(dc_publish(watch, none, watch->size), DC_OK);
	run_for(20);
	CHECK(row && lv_obj_is_hidden(row));
	lv_obj_update_layout(page);
	CHECK_EQ(lv_obj_get_y(part(page, "sit")), 0);
	CHECK_EQ(settings_desc.system->enter(), 0);
	run_for(20);
	settings_desc.system->leave();
	CHECK(row && !lv_obj_is_hidden(row));
	pm_page_drop(base);
}

void test_rows(void)
{
	struct pm_page *base;
	lv_obj_t *root;

	publish_language("en");
	only_with_sensor();
	base = start_from("root");
	if (base == NULL)
		return;
	root = pm_page_host(base);
	has_rows(root, "root", false);
	opens(root, "root");
	stays(root);
	pm_unwind();
	pm_page_drop(base);

	for (size_t i = 0; i < DC_ARRAY_SIZE(lines); i++) {
		base = start_from(lines[i].page);
		if (base == NULL)
			continue;
		shows(pm_page_host(base), "title", lines[i].title_en, __LINE__);
		if (is_list(lines[i].page)) {
			has_rows(pm_page_host(base), lines[i].page, false);
			opens(pm_page_host(base), lines[i].page);
		}
		pm_unwind();
		pm_page_drop(base);
	}
	run_for(20);
}
