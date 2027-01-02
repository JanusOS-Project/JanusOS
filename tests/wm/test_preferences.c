// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the pages of Settings that change a field of a setting (wm/settings/change.c), a time
 * of the day (daytime.c) and Do Not Disturb (quiet.c), on the runner. The test is the services
 * they talk to: it publishes the settings, quiet/now and the choices, takes the change a finger's
 * tap asks for, and answers in time, too late or not at all.
 *
 * A switch moves with the tap and goes back if the change is refused; a mark in a list waits for
 * the service. A time of the day is the setting's until a Picker is turned, and one that the
 * other end of its period has already is said to be so and never sent. Do Not Disturb says until
 * when it is on, or would be, as the service has it, in either language and with either clock.
 */
#include "harness.h"
#include "panel.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "runtime/abi.h"
#include "settings/settings.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

#include <string.h>

/* What a service has to reply within, with the time a turn of the gui takes */
#define REPLY_MS 2100
#define FAILED	 "Couldn't change setting"

/* ------------------------------------------------------------------ the services */

static dc_exec_t s_ex;

/* The runner runs the test's executor itself */
static void kick(void *user)
{
	(void)user;
}

/* The settings with a page, and the command that changes each */
static const struct setting {
	const struct dc_topic *state, *set;
} settings[] = {
	{ &dc_settings_display, &dc_settings_display_set },
	{ &dc_settings_haptics, &dc_settings_haptics_set },
	{ &dc_settings_quiet, &dc_settings_quiet_set },
	{ &dc_settings_sit, &dc_settings_sit_set },
	{ &dc_settings_heart, &dc_settings_heart_set },
};

/* Room for any of them */
#define STATE_MAX 32

/* The changes that came, and the last one, not replied to yet */
static struct {
	unsigned int count;
	const struct setting *of;
	dc_call_t call;
	uint32_t mask;
	uint32_t v[STATE_MAX / 4];
} s_ask;

static void on_change(dc_call_t call, const void *args, void *user)
{
	const struct setting *of = user;

	s_ask.count++;
	s_ask.of = of;
	s_ask.call = call;
	memcpy(&s_ask.mask, args, sizeof(s_ask.mask));
	memcpy(s_ask.v, (const uint8_t *)args + sizeof(s_ask.mask), of->state->size);
}

/* Do Not Disturb's service: what it was asked for, and the choices it has */
static struct {
	unsigned int count;
	dc_call_t call;
	uint8_t choice;
} s_quiet;
static struct dc_quiet_choices s_choices;

static void on_quiet_set(dc_call_t call, const void *args, void *user)
{
	const struct dc_quiet_set *set = args;

	(void)user;
	s_quiet.count++;
	s_quiet.call = call;
	s_quiet.choice = set->choice;
}

static int on_choices(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	(void)key;
	(void)size;
	(void)user;
	memcpy(buf, &s_choices, sizeof(s_choices));
	*len = sizeof(s_choices);
	return DC_OK;
}

/* One field of a setting is something else, as a phone's change makes it */
static void becomes(const struct dc_topic *state, const char *field, int64_t value)
{
	uint32_t v[STATE_MAX / 4] = { 0 };

	(void)dc_read(state, v, state->size);
	CHECK_EQ(dc_field_set_int(dc_field_find(state, field), v, value), DC_OK);
	CHECK_EQ(dc_publish(state, v, state->size), DC_OK);
	run_for(50);
}

/* What came of a tap: one change, of that field and no other, or nothing (NULL) */
static void asked(unsigned int before, const struct dc_topic *state, const char *field,
		  int64_t value, unsigned int line)
{
	const struct dc_field *f = state != NULL ? dc_field_find(state, field) : NULL;
	int64_t is = -1;

	run_for(10);
	dc_exec_run(s_ex);
	if (f != NULL)
		(void)dc_field_get_int(f, s_ask.v, &is);
	if (s_ask.count - before != (state != NULL) ||
	    (state != NULL && (s_ask.of->state != state || is != value ||
			       s_ask.mask != 1u << (f - state->fields)))) {
		printf("  FAIL %s:%u: %u changes, the last of %s, mask %x, to %d\n", __FILE__, line,
		       s_ask.count - before, s_ask.of ? s_ask.of->state->name : "nothing",
		       (unsigned int)s_ask.mask, (int)is);
		test_failures++;
	}
}

/* The reply to the last change, which the service has made, or not */
static void reply(int status)
{
	const struct dc_topic *state = s_ask.of->state;
	uint32_t v[STATE_MAX / 4] = { 0 };
	int64_t value;

	if (status == DC_OK) {
		(void)dc_read(state, v, state->size);
		for (size_t i = 0; i < state->nfields; i++) {
			if (!(s_ask.mask & 1u << i))
				continue;
			(void)dc_field_get_int(&state->fields[i], s_ask.v, &value);
			(void)dc_field_set_int(&state->fields[i], v, value);
		}
		CHECK_EQ(dc_publish(state, v, state->size), DC_OK);
	}
	CHECK_EQ(dc_reply(s_ask.call, status, NULL), DC_OK);
	run_for(50);
}

/* ------------------------------------------------------------------ the pages */

/* The control of that name, brought into view if it is in a list */
static lv_obj_t *reach(lv_obj_t *page, const char *name)
{
	lv_obj_t *obj = part(page, name);

	if (obj != NULL) {
		lv_obj_update_layout(page);
		lv_obj_scroll_to_view(obj, LV_ANIM_OFF);
		run_for(20);
	}
	return obj;
}

static void touch(lv_obj_t *page, const char *name)
{
	if (reach(page, name) != NULL)
		tap(page, name);
}

/* The page a row opens over the one it is on, at rest; NULL if it did not */
static lv_obj_t *over(lv_obj_t *from, const char *row, unsigned int line)
{
	size_t depth = pm_depth();

	if (from == NULL)
		return NULL;
	touch(from, row);
	for (int i = 0; i < 200 && pm_open_pending(); i++)
		run_for(5);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	if (pm_depth() != depth + 1) {
		printf("  FAIL %s:%u: %s opens nothing\n", __FILE__, line, row);
		test_failures++;
		return NULL;
	}
	return pm_settle();
}

