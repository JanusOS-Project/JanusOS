// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the range and wrapping Pickers of a page (docs/architecture/input.md). A range
 * Picker's options are its values from min to its limit, in its format; selected and bind take
 * a value, held to the range; onChange carries the value through the app's event topic, by a
 * touch and by the crown, where an options Picker carries the index of its option. A maxBind
 * subject lowers the limit and makes the options again without telling the app; a maxBind
 * the page does not have, or one that is not an int, fails the page. A wrapping Picker's
 * value is the same wherever the roller's repeated pages show it.
 */
#include "harness.h"

#include "gui/crown.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "loader/wheel.h"
#include "runtime/abi.h"

#include <stdio.h>
#include <string.h>

#define RANGE	"S:test/xml/picker_range.xml"
#define NO_MAX	"S:test/xml/picker_range_no_max.xml"
#define STR_MAX "S:test/xml/picker_range_str_max.xml"

static const struct dc_topic *const s_topics[] = { &tapp_main, &tapp_edit };

static struct {
	struct rtm_event ev[8];
	unsigned int n;
} s_got;

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	if (s_got.n < DC_ARRAY_SIZE(s_got.ev))
		memcpy(&s_got.ev[s_got.n], data, sizeof(struct rtm_event));
	s_got.n++;
}

/* The runner runs the executor itself */
static void kick(void *user)
{
	(void)user;
}

static char s_path[48];
static struct gui_app_page s_page;
static lv_obj_t *s_obj;
static dc_exec_t s_ex;

/* Show a page of the test app, in place of the one showing */
static int show(const char *file)
{
	static const struct dc_topic *const main_only[] = { &tapp_main };

	gui_page_delete(s_obj, &s_page);
	snprintf(s_path, sizeof(s_path), "S:test/xml/%s.xml", file);
	s_page = (struct gui_app_page){
		.path = s_path,
		.app = "tapp",
		.topics = strcmp(file, "picker_range") ? main_only : s_topics,
		.ntopics = strcmp(file, "picker_range") ? 1 : DC_ARRAY_SIZE(s_topics),
		.events = &tapp_ui,
	};
	wait_ready(&s_page, s_path);
	s_obj = gui_page_create(lv_screen_active(), &s_page);
	gui_preload_release(&s_page);
	return s_obj != NULL ? 0 : -1;
}

/* A Picker's change, as a finger's release sends it: the roller's selection moved, then it
 * tells. Returns how many events the app got */
static unsigned int changed(lv_obj_t *picker, uint32_t index)
{
	unsigned int before = s_got.n;

	wheel_show(picker, index);
	lv_obj_send_event(picker, LV_EVENT_VALUE_CHANGED, NULL);
	dc_exec_run(s_ex);
	return s_got.n - before;
}

static void check_got(unsigned int i, const char *callback, const char *data)
{
	if (i >= s_got.n) {
		CHECK(i < s_got.n);
		return;
	}
	CHECK_STR(s_got.ev[i].callback, callback);
	CHECK_STR(s_got.ev[i].user_data, data);
	CHECK_EQ(s_got.ev[i].code, RTM_EVENT_VALUE_CHANGED);
}

/* Let the roller's animations end: LVGL's animations run by a timer of their own, so go on
 * until the count is the one at rest again */
