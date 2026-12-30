// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: labels bound to templates (Label), our own XML elements, font lists and the
 * loader's cache of TinyTTF's glyphs. Line breaking is test_wrap.c's.
 *
 * settings/locale may not be there: the tests register its two subjects themselves then, and
 * set them directly either way, as bind would when the settings are published.
 */
#include "harness.h"

#include "bind/bind.h"
#include "gui/gui.h"
#include "gui/text.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "text/text.h"

#include "datacenter/topics/topics.h"
#include "lvgl.h"

#include <string.h>

static char s_lang_buf[2][8];
static lv_subject_t *s_lang, *s_hour12;

/* settings/locale's subjects: bind's, or the test's own if there is no such topic */
static void locale_subjects(void)
{
	s_lang = loader_subject_find(NULL, "settings/locale.language");
	if (s_lang == NULL) {
		s_lang = lv_subject_create(LV_SUBJECT_TYPE_STRING);
		CHECK(s_lang != NULL);
		lv_subject_set_string_buffer_static(s_lang, s_lang_buf[0], s_lang_buf[1],
						    sizeof(s_lang_buf[0]));
		lv_subject_set_string(s_lang, "en");
		CHECK_EQ(loader_subject(NULL, "settings/locale.language", s_lang), 0);
	}
	s_hour12 = loader_subject_find(NULL, "settings/locale.hour12");
	if (s_hour12 == NULL) {
		s_hour12 = lv_subject_create(LV_SUBJECT_TYPE_INT);
		CHECK(s_hour12 != NULL);
		lv_subject_set_int(s_hour12, 1);
		CHECK_EQ(loader_subject(NULL, "settings/locale.hour12", s_hour12), 0);
	}
	/* Follow the language subject, if it is ours */
	text_init();
}

static void publish_time(uint8_t hour, uint8_t minute)
{
	struct dc_time_clock t = {
		.month = 11, .day = 3, .weekday = 2, .hour = hour, .minute = minute
	};

	CHECK_EQ(dc_publish(&dc_time_clock, &t, sizeof(t)), DC_OK);
	gui_step();
}

static void publish_percent(uint8_t percent)
{
	struct dc_power_battery b = { .percent = percent, .millivolts = 3900 };

	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
	gui_step();
}

static void publish_title(const char *title)
{
	struct dc_phone_music m = { 0 };

	strncpy(m.title, title, sizeof(m.title) - 1);
	CHECK_EQ(dc_publish(&dc_phone_music, &m, sizeof(m)), DC_OK);
	gui_step();
}