/* So many pages are open once a slide is over */
static void slid(size_t depth, unsigned int line)
{
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	if (pm_depth() != depth) {
		printf("  FAIL %s:%u: %u pages open\n", __FILE__, line, (unsigned int)pm_depth());
		test_failures++;
	}
}

static void back(lv_obj_t *page)
{
	size_t depth = pm_depth();

	if (page == NULL)
		return;
	tap(page, "back");
	slid(depth - 1, __LINE__);
}

static void is_on(lv_obj_t *page, const char *name, bool on, unsigned int line)
{
	lv_obj_t *sw = part(page, name);

	if (sw != NULL && lv_obj_has_state(sw, LV_STATE_CHECKED) != on) {
		printf("  FAIL %s:%u: %s is %s\n", __FILE__, line, name, on ? "off" : "on");
		test_failures++;
	}
}

static void is_there(lv_obj_t *page, const char *name, bool there, unsigned int line)
{
	lv_obj_t *obj = part(page, name);

	if (obj != NULL && lv_obj_is_hidden(obj) == there) {
		printf("  FAIL %s:%u: %s is %sthere\n", __FILE__, line, name, there ? "not " : "");
		test_failures++;
	}
}

/* Every text below obj can be read: it is not nearly of the color it is on */
static void readable(lv_obj_t *obj, unsigned int line)
{
	lv_obj_t *on = obj;
	int text, ground;

	for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++)
		readable(lv_obj_get_child(obj, (int32_t)i), line);
	if (!lv_obj_check_type(obj, &lv_label_class) || !lv_label_get_text(obj)[0] ||
	    lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN) == LV_OPA_TRANSP)
		return;
	while (on != NULL && lv_obj_get_style_bg_opa(on, LV_PART_MAIN) != LV_OPA_COVER)
		on = lv_obj_get_parent(on);
	text = lv_color_luminance(lv_obj_get_style_text_color(obj, LV_PART_MAIN));
	ground = on ? lv_color_luminance(lv_obj_get_style_bg_color(on, LV_PART_MAIN)) : 0;
	if (LV_ABS(text - ground) < 60) {
		printf("  FAIL %s:%u: a text of %d on %d, in %s\n", __FILE__, line, text, ground,
		       lv_obj_get_name(lv_obj_get_parent(obj)) ?: "a part without a name");
		test_failures++;
	}
}

/* What is in a row is in it whole, and side by side; and what is in that */
static void apart_row(lv_obj_t *row, unsigned int line)
{
	const bool across = row != NULL &&
			    lv_obj_get_style_flex_flow(row, LV_PART_MAIN) == LV_FLEX_FLOW_ROW;
	lv_area_t a, b;

	if (row == NULL)
		return;
	lv_obj_update_layout(row);
	lv_obj_get_coords(row, &a);
	for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
		lv_obj_get_coords(lv_obj_get_child(row, (int32_t)i), &b);
		if (b.x1 < a.x1 || b.x2 > a.x2 || b.y1 < a.y1 || b.y2 > a.y2) {
			printf("  FAIL %s:%u: part %u of %s is outside, %d,%d to %d,%d\n", __FILE__,
			       line, (unsigned int)i, lv_obj_get_name(row) ?: "a row", (int)b.x1,
			       (int)b.y1, (int)b.x2, (int)b.y2);
			test_failures++;
		}
		/* What comes after it begins where it ends */
		if (across)
			a.x1 = b.x2 + 1;
		apart_row(lv_obj_get_child(row, (int32_t)i), line);
	}
}

/* Nothing on the page runs into anything else: the title and the clock, and what is side by side
 * in a row; every row is inside the page; and all of it can be read */
static void apart(lv_obj_t *page, unsigned int line)
{
	lv_obj_t *list, *title = part(page, "title"), *clock = part(page, "clock");
	lv_area_t a, b, host;

	if (title == NULL || clock == NULL)
		return;
	lv_obj_update_layout(page);
	lv_obj_get_coords(page, &host);
	lv_obj_get_coords(title, &a);
	lv_obj_get_coords(clock, &b);
	readable(page, line);
	if (a.x2 + 12 > b.x1) {
		printf("  FAIL %s:%u: the title ends at %d, the clock begins at %d\n", __FILE__,
		       line, (int)a.x2, (int)b.x1);
		test_failures++;
	}
	list = lv_obj_find_by_name(page, "list");
	for (uint32_t i = 0; list != NULL && i < lv_obj_get_child_count(list); i++) {
		lv_obj_t *row = lv_obj_get_child(list, (int32_t)i);

		if (lv_obj_is_hidden(row))
			continue;
		lv_obj_get_coords(row, &a);
		CHECK(a.x1 >= host.x1 + 22 && a.x2 <= host.x2 - 22);
		apart_row(row, line);
	}
}

static void locale_is(const char *language, bool hour12)
{
	struct dc_settings_locale now = { .hour12 = hour12 };

	strncpy(now.language, language, sizeof(now.language) - 1);
	CHECK_EQ(dc_publish(&dc_settings_locale, &now, sizeof(now)), DC_OK);
	run_for(50);
}

/* The page in each language with each clock, and in English with the 24-hour one again */
static void in_all(lv_obj_t *page, unsigned int line)
{
	if (page == NULL)
		return;
	for (int i = 0; i < 4; i++) {
		locale_is(i & 1 ? "zh" : "en", i & 2);
		apart(page, line);
	}
	locale_is("en", false);
	apart(page, line);
}

/* The clock's next minute */
static void clock_at(int hour, int minute)
{
	const struct dc_time_clock now = { .year = 2026,
					   .month = 3,
					   .day = 10,
					   .weekday = 2,
					   .hour = (uint8_t)hour,
					   .minute = (uint8_t)minute };

	CHECK_EQ(dc_publish(&dc_time_clock, &now, sizeof(now)), DC_OK);
	run_for(50);
}

/* ------------------------------------------------------------------ switches */