static void settle(void)
{
	uint16_t rest = lv_anim_count_running();
	unsigned t;

	for (t = 0; t < 2000 && (t < 1200 || lv_anim_count_running() > rest); t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* Count every LV_EVENT_VALUE_CHANGED the Picker gets, the loader's or LVGL's own */
static void count_change(lv_event_t *e)
{
	(*(unsigned int *)lv_event_get_user_data(e))++;
}

static lv_obj_t *part(const char *id)
{
	return lv_obj_find_by_name(s_obj, id);
}

static int32_t value_of(lv_obj_t *picker)
{
	int32_t value = -1;

	CHECK(plan_picker_value(picker, &value));
	return value;
}

static void check_options(void)
{
	static char years[5 * 100];
	lv_obj_t *year = part("year"), *month = part("month"), *negative = part("negative");
	lv_obj_t *opt = part("opt"), *minute = part("minute");
	size_t n = 0;
	int32_t value;

	CHECK(year && month && negative && opt && minute);
	if (!(year && month && negative && opt && minute))
		return;
	/* The default format, %d: a hundred years, one per line, from first to last */
	CHECK_EQ(lv_roller_get_option_count(year), 100);
	for (int v = 2000; v <= 2099; v++)
		n += (size_t)snprintf(years + n, sizeof(years) - n, "%d\n", v);
	years[n - 1] = 0;
	CHECK_STR(lv_roller_get_options(year), years);
	/* A format of the page's: the same values, zero-padded */
	CHECK_EQ(lv_roller_get_option_count(month), 12);
	CHECK_STR(lv_roller_get_options(month), "01\n02\n03\n04\n05\n06\n07\n08\n09\n10\n11\n12");
	/* A negative range, which selected picks its second value of */
	CHECK_EQ(lv_roller_get_option_count(negative), 128);
	CHECK(strncmp(lv_roller_get_options(negative) + 6 * 2, "-9997\n", 6) == 0);
	CHECK_EQ(value_of(negative), -9998);
	/* An options Picker's lines are as the page gives them */
	CHECK_EQ(lv_roller_get_option_count(opt), 3);
	CHECK_STR(lv_roller_get_options(opt), "a\nb\nc");
	CHECK_EQ(value_of(opt), 1);
	/* A wrapping Picker's roller repeats its options on pages, and counts them once */
	CHECK_EQ(lv_roller_get_option_count(minute), 60);
	CHECK(strstr(lv_roller_get_options(minute), "\n59\n0\n") != NULL);
	CHECK_EQ(lv_roller_get_selected(minute), 0);

	/* selected is a value: the year 2026 is the twenty-seventh option */
	CHECK_EQ(lv_roller_get_selected(year), 26);
	CHECK_EQ(value_of(year), 2026);
	/* A number that is no Picker's is no value */
	value = 7;
	CHECK(!plan_picker_value(lv_screen_active(), &value));
	CHECK_EQ(value, 7);
	(void)value;
}

/* A bind subject gives a range Picker its value, held to the range: below the min is the
 * first option, above the limit the last, and between them its own option */
static void check_bind(void)
{
	lv_obj_t *bound = part("bound");
	lv_subject_t *count = loader_subject_find(s_page.path, "main.count");

	CHECK(bound && count);
	if (!(bound && count))
		return;
	lv_subject_set_int(count, 2050);
	CHECK_EQ(lv_roller_get_selected(bound), 50);
	CHECK_EQ(value_of(bound), 2050);
	lv_subject_set_int(count, 1990);
	CHECK_EQ(lv_roller_get_selected(bound), 0);
	CHECK_EQ(value_of(bound), 2000);
	lv_subject_set_int(count, 3000);
	CHECK_EQ(lv_roller_get_selected(bound), 99);
	CHECK_EQ(value_of(bound), 2099);
	/* The bind tells the app nothing: a change is a finger's or the crown's */
	CHECK_EQ(s_got.n, 0);
}

/* onChange carries the value: the year the Picker shows, negative or padded as the value is,
 * by a touch and by the crown. An options Picker carries the index of its option */
static void check_change(void)
{
	lv_obj_t *year = part("year"), *negative = part("negative"), *opt = part("opt");
	lv_obj_t *minute = part("minute");

	CHECK(year && negative && opt && minute);
	if (!(year && negative && opt && minute))
		return;
	CHECK_EQ(changed(year, 27), 1);
	check_got(0, "year", "2027");
	CHECK_EQ(changed(negative, 0), 1);
	check_got(1, "negative", "-9999");
	CHECK_EQ(changed(opt, 2), 1);
	check_got(2, "opt", "2");
	/* The value is the option's, wherever the roller's repeated pages show it: an index
	 * past the options is one of them, modulo sixty */
	CHECK_EQ(changed(minute, 13), 1);
	check_got(3, "minute", "13");
	CHECK_EQ(value_of(minute), 13);
	CHECK_EQ(changed(minute, 72), 1);
	check_got(4, "minute", "12");
	CHECK_EQ(value_of(minute), 12);
	CHECK_EQ(lv_roller_get_selected(minute), 12);
	CHECK_EQ(changed(minute, 120), 1);
	check_got(5, "minute", "0");
	CHECK_EQ(lv_roller_get_selected(minute), 0);

	/* The crown turns the year Picker, the page's one target: one event an option, with
	 * its value */
	CHECK(gui_crown_active(s_obj) == year);
	CHECK(gui_crown_turn(s_obj, 1, 4));
	settle();
	dc_exec_run(s_ex);
	CHECK_EQ(s_got.n, 7);
	check_got(6, "year", "2028");
	CHECK_EQ(value_of(year), 2028);
	CHECK(gui_crown_turn(s_obj, -1, -4));
	settle();
	dc_exec_run(s_ex);
	CHECK_EQ(s_got.n, 8);
	check_got(7, "year", "2027");
}

/* A maxBind subject lowers the limit: the options are made again to it, what the Picker shows
 * stays when the limit allows it and is the limit otherwise, and the app is told nothing,
 * neither by the loader nor by the roller. A bind value within the limit selects it */
static void check_limit(void)
{
	lv_obj_t *day = part("day");
	lv_subject_t *most = loader_subject_find(s_page.path, "edit.max_day");
	lv_subject_t *value = loader_subject_find(s_page.path, "edit.day");
	unsigned int changes = 0, told = s_got.n;
	lv_event_dsc_t *counter;

	CHECK(day && most && value);
	if (!(day && most && value))
		return;
	counter = lv_obj_add_event_cb(day, count_change, LV_EVENT_VALUE_CHANGED, &changes);
	CHECK(counter != NULL);

	/* Built while the subject still held 0, below the min: one option, the min */
	CHECK_EQ(lv_roller_get_option_count(day), 1);
	CHECK_EQ(value_of(day), 1);
	/* The app sets its model once the page is up: thirty-one days, the last of them shown */
	lv_subject_set_int(most, 31);
	CHECK_EQ(lv_roller_get_option_count(day), 31);
	lv_subject_set_int(value, 31);
	CHECK_EQ(value_of(day), 31);
	CHECK_EQ(lv_roller_get_selected(day), 30);

	/* Down to 28: what was shown, 31, is past the limit, so the limit is shown */
	lv_subject_set_int(most, 28);
	CHECK_EQ(lv_roller_get_option_count(day), 28);
	CHECK_EQ(value_of(day), 28);
	CHECK_EQ(lv_roller_get_selected(day), 27);
	CHECK(strstr(lv_roller_get_options(day), "\n29") == NULL);
	/* Down to 30: 28 is within it, and stays shown */
	lv_subject_set_int(most, 30);
	CHECK_EQ(lv_roller_get_option_count(day), 30);
	CHECK_EQ(value_of(day), 28);
	CHECK_EQ(lv_roller_get_selected(day), 27);
	/* Past the max: the max */
	lv_subject_set_int(most, 40);
	CHECK_EQ(lv_roller_get_option_count(day), 31);
	CHECK_EQ(value_of(day), 28);
	/* Below the min: one option, the min, shown */
	lv_subject_set_int(most, 0);
	CHECK_EQ(lv_roller_get_option_count(day), 1);
	CHECK_STR(lv_roller_get_options(day), "01");
	CHECK_EQ(value_of(day), 1);
	CHECK_EQ(lv_roller_get_selected(day), 0);
	/* A bind value the limit does not reach is the limit; one it reaches is its own option */
	lv_subject_set_int(most, 28);
	CHECK_EQ(lv_roller_get_option_count(day), 28);
	lv_subject_set_int(value, 29);
	CHECK_EQ(value_of(day), 28);
	CHECK_EQ(lv_roller_get_selected(day), 27);
	lv_subject_set_int(value, 5);
	CHECK_EQ(value_of(day), 5);
	CHECK_EQ(lv_roller_get_selected(day), 4);
	lv_subject_set_int(value, -3);
	CHECK_EQ(value_of(day), 1);
	/* The limit comes back past what was shown: nothing moves until a value asks */
	lv_subject_set_int(most, 31);
	CHECK_EQ(lv_roller_get_option_count(day), 31);
	CHECK_EQ(value_of(day), 1);
	lv_subject_set_int(value, 31);
	CHECK_EQ(value_of(day), 31);
	/* None of it told the app, and the roller sent nothing of its own */
	CHECK_EQ(changes, 0);
	CHECK_EQ(s_got.n, told);
	lv_obj_remove_event_dsc(day, counter);
}

/* The faces' lookups, counted */
static bool (*s_lookup)(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
			uint32_t next);
static unsigned int s_lookups;

static bool count_lookup(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
			 uint32_t next)
{
	s_lookups++;
	return s_lookup(font, dsc, letter, next);
}

/*
 * What a turning Picker costs is the options it shows, not all it has. A wrapping one of 60 has
 * 180 lines in its roller, and LVGL's own measured them all: 990 lookups for the move and 337
 * to draw this one line, and a page's Picker of five lines took longer to draw than a frame lasts
 */
static void check_cost(void)
{
	lv_obj_t *minute = part("minute");
	lv_font_t *font;
	unsigned int turn, frame;

	CHECK(minute != NULL);
	if (!minute)
		return;
	font = (lv_font_t *)lv_obj_get_style_text_font(minute, LV_PART_MAIN);
	CHECK(lv_obj_get_style_text_font(minute, LV_PART_SELECTED) == font);
	lv_refr_now(NULL);
	s_lookup = font->get_glyph_dsc;
	font->get_glyph_dsc = count_lookup;
	s_lookups = 0;
	lv_roller_set_selected(minute, 30, LV_ANIM_OFF);
	lv_obj_update_layout(minute);
	turn = s_lookups;
	lv_refr_now(NULL);
	frame = s_lookups - turn;
	font->get_glyph_dsc = s_lookup;
	printf("  picker: %u lookups to turn, %u to draw\n", turn, frame);
	CHECK_EQ(turn, 0);
	CHECK(frame > 0);
	CHECK(frame < 60);
}

void test_picker(void)
{
	dc_exec_t ex = dc_exec_create(kick, NULL);
	dc_sub_t sub = dc_subscribe(&tapp_ui, ex, on_event, NULL);
	uint16_t rest = lv_anim_count_running();

	s_ex = ex;
	CHECK(ex && sub);
	if (!ex || !sub)
		return;
	CHECK_EQ(show("picker_range"), 0);
	if (!s_obj)
		goto done;
	s_got.n = 0;
	check_options();
	check_bind();
	check_change();
	check_limit();
	check_cost();
	CHECK_EQ(lv_anim_count_running(), rest);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 1);

	/* A maxBind the page has no subject for fails the page, as a bind does; so does one that
	 * is not an int */
	CHECK(show("picker_range_no_max") != 0);
	CHECK(s_obj == NULL);
	CHECK(show("picker_range_str_max") != 0);
	CHECK(s_obj == NULL);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
done:
	gui_page_delete(s_obj, &s_page);
	s_obj = NULL;
	gui_preload_release(&s_page);
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
	dc_unsubscribe(sub);
	CHECK_EQ(dc_exec_delete(ex), DC_OK);
}