static void check_labels(lv_obj_t *scr)
{
	lv_obj_t *page;

	bind_sync();
	CHECK_EQ(subscribers(&dc_power_battery), 0);
	CHECK_EQ(test_component("t_text", "S:test/xml/text.xml"), 0);
	page = loader_create(scr, "t_text");
	CHECK(page != NULL);
	if (page == NULL)
		return;
	/* Only labels name power/battery, yet bind sees their observers */
	bind_sync();
	CHECK_EQ(subscribers(&dc_power_battery), 1);

	/* The data changes: the label fills its template in again */
	publish_percent(5);
	CHECK_STR(text_of(page, "n"), "n=5");
	publish_percent(6);
	CHECK_STR(text_of(page, "n"), "n=6");

	/* The 12 hour clock is a setting too, which the hour filter follows */
	lv_subject_set_int(s_hour12, 1);
	publish_time(22, 9);
	CHECK_STR(text_of(page, "hm"), "10:09");
	lv_subject_set_int(s_hour12, 0);
	CHECK_STR(text_of(page, "hm"), "22:09");
	publish_time(22, 10);
	CHECK_STR(text_of(page, "hm"), "22:10");
	lv_subject_set_int(s_hour12, 1);
	CHECK_STR(text_of(page, "hm"), "10:10");

	/* The language changes: entries are looked up again */
	CHECK_STR(text_of(page, "day"), "Tue");
	lv_subject_set_string(s_lang, "zh");
	CHECK_STR(text_of(page, "day"), "周二");
	lv_subject_set_string(s_lang, "en");
	CHECK_STR(text_of(page, "day"), "Tue");

	/*
	 * An entry that names another topic in another language: the label follows, and so do
	 * the subscriptions, without a page being built
	 */
	CHECK_STR(text_of(page, "topic"), "t.topic");
	CHECK_EQ(subscribers(&dc_phone_music), 0);
	publish_title("Song");
	text_set_face_dir("S:test/face/");
	/* Subscribed to at once, and caught up with what was published before */
	CHECK_STR(text_of(page, "topic"), "title Song");
	CHECK_EQ(subscribers(&dc_phone_music), 1);
	/*
	 * A label whose template another face's packs leave the same is left as it is, and still
	 * follows its subjects
	 */
	publish_time(22, 11);
	CHECK_STR(text_of(page, "hm"), "10:11");
	CHECK_STR(text_of(page, "day"), "Tue");
	lv_subject_set_string(s_lang, "zh");
	CHECK_STR(text_of(page, "topic"), "pct 6");
	CHECK_EQ(subscribers(&dc_phone_music), 0);
	/* "n" still names power/battery */
	CHECK_EQ(subscribers(&dc_power_battery), 1);
	lv_subject_set_string(s_lang, "en");
	CHECK_EQ(subscribers(&dc_phone_music), 1);
	text_set_face_dir(NULL);
	CHECK_EQ(subscribers(&dc_phone_music), 0);

	/* The labels go, and with them the subscriptions */
	lv_obj_delete(page);
	bind_sync();
	CHECK_EQ(subscribers(&dc_power_battery), 0);
	CHECK_EQ(subscribers(&dc_time_clock), 0);
	loader_component_drop("t_text");

	/* A name that is not there fails the page, as one in bind does */
	CHECK_EQ(test_component("t_text_bad", "S:test/xml/text_bad.xml"), 0);
	CHECK(loader_create(scr, "t_text_bad") == NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
	loader_component_drop("t_text_bad");
}

/* An app's page: its labels name the app's own data by the short names, as bind does */
static void check_app_label(lv_obj_t *scr)
{
	static const struct dc_topic *const topics[] = { &tapp_main };
	struct test_main m = { .count = 3 };
	lv_obj_t *page;

	CHECK_EQ(test_component("t_text_app", "S:test/xml/text_app.xml"), 0);
	CHECK_EQ(bind_app("t_text_app", "tapp", topics, 1), 0);
	page = loader_create(scr, "t_text_app");
	CHECK(page != NULL);
	if (page == NULL)
		goto out;
	bind_sync();
	CHECK_EQ(dc_publish(&tapp_main, &m, sizeof(m)), DC_OK);
	gui_step();
	CHECK_STR(text_of(page, "count"), "count 03");
	/* A language change compiles it again, still finding the page's own names */
	lv_subject_set_string(s_lang, "zh");
	CHECK_STR(text_of(page, "count"), "count 03");
	lv_subject_set_string(s_lang, "en");
	lv_obj_delete(page);
	bind_sync();
out:
	bind_drop("t_text_app");
	loader_component_drop("t_text_app");
}

/* ---------------------------------------------------------------- our elements */

static char s_value[16];

static lv_obj_t *widget_create(lv_obj_t *parent)
{
	return lv_obj_create(parent);
}

/* Takes digits only */
static void widget_attr(lv_obj_t *obj, const char *name, const char *value)
{
	LV_UNUSED(obj);
	CHECK_STR(name, "t_value");
	if (value[0] < '0' || value[0] > '9') {
		LV_LOG_WARN("t_widget: %s is no number", value);
		return;
	}
	lv_snprintf(s_value, sizeof(s_value), "%s", value);
}

static void check_widgets(lv_obj_t *scr)
{
	static const char *const attrs[] = { "t_value", NULL };
	lv_obj_t *page, *w, *ext;

	CHECK_EQ(loader_add_widget("t_widget", widget_create, attrs, widget_attr), 0);
	/* A name that is taken is not taken again, ours or LVGL's */
	CHECK_EQ(loader_add_widget("t_widget", widget_create, attrs, widget_attr), -1);
	CHECK_EQ(loader_add_widget("Label", widget_create, attrs, widget_attr), -1);

	CHECK_EQ(test_component("t_ext", "S:test/xml/widget_ext.xml"), 0);
	CHECK_EQ(test_component("t_widgets", "S:test/xml/widget.xml"), 0);
	page = loader_create(scr, "t_widgets");
	CHECK(page != NULL);
	if (page == NULL)
		goto out;
	w = lv_obj_find_by_name(page, "w");
	ext = lv_obj_find_by_name(page, "ext");
	/* Ours to the element, the rest to lv_obj */
	CHECK_STR(s_value, "7");
	lv_obj_update_layout(page);
	CHECK_EQ(lv_obj_get_width(w), 40);
	CHECK(loader_is_widget(w, "t_widget"));
	CHECK(!loader_is_widget(w, "Label"));
	CHECK(!loader_is_widget(page, "t_widget"));
	/* A component built on Label is one, and binds its text */
	CHECK(loader_is_widget(ext, "Label"));
	CHECK_STR(lv_label_get_text(ext), "Tue");
	lv_obj_delete(page);

	/* A value the element does not take fails the page */
	CHECK_EQ(test_component("t_widget_bad", "S:test/xml/widget_bad.xml"), 0);
	CHECK(loader_create(scr, "t_widget_bad") == NULL);
	loader_component_drop("t_widget_bad");
out:
	loader_component_drop("t_widgets");
	loader_component_drop("t_ext");
}

/* ---------------------------------------------------------------- fonts */

/* The advance of letter followed by next, and whether the font has letter */
static int32_t advance(const lv_font_t *font, uint32_t letter, uint32_t next, bool *found)
{
	lv_font_glyph_dsc_t g;

	memset(&g, 0, sizeof(g));
	*found = lv_font_get_glyph_dsc(font, &g, letter, next);
	return g.adv_w;
}

/*
 * The loader's cache of TinyTTF's glyphs: a pair asked for again is the same, kerning and all;
 * two pairs of one letter in one slot of the cache, (letter * 31 + next) % 64, each their own:
 * "AV", and A before U+0096, a control character the font has no glyph for, so no kerning; and
 * a character the font lacks still lacking
 */
static void check_glyph_cache(const lv_font_t *font)
{
	int32_t av, a;
	bool found;

	av = advance(font, 'A', 'V', &found);
	CHECK(found);
	a = advance(font, 'A', 0, &found);
	/* Instrument Sans draws "AV" closer than an A alone: there is kerning to keep */
	CHECK(av < a);
	CHECK_EQ(advance(font, 'A', 0x96, &found), a);
	CHECK_EQ(advance(font, 'A', 'V', &found), av);
	CHECK_EQ(advance(font, 'A', 0x96, &found), a);
	advance(font, 0x5D0, 0, &found);
	CHECK(!found);
	advance(font, 0x5D0, 0, &found);
	CHECK(!found);
}

/*
 * A font list is one view of its faces, which draws with each in turn: never an LVGL fallback
 * chain. In English the family Instrument Sans has Noto Sans SC after it, which draws the Han
 * Instrument Sans lacks; the icon family stands alone. Hebrew is in neither list.
 */
static void check_font_list(lv_obj_t *scr)
{
	const lv_font_t *font, *alone;
	lv_font_glyph_dsc_t g;
	lv_obj_t *page;

	CHECK_EQ(test_component("t_font_list", "S:test/xml/font_list.xml"), 0);
	page = loader_create(scr, "t_font_list");
	CHECK(page != NULL);
	if (page == NULL)
		goto out;
	font = lv_obj_get_style_text_font(lv_obj_find_by_name(page, "text"), LV_PART_MAIN);
	alone = lv_obj_get_style_text_font(lv_obj_find_by_name(page, "alone"), LV_PART_MAIN);
	/* The list of two faces and the list of one are views, with no LVGL fallback chain */
	CHECK(font->fallback == NULL && alone->fallback == NULL);
	CHECK_EQ(font_view_faces(font), 2);
	CHECK_EQ(font_view_faces(alone), 1);
	/* Han is not in Instrument Sans: the second face draws it, through the view */
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font, &g, 0x4E2D, 0));
	CHECK(g.resolved_font == font);
	CHECK_EQ(g.gid.index >> 24, 1);
	/* A miss for the list of one face: the one that is wanted */
	CHECK(!lv_font_get_glyph_dsc(alone, &g, 0x4E2D, 0));
	/* Drawn without a word about a glyph a face lacks */
	loader_capture_begin();
	lv_refr_now(NULL);
	CHECK_EQ(loader_capture_end(), 0);
	/* Glyph missing from both faces: no crash, placeholder rendered */
	memset(&g, 0, sizeof(g));
	CHECK(!lv_font_get_glyph_dsc(font, &g, 0x5D0, 0));
	lv_label_set_text(lv_obj_find_by_name(page, "text"), "A\xD7\x90");
	lv_refr_now(NULL);
	check_glyph_cache(font);
	lv_obj_delete(page);
out:
	loader_component_drop("t_font_list");
}

void test_text(void)
{
	lv_obj_t *scr = lv_screen_active();

	locale_subjects();
	text_set_language("en");
	check_labels(scr);
	check_app_label(scr);
	check_widgets(scr);
	check_font_list(scr);
	text_set_language("en");
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