/* The page with a switch open: every way a change can go */
static void switches(lv_obj_t *page, const char *row, const char *name,
		     const struct dc_topic *state, const char *field)
{
	const struct apps_system *controller = settings_desc.system;
	unsigned int n = s_ask.count;
	dc_call_t first;

	if (page == NULL)
		return;
	becomes(state, field, 0);
	is_on(page, name, false, __LINE__);
	becomes(state, field, 1);
	is_on(page, name, true, __LINE__);

	/* With the tap, before the service has heard of it */
	touch(page, row);
	run_for(10);
	is_on(page, name, false, __LINE__);
	asked(n, state, field, 0, __LINE__);
	reply(DC_OK);
	is_on(page, name, false, __LINE__);
	noticed(NULL, __LINE__);

	/* Refused */
	n = s_ask.count;
	test_log_watch("not changed");
	touch(page, row);
	asked(n, state, field, 1, __LINE__);
	is_on(page, name, true, __LINE__);
	reply(DC_EINVAL);
	is_on(page, name, false, __LINE__);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 1);

	/* No reply in time, and one that comes after all, which the switch follows */
	n = s_ask.count;
	touch(page, row);
	asked(n, state, field, 1, __LINE__);
	run_for(REPLY_MS / 2);
	is_on(page, name, true, __LINE__);
	run_for(REPLY_MS / 2);
	is_on(page, name, false, __LINE__);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 2);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	is_on(page, name, true, __LINE__);

	/* Tapped twice: the newest counts, and the reply to the first is nobody's */
	n = s_ask.count;
	touch(page, row);
	asked(n, state, field, 0, __LINE__);
	first = s_ask.call;
	touch(page, row);
	asked(n + 1, state, field, 1, __LINE__);
	is_on(page, name, true, __LINE__);
	CHECK_EQ(dc_reply(first, DC_EINVAL, NULL), DC_OK);
	run_for(50);
	noticed(NULL, __LINE__);
	is_on(page, name, true, __LINE__);
	reply(DC_OK);

	/* Settings leaves before the reply: nothing is said of it, and the switch is right again
	 * when it is back */
	n = s_ask.count;
	touch(page, row);
	asked(n, state, field, 0, __LINE__);
	controller->leave();
	reply(DC_EINVAL);
	noticed(NULL, __LINE__);
	CHECK_EQ(controller->enter(), 0);
	run_for(50);
	is_on(page, name, true, __LINE__);
	CHECK_EQ(test_log_hits, 2);
	test_log_watch(NULL);
}

/* ------------------------------------------------------------------ choices from a list */

/* The rows of a list, the one with that value marked, or none */
static void marked(lv_obj_t *page, const int *values, size_t n, int value, unsigned int line)
{
	lv_obj_t *row, *mark;
	char name[8];

	for (size_t i = 0; i < n; i++) {
		lv_snprintf(name, sizeof(name), "c%d", values[i]);
		row = part(page, name);
		if (row == NULL || lv_obj_get_child_count(row) != 2)
			return;
		mark = lv_obj_get_child(row, 1);
		if ((lv_obj_get_style_opa_recursive(mark, LV_PART_MAIN) != LV_OPA_TRANSP) !=
		    (values[i] == value)) {
			printf("  FAIL %s:%u: %s is %smarked\n", __FILE__, line, name,
			       values[i] == value ? "not " : "");
			test_failures++;
		}
	}
}

static void choices(lv_obj_t *page, const int *values, size_t n, const struct dc_topic *state,
		    const char *field)
{
	unsigned int before;
	char name[8];

	if (page == NULL)
		return;
	in_all(page, __LINE__);
	becomes(state, field, values[1]);
	marked(page, values, n, values[1], __LINE__);
	/* One that is none of them, from a phone */
	becomes(state, field, 77);
	marked(page, values, n, 0, __LINE__);
	/* Each, the mark once the service has it */
	for (size_t i = 0; i < n; i++) {
		int now = i > 0 ? values[i - 1] : 0;

		before = s_ask.count;
		lv_snprintf(name, sizeof(name), "c%d", values[i]);
		touch(page, name);
		asked(before, state, field, values[i], __LINE__);
		marked(page, values, n, now, __LINE__);
		reply(DC_OK);
		marked(page, values, n, values[i], __LINE__);
	}
	/* The marked one again */
	before = s_ask.count;
	touch(page, name);
	asked(before, NULL, NULL, 0, __LINE__);
	/* Another one twice, which is one change, refused */
	lv_snprintf(name, sizeof(name), "c%d", values[0]);
	touch(page, name);
	asked(before, state, field, values[0], __LINE__);
	touch(page, name);
	asked(before + 1, NULL, NULL, 0, __LINE__);
	test_log_watch("not changed");
	reply(DC_EINVAL);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	marked(page, values, n, values[n - 1], __LINE__);
}

/* What a Picker or a Slider publishes, without it */
static void say(const char *callback, const char *data)
{
	struct rtm_event ev = { 0 };

	strncpy(ev.callback, callback, sizeof(ev.callback) - 1);
	strncpy(ev.user_data, data, sizeof(ev.user_data) - 1);
	CHECK_EQ(dc_publish(settings_desc.events, &ev, sizeof(ev)), DC_OK);
	run_for(20);
}

/* The time-out as the row that opens the choices has it: any there can be, in both languages */
static void timeouts(lv_obj_t *page)
{
	static const struct {
		int seconds;
		const char *en, *zh;
	} says[] = {
		{ 15, "15 s", "15 秒" },   { 90, "90 s", "90 秒" },  { 300, "5 min", "5 分钟" },
		{ 3600, "1 h", "1 小时" }, { 0, "Default", "默认" },
	};

	if (page == NULL)
		return;
	for (size_t i = 0; i < DC_ARRAY_SIZE(says); i++) {
		becomes(&dc_settings_display, "timeout_s", says[i].seconds);
		shows(page, "timeout_value", says[i].en, __LINE__);
		apart_row(part(page, "timeout"), __LINE__);
		locale_is("zh", false);
		shows(page, "timeout_value", says[i].zh, __LINE__);
		apart_row(part(page, "timeout"), __LINE__);
		locale_is("en", false);
	}
}

/* The bar follows the setting, the crown moves it by 5 a detent and a finger px by px: the last
 * value is asked for, and one the setting has is not */
static void brightness(lv_obj_t *page)
{
	const struct wm_input turn = { .kind = WM_INPUT_CROWN_TURN, .steps = 2, .phases = 8 };
	const size_t depth = pm_depth();
	lv_obj_t *bar = part(page, "level");
	int64_t value = 0;
	unsigned int n;
	lv_area_t at;

	if (bar == NULL)
		return;
	becomes(&dc_settings_display, "brightness", 45);
	shows(page, "brightness_value", "45%", __LINE__);
	CHECK(wm_input(&turn));
	n = s_ask.count;
	run_for(600);
	dc_exec_run(s_ex);
	CHECK(s_ask.count > n);
	/* It may be told on the way: the last one counts */
	n = s_ask.count - 1;
	asked(n, &dc_settings_display, "brightness", 55, __LINE__);
	reply(DC_OK);
	shows(page, "brightness_value", "55%", __LINE__);
	/* A finger under the bar, on what is only room and farther than a target reaches by itself,
	 * and along it by 60 px of its 228, the first 6 of which move nothing: up by 22 or 23 of
	 * the 95, and the page stays */
	lv_obj_get_content_coords(bar, &at);
	CHECK_EQ(lv_area_get_height(&at), 12);
	n = s_ask.count;
	swipe(at.x1 + 60, at.y2 + 27, 60, 0, 10, 16, false);
	run_for(600);
	dc_exec_run(s_ex);
	CHECK(s_ask.count > n);
	CHECK_EQ(pm_depth(), depth);
	(void)dc_field_get_int(dc_field_find(&dc_settings_display, "brightness"), s_ask.v, &value);
	CHECK(value == 77 || value == 78);
	reply(DC_OK);
	run_for(1100);
	becomes(&dc_settings_display, "brightness", 55);
	n = s_ask.count;
	say("brightness", "55");
	say("brightness", "x");
	say("brightness", "20x");
	say("brightness", "");
	asked(n, NULL, NULL, 0, __LINE__);
	/* Refused: the number has not moved */
	test_log_watch("not changed");
	say("brightness", "20");
	asked(n, &dc_settings_display, "brightness", 20, __LINE__);
	reply(DC_EINVAL);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	shows(page, "brightness_value", "55%", __LINE__);
	run_for(1100);
}

/* After each frame of a turn to both ends the panel has the page as it is, also as the bar goes
 * back to the setting, which stays */
static void brightness_drawn(lv_obj_t *page)
{
	const struct wm_input up = { .kind = WM_INPUT_CROWN_TURN, .steps = 1, .phases = 4 };
	const struct wm_input down = { .kind = WM_INPUT_CROWN_TURN, .steps = -2, .phases = -8 };
	unsigned int n = s_ask.count;

	if (part(page, "level") == NULL || !panel_start(2))
		return;
	for (int i = 0; i < 480; i++) {
		if (i < 200 && i % 10 == 0)
			CHECK(wm_input(i < 100 ? &up : &down));
		run_for(5);
		dc_exec_run(s_ex);
		if (s_ask.count != n)
			CHECK_EQ(dc_reply(s_ask.call, DC_OK, NULL), DC_OK);
		n = s_ask.count;
		panel_look(__FILE__, __LINE__);
	}
	panel_stop("the brightness in Settings", 25);
	shows(page, "brightness_value", "55%", __LINE__);
}

/* ------------------------------------------------------------------ a time of the day */

/* The Pickers of the page, and which of its two lines is over them */
static void holds(lv_obj_t *page, int minute, bool same, unsigned int line)
{
	lv_obj_t *hour = part(page, "hour"), *min = part(page, "minute");

	if (hour == NULL || min == NULL)
		return;
	if ((int)lv_roller_get_selected(hour) != minute / 60 ||
	    (int)lv_roller_get_selected(min) != minute % 60) {
		printf("  FAIL %s:%u: %d:%d on the page\n", __FILE__, line,
		       (int)lv_roller_get_selected(hour), (int)lv_roller_get_selected(min));
		test_failures++;
	}
	is_there(page, "same", same, line);
	is_there(page, "hint", !same, line);
}

/* One end of a period: the page its row opens, and every way out of it */
static void daytime(lv_obj_t *list, const char *row, const char *value, const char *title,
		    const struct dc_topic *state, const char *field, const char *other)
{
	const struct wm_input detent = { .kind = WM_INPUT_CROWN_TURN, .steps = 1, .phases = 6 };
	size_t depth = pm_depth();
	unsigned int n;
	lv_obj_t *page;
	char name[16];

	lv_snprintf(name, sizeof(name), "%s_value", value);
	becomes(state, field, 8 * 60 + 5);
	becomes(state, other, 18 * 60);
	shows(list, name, "8:05", __LINE__);
	page = over(list, row, __LINE__);
	if (page == NULL)
		return;
	shows(page, "title", title, __LINE__);
	in_all(page, __LINE__);
	holds(page, 8 * 60 + 5, false, __LINE__);
	/* The phone moves it while nobody has touched it; the other end is none of this page's */
	becomes(state, field, 9 * 60 + 10);
	holds(page, 9 * 60 + 10, false, __LINE__);
	becomes(state, other, 17 * 60);
	holds(page, 9 * 60 + 10, false, __LINE__);
	/* As it is: Set closes the page and asks for nothing */
	n = s_ask.count;
	touch(page, "set");
	slid(depth, __LINE__);
	asked(n, NULL, NULL, 0, __LINE__);

	/* The crown turns the hour at first. The edit is the user's from here on */
	page = over(list, row, __LINE__);
	if (page == NULL)
		return;
	CHECK(wm_input(&detent));
	run_for(1100);
	holds(page, 10 * 60 + 10, false, __LINE__);
	say("daytimeMinute", "45");
	becomes(state, field, 11 * 60);
	holds(page, 10 * 60 + 45, false, __LINE__);
	/* No numbers, and none a time has */
	say("daytimeHour", "24");
	say("daytimeHour", "-1");
	say("daytimeMinute", "60");
	say("daytimeMinute", "x");
	say("daytimeMinute", "5x");
	say("daytimeMinute", "");
	holds(page, 10 * 60 + 45, false, __LINE__);

	/* The other end's time: said on the page, and nothing is sent, until it is another one */
	becomes(state, other, 10 * 60 + 45);
	n = s_ask.count;
	touch(page, "set");
	asked(n, NULL, NULL, 0, __LINE__);
	holds(page, 10 * 60 + 45, true, __LINE__);
	in_all(page, __LINE__);
	CHECK_EQ(pm_depth(), depth + 1);
	say("daytimeMinute", "46");
	holds(page, 10 * 60 + 46, false, __LINE__);

	/* Refused: the page stays as it is, to be set again; one change at a time */
	test_log_watch("not set");
	touch(page, "set");
	touch(page, "set");
	asked(n, state, field, 10 * 60 + 46, __LINE__);
	reply(DC_ENODATA);
	noticed(FAILED, __LINE__);
	holds(page, 10 * 60 + 46, false, __LINE__);
	/* The phone has moved the other end there just before the service had it: said on the page
	 * alone */
	n = s_ask.count;
	touch(page, "set");
	asked(n, state, field, 10 * 60 + 46, __LINE__);
	becomes(state, other, 10 * 60 + 46);
	reply(DC_EINVAL);
	noticed(NULL, __LINE__);
	holds(page, 10 * 60 + 46, true, __LINE__);
	becomes(state, other, 18 * 60);
	say("daytimeHour", "7");
	/* No reply in time */
	n = s_ask.count;
	touch(page, "set");
	asked(n, state, field, 7 * 60 + 46, __LINE__);
	run_for(REPLY_MS);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 3);
	test_log_watch(NULL);
	CHECK_EQ(pm_depth(), depth + 1);
	holds(page, 7 * 60 + 46, false, __LINE__);
	CHECK_EQ(dc_reply(s_ask.call, DC_EINVAL, NULL), DC_OK);

	/* Made: the page closes, and its row has the new time */
	n = s_ask.count;
	touch(page, "set");
	asked(n, state, field, 7 * 60 + 46, __LINE__);
	CHECK_EQ(pm_depth(), depth + 1);
	reply(DC_OK);
	slid(depth, __LINE__);
	shows(list, name, "7:46", __LINE__);
	noticed(NULL, __LINE__);

	/* Dropped with the page, which opens with the setting's again; a Picker's last word that
	 * comes after the page has gone is nobody's */
	page = over(list, row, __LINE__);
	say("daytimeHour", "3");
	holds(page, 3 * 60 + 46, false, __LINE__);
	touch(page, "cancel");
	slid(depth, __LINE__);
	n = s_ask.count;
	say("daytimeHour", "4");
	say("daytimeSet", "");
	asked(n, NULL, NULL, 0, __LINE__);
	page = over(list, row, __LINE__);
	holds(page, 7 * 60 + 46, false, __LINE__);
	/* Closed while a change waits: it is made all the same, and closes no other page */
	say("daytimeHour", "6");
	touch(page, "set");
	asked(n, state, field, 6 * 60 + 46, __LINE__);
	back(page);
	reply(DC_OK);
	slid(depth, __LINE__);
	shows(list, name, "6:46", __LINE__);
	noticed(NULL, __LINE__);
}

/* Both ends of the period on a page */
static void period(lv_obj_t *list, const struct dc_topic *state)
{
	if (list == NULL)
		return;
	daytime(list, "from", "from", "From", state, "from_min", "to_min");
	daytime(list, "to", "to", "To", state, "to_min", "from_min");
	/* Over midnight, and with the 12-hour clock */
	becomes(state, "from_min", 22 * 60);
	becomes(state, "to_min", 7 * 60);
	locale_is("en", true);
	shows(list, "from_value", "10:00 PM", __LINE__);
	shows(list, "to_value", "7:00 AM", __LINE__);
	locale_is("zh", true);
	shows(list, "from_value", "下午10:00", __LINE__);
	locale_is("en", false);
	shows(list, "from_value", "22:00", __LINE__);
	in_all(list, __LINE__);
}

/* ------------------------------------------------------------------ Do Not Disturb */

static void quiet_is(uint8_t look, uint8_t day, uint16_t minute)
{
	const struct dc_quiet_now now = {
		.on = look == DC_QUIET_ON, .look = look, .day = day, .minute = minute
	};

	CHECK_EQ(dc_publish(&dc_quiet_now, &now, sizeof(now)), DC_OK);
	run_for(50);
}

static void quiet_asked(unsigned int before, int choice, unsigned int line)
{
	run_for(10);
	dc_exec_run(s_ex);
	if (s_quiet.count - before != (choice >= 0) || (choice >= 0 && s_quiet.choice != choice)) {
		printf("  FAIL %s:%u: %u asked for, the last %u\n", __FILE__, line,
		       s_quiet.count - before, s_quiet.choice);
		test_failures++;
	}
}

static void quiet_reply(int status)
{
	CHECK_EQ(dc_reply(s_quiet.call, status, NULL), DC_OK);
	run_for(50);
}

/* The ways there are without a period, or without a clock, at 21:30 */
static void plain_choices(bool clock)
{
	s_choices = (struct dc_quiet_choices){
		.count = 3,
		.list = { { .choice = DC_QUIET_SET_HOUR,
			    .can = 1,
			    .end = { .day = clock ? DC_QUIET_TODAY : DC_QUIET_NEVER,
				     .minute = clock ? 22 * 60 + 30 : 0 } },
			  { .choice = DC_QUIET_SET_MORNING,
			    .can = clock,
			    .end = { .day = clock ? DC_QUIET_TOMORROW : DC_QUIET_NEVER,
				     .minute = clock ? 9 * 60 : 0 } },
			  { .choice = DC_QUIET_SET_ON, .can = 1, .end.day = DC_QUIET_NEVER } }
	};
}

static void period_choices(void)
{
	s_choices = (struct dc_quiet_choices){
		.count = 2,
		.list = { { .choice = DC_QUIET_SET_HOUR,
			    .can = 1,
			    .end = { .day = DC_QUIET_TOMORROW, .minute = 7 * 60 } },
			  { .choice = DC_QUIET_SET_PERIOD,
			    .can = 1,
			    .end = { .day = DC_QUIET_TOMORROW, .minute = 7 * 60 } } }
	};
}

/* The first row of the page: the one that turns it off, or the one that opens the ways to turn it
 * on, and what is under its name */
static void quiet_row(lv_obj_t *page, bool on, const char *text, unsigned int line)
{
	is_there(page, "now_on", on, line);
	is_there(page, "now_off", !on, line);
	is_on(page, on ? "now_on_switch" : "now_off_switch", on, line);
	shows(page, on ? "now_on_state" : "now_off_state", text, line);
}

/* The line under the name has so many lines at most, and the row the height of what is in it: 84 px
 * with one, as the other rows have */
static void quiet_lines(lv_obj_t *page, bool on, int32_t most, unsigned int line)
{
	lv_obj_t *row = part(page, on ? "now_on" : "now_off");
	lv_obj_t *state = part(page, on ? "now_on_state" : "now_off_state");
	int32_t high, lines;

	if (row == NULL || state == NULL)
		return;
	lv_obj_update_layout(page);
	high = lv_font_get_line_height(lv_obj_get_style_text_font(state, 0));
	lines = lv_obj_get_height(state) / high;
	if (lines < 1 || lines > most ||
	    LV_ABS(lv_obj_get_height(row) - 84 - (lines - 1) * high) > 2) {
		printf("  FAIL %s:%u: %d lines in a row of %d px\n", __FILE__, line, (int)lines,
		       (int)lv_obj_get_height(row));
		test_failures++;
	}
}

/* What the row says of each look and day, in both languages, and that it follows the clock */
static void quiet_words(lv_obj_t *page)
{
	static const struct {
		uint8_t look, day;
		uint16_t minute;
		const char *en, *en12, *zh, *zh12;
	} says[] = {
		{ DC_QUIET_OFF, DC_QUIET_NEVER, 0, "Off", "Off", "未开启", "未开启" },
		{ DC_QUIET_LATER, DC_QUIET_TODAY, 1320, "Turns on at 22:00", "Turns on at 10:00 PM",
		  "22:00 开启", "下午10:00 开启" },
		{ DC_QUIET_LATER, DC_QUIET_TOMORROW, 1320, "Turns on tomorrow at 22:00",
		  "Turns on tomorrow at 10:00 PM", "明天 22:00 开启", "明天下午10:00 开启" },
		{ DC_QUIET_ON, DC_QUIET_NEVER, 0, "Until you turn it off", "Until you turn it off",
		  "直到你关闭", "直到你关闭" },
		{ DC_QUIET_ON, DC_QUIET_TODAY, 420, "Until 7:00 today", "Until 7:00 AM today",
		  "到今天 7:00", "到今天上午7:00" },
		{ DC_QUIET_ON, DC_QUIET_TODAY, 1350, "Until 22:30", "Until 10:30 PM", "到 22:30",
		  "到下午10:30" },
		{ DC_QUIET_ON, DC_QUIET_TOMORROW, 420, "Until 7:00 tomorrow",
		  "Until 7:00 AM tomorrow", "到明天 7:00", "到明天上午7:00" },
	};

	for (size_t i = 0; i < DC_ARRAY_SIZE(says); i++) {
		const bool on = says[i].look == DC_QUIET_ON;

		quiet_is(says[i].look, says[i].day, says[i].minute);
		quiet_row(page, on, says[i].en, __LINE__);
		locale_is("en", true);
		quiet_row(page, on, says[i].en12, __LINE__);
		apart(page, __LINE__);
		quiet_lines(page, on, 2, __LINE__);
		locale_is("zh", false);
		quiet_row(page, on, says[i].zh, __LINE__);
		apart(page, __LINE__);
		locale_is("zh", true);
		quiet_row(page, on, says[i].zh12, __LINE__);
		apart(page, __LINE__);
		quiet_lines(page, on, 1, __LINE__);
		locale_is("en", false);
	}
}

/* The page with the ways to turn it on */
static void quiet_choices(lv_obj_t *quiet)
{
	static const struct {
		const char *row;
		int choice;
		bool period;
	} ways[] = {
		{ "hour", DC_QUIET_SET_HOUR, false },	 { "morning", DC_QUIET_SET_MORNING, false },
		{ "good", DC_QUIET_SET_ON, false },	 { "hour", DC_QUIET_SET_HOUR, true },
		{ "period", DC_QUIET_SET_PERIOD, true },
	};
	size_t depth = pm_depth();
	unsigned int n;
	dc_call_t first;
	lv_obj_t *page;

	quiet_is(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	plain_choices(true);
	page = over(quiet, "now_off", __LINE__);
	if (page == NULL)
		return;
	is_there(page, "morning", true, __LINE__);
	is_there(page, "good", true, __LINE__);
	is_there(page, "morning_not", false, __LINE__);
	is_there(page, "period", false, __LINE__);
	shows(page, "hour_end", "Until 22:30", __LINE__);
	shows(page, "morning_end", "Until 9:00 tomorrow", __LINE__);
	shows(page, "good_end", "Until you turn it off", __LINE__);
	in_all(page, __LINE__);
	/* A minute later, and in another language */
	s_choices.list[0].end.minute++;
	clock_at(21, 31);
	shows(page, "hour_end", "Until 22:31", __LINE__);
	locale_is("zh", true);
	shows(page, "hour_end", "到下午10:31", __LINE__);
	locale_is("en", false);

	/* The clock is lost: until the morning is there to say what it needs, and does nothing */
	plain_choices(false);
	quiet_is(DC_QUIET_OFF, DC_QUIET_NEVER, 1);
	is_there(page, "morning", false, __LINE__);
	is_there(page, "morning_not", true, __LINE__);
	shows(page, "hour_end", "Until you turn it off", __LINE__);
	in_all(page, __LINE__);
	n = s_quiet.count;
	touch(page, "morning_not");
	quiet_asked(n, -1, __LINE__);

	/* A period every day */
	period_choices();
	quiet_is(DC_QUIET_LATER, DC_QUIET_TODAY, 22 * 60);
	is_there(page, "morning", false, __LINE__);
	is_there(page, "morning_not", false, __LINE__);
	is_there(page, "good", false, __LINE__);
	is_there(page, "period", true, __LINE__);
	shows(page, "hour_end", "Until 7:00 tomorrow", __LINE__);
	shows(page, "period_end", "Until 7:00 tomorrow", __LINE__);
	in_all(page, __LINE__);

	/* Refused, and no reply in time: the page stays */
	test_log_watch("not changed");
	n = s_quiet.count;
	touch(page, "period");
	quiet_asked(n, DC_QUIET_SET_PERIOD, __LINE__);
	quiet_reply(DC_EINVAL);
	noticed(FAILED, __LINE__);
	touch(page, "hour");
	quiet_asked(n + 1, DC_QUIET_SET_HOUR, __LINE__);
	run_for(REPLY_MS);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 2);
	/* Two at once: the newest counts, and the reply to the first is nobody's */
	n = s_quiet.count;
	touch(page, "period");
	quiet_asked(n, DC_QUIET_SET_PERIOD, __LINE__);
	first = s_quiet.call;
	touch(page, "hour");
	quiet_asked(n + 1, DC_QUIET_SET_HOUR, __LINE__);
	CHECK_EQ(dc_reply(first, DC_EINVAL, NULL), DC_OK);
	run_for(50);
	noticed(NULL, __LINE__);
	quiet_reply(DC_EINVAL);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 3);
	test_log_watch(NULL);
	CHECK_EQ(pm_depth(), depth + 1);
	/* The phone moves the end of the period: Do Not Disturb is off as before, the choice is
	 * another one */
	s_choices.list[1].end.minute = 8 * 60;
	becomes(&dc_settings_quiet, "to_min", 8 * 60);
	shows(page, "period_end", "Until 8:00 tomorrow", __LINE__);
	becomes(&dc_settings_quiet, "to_min", 7 * 60);
	/* Turned on from elsewhere: there is nothing left to choose */
	quiet_is(DC_QUIET_ON, DC_QUIET_TODAY, 22 * 60 + 31);
	slid(depth, __LINE__);
	quiet_row(quiet, true, "Until 22:31", __LINE__);

	/* Each way, which closes the page as the service has turned it on */
	for (size_t i = 0; i < DC_ARRAY_SIZE(ways); i++) {
		quiet_is(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
		if (ways[i].period)
			period_choices();
		else
			plain_choices(true);
		page = over(quiet, "now_off", __LINE__);
		n = s_quiet.count;
		touch(page, ways[i].row);
		quiet_asked(n, ways[i].choice, __LINE__);
		CHECK_EQ(pm_depth(), depth + 1);
		quiet_is(DC_QUIET_ON, DC_QUIET_TODAY, 22 * 60 + 31);
		quiet_reply(DC_OK);
		slid(depth, __LINE__);
		quiet_row(quiet, true, "Until 22:31", __LINE__);
	}
	noticed(NULL, __LINE__);
}

/* Off with a tap, at once, and back on if it is refused */
static void quiet_off(lv_obj_t *page)
{
	const struct apps_system *controller = settings_desc.system;
	size_t depth = pm_depth();
	unsigned int n = s_quiet.count;

	quiet_is(DC_QUIET_ON, DC_QUIET_TOMORROW, 7 * 60);
	touch(page, "now_on");
	quiet_asked(n, DC_QUIET_SET_OFF, __LINE__);
	is_there(page, "now_off", true, __LINE__);
	is_on(page, "now_off_switch", false, __LINE__);
	test_log_watch("not changed");
	quiet_reply(DC_ENODATA);
	noticed(FAILED, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	quiet_row(page, true, "Until 7:00 tomorrow", __LINE__);
	/* Settings leaves before the reply: nothing is said of it, and the row is right again when
	 * it is back */
	n = s_quiet.count;
	touch(page, "now_on");
	quiet_asked(n, DC_QUIET_SET_OFF, __LINE__);
	controller->leave();
	quiet_reply(DC_ENODATA);
	noticed(NULL, __LINE__);
	CHECK_EQ(controller->enter(), 0);
	run_for(50);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	quiet_row(page, true, "Until 7:00 tomorrow", __LINE__);
	n = s_quiet.count;
	touch(page, "now_on");
	quiet_asked(n, DC_QUIET_SET_OFF, __LINE__);
	quiet_is(DC_QUIET_LATER, DC_QUIET_TOMORROW, 22 * 60);
	quiet_reply(DC_OK);
	quiet_row(page, false, "Turns on tomorrow at 22:00", __LINE__);
	noticed(NULL, __LINE__);
	CHECK_EQ(pm_depth(), depth);
}

/* ------------------------------------------------------------------ the group */

/* The subscriptions to what these pages are made of */
static void count_followers(const struct dc_topic_info *info, void *user)
{
	bool one = info->t == &dc_quiet_now || info->t == &dc_time_clock;

	for (size_t i = 0; i < DC_ARRAY_SIZE(settings); i++)
		one = one || info->t == settings[i].state;
	if (one)
		*(unsigned int *)user += info->subscribers;
}

static unsigned int followers(void)
{
	unsigned int n = 0;

	dc_foreach(count_followers, &n);
	return n;
}

/* How often Settings has published what its pages show */
static void count_published(const struct dc_topic_info *info, void *user)
{
	if (!strcmp(info->t->name, "preferences/switches") ||
	    !strcmp(info->t->name, "preferences/quiet"))
		*(unsigned int *)user += info->count;
}

static unsigned int published(void)
{
	unsigned int n = 0;

	dc_foreach(count_published, &n);
	return n;
}

/* What Settings hears of and changes nothing it shows, and taps that come after their page has
 * gone; with the root alone, at 21:31 */
static void nothing(void)
{
	unsigned int n = published(), changes = s_ask.count, choices = s_quiet.count;

	CHECK(n > 0);
	becomes(&dc_settings_display, "brightness", 35);
	becomes(&dc_settings_sit, "interval_min", 45);
	clock_at(21, 32);
	CHECK_EQ(published(), n);
	say("vibration", "");
	say("daily", "");
	say("timeout", "15");
	asked(changes, NULL, NULL, 0, __LINE__);
	say("quietSet", "hour");
	quiet_asked(choices, -1, __LINE__);
	CHECK_EQ(published(), n);
}

/* The crown turns the list, which is longer than the panel, to its last row, and back */
static void root_list(const struct pm_page *base)
{
	lv_obj_t *root = pm_page_host(base);
	struct wm_input turn = { .kind = WM_INPUT_CROWN_TURN, .steps = 10, .phases = 40 };
	lv_obj_t *first = part(root, "phone"), *last = part(root, "general");
	lv_area_t at, was;

	if (first == NULL || last == NULL)
		return;
	in_all(root, __LINE__);
	lv_obj_get_coords(first, &was);
	CHECK(pm_page_turn(base, &turn));
	run_for(3000);
	lv_obj_get_coords(last, &at);
	/* Clear of the panel's rounded corners */
	CHECK(at.y2 < PANEL_H - 30 && at.y1 > 84);
	turn.steps = -10;
	turn.phases = -40;
	CHECK(pm_page_turn(base, &turn));
	run_for(3000);
	lv_obj_get_coords(first, &at);
	CHECK_EQ(at.y1, was.y1);
}

/* Every page before any setting is known, which is a moment at boot */
static void unknown(lv_obj_t *root)
{
	static const struct {
		/* The page with its row, or NULL for the root */
		const char *from, *page, *name;
	} off[] = { { NULL, "vibration", "vibration_switch" },
		    { "health", "sit", "sit_switch" },
		    { "health", "heart", "heart_switch" },
		    { NULL, "quiet", "daily_switch" } };

	for (size_t i = 0; i < DC_ARRAY_SIZE(off); i++) {
		lv_obj_t *from = off[i].from ? over(root, off[i].from, __LINE__) : root;
		lv_obj_t *page = over(from, off[i].page, __LINE__);

		is_on(page, off[i].name, false, __LINE__);
		if (!strcmp(off[i].page, "quiet"))
			quiet_row(page, false, "Off", __LINE__);
		back(page);
		if (from != root)
			back(from);
	}
}

void test_preferences(void)
{
	static const int minutes[] = { 30, 45, 60, 90, 120 };
	static const int seconds[] = { 15, 30, 60, 120, 300 };
	static const struct dc_system_screen on = { .state = DC_SCREEN_ON };
	const struct dc_settings_display display = { .brightness = 60, .raise_to_wake = 1 };
	const struct dc_settings_haptics haptics = { .on = 1 };
	const struct dc_settings_quiet quiet = { .from_min = 22 * 60, .to_min = 7 * 60 };
	const struct dc_settings_sit sit = {
		.on = 1, .interval_min = 60, .from_min = 9 * 60, .to_min = 21 * 60
	};
	const unsigned int others = followers();
	lv_mem_monitor_t before = { 0 }, after = { 0 };
	struct pm_page *base;
	lv_obj_t *root, *health, *page, *deeper;
	unsigned int idle;

	s_ex = dc_exec_create(kick, NULL);
	CHECK(s_ex != NULL);
	if (s_ex == NULL)
		return;
	for (size_t i = 0; i < DC_ARRAY_SIZE(settings); i++) {
		CHECK(settings[i].state->size <= STATE_MAX);
		CHECK_EQ(dc_command_handle(settings[i].set, s_ex, on_change, (void *)&settings[i]),
			 DC_OK);
	}
	CHECK_EQ(dc_command_handle(&dc_quiet_set, s_ex, on_quiet_set, NULL), DC_OK);
	CHECK_EQ(dc_query_provide(&dc_quiet_choices, on_choices, NULL), DC_OK);
	CHECK_EQ(dc_publish(&dc_system_screen, &on, sizeof(on)), DC_OK);
	locale_is("en", false);
	clock_at(21, 30);
	base = pm_page_build(&settings_desc, "root");
	CHECK(base != NULL);
	if (base == NULL)
		return;
	pm_page_show(base);
	run_for(50);
	root = pm_page_host(base);
	idle = followers();
	CHECK_EQ(settings_desc.system->enter(), 0);

	root_list(base);
	unknown(root);
	CHECK_EQ(dc_publish(&dc_settings_display, &display, sizeof(display)), DC_OK);
	CHECK_EQ(dc_publish(&dc_settings_haptics, &haptics, sizeof(haptics)), DC_OK);
	CHECK_EQ(dc_publish(&dc_settings_quiet, &quiet, sizeof(quiet)), DC_OK);
	CHECK_EQ(dc_publish(&dc_settings_sit, &sit, sizeof(sit)), DC_OK);
	run_for(50);

	page = over(root, "vibration", __LINE__);
	in_all(page, __LINE__);
	switches(page, "vibration", "vibration_switch", &dc_settings_haptics, "on");
	back(page);

	health = over(root, "health", __LINE__);
	in_all(health, __LINE__);
	page = over(health, "sit", __LINE__);
	in_all(page, __LINE__);
	switches(page, "sit", "sit_switch", &dc_settings_sit, "on");
	shows(page, "interval_value", "60 min", __LINE__);
	deeper = over(page, "interval", __LINE__);
	choices(deeper, minutes, DC_ARRAY_SIZE(minutes), &dc_settings_sit, "interval_min");
	back(deeper);
	shows(page, "interval_value", "120 min", __LINE__);
	period(page, &dc_settings_sit);
	back(page);
	page = over(health, "heart", __LINE__);
	in_all(page, __LINE__);
	switches(page, "heart", "heart_switch", &dc_settings_heart, "on");
	back(page);
	back(health);

	page = over(root, "quiet", __LINE__);
	switches(page, "daily", "daily_switch", &dc_settings_quiet, "automatic");
	period(page, &dc_settings_quiet);
	if (page != NULL) {
		quiet_words(page);
		quiet_choices(page);
		quiet_off(page);
	}
	back(page);

	page = over(root, "display", __LINE__);
	in_all(page, __LINE__);
	switches(page, "raise", "raise_switch", &dc_settings_display, "raise_to_wake");
	brightness(page);
	brightness_drawn(page);
	deeper = over(page, "timeout", __LINE__);
	choices(deeper, seconds, DC_ARRAY_SIZE(seconds), &dc_settings_display, "timeout_s");
	back(deeper);
	timeouts(page);
	back(page);

	nothing();
	/* Opened and closed twice more, nothing of them is left */
	for (int round = 0; round < 2; round++) {
		run_for(100);
		lv_mem_monitor(&before);
		page = over(root, "quiet", __LINE__);
		deeper = over(page, "to", __LINE__);
		back(deeper);
		back(page);
		run_for(100);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(after.used_cnt, before.used_cnt);
	settings_desc.system->leave();
	CHECK_EQ(followers(), idle);
	pm_unwind();
	pm_page_drop(base);
	run_for(20);
	CHECK_EQ(followers(), others);
}
