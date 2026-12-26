// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: a value that a finger and the crown set (loader/slider.h), and the service it belongs
 * to, which answers when it likes. What the app is told, what is seen and what is felt have to be
 * one value, and the last one has to be among those told, however the movement ends.
 */
#include "harness.h"

#include "gui/crown.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "loader/loader.h"
#include "loader/slider.h"
#include "runtime/abi.h"
#include "screen/pointer.h"

#include "datacenter/topics/topics.h"

#include <stdlib.h>
#include <string.h>

#define PATH	   "S:test/xml/slider.xml"
#define TOLD	   64
#define CONTACT_MS 8
/* As slider.c has them, for the checks of the time */
#define STILL_PX 6
#define HOLD_MS	 1000
#define TELL_MS	 50
#define MOVE_MS	 300

static const struct dc_topic *const s_topics[] = { &tapp_main, &tapp_edit };
static struct gui_pointer *s_pointer;
static lv_indev_t *s_indev;
static struct gui_app_page s_page;
static lv_obj_t *s_obj, *s_list, *s_level;
static dc_exec_t s_ex;

/* What the app was told of a Slider, and when */
static struct {
	char who[8];
	int32_t value[TOLD];
	uint32_t at[TOLD];
	unsigned n;
} s_got;

static void on_event(const struct dc_topic *t, const void *data, void *user)
{
	const struct rtm_event *ev = data;

	(void)t;
	(void)user;
	CHECK_EQ(ev->code, RTM_EVENT_VALUE_CHANGED);
	if (s_got.n == TOLD)
		return;
	lv_strlcpy(s_got.who, ev->callback, sizeof(s_got.who));
	s_got.value[s_got.n] = atoi(ev->user_data);
	s_got.at[s_got.n++] = osal_time_ms();
}

/* The runner runs the executor itself */
static void kick(void *user)
{
	(void)user;
}

static void run_for(uint32_t ms)
{
	uint32_t from = osal_time_ms();

	do {
		gui_step();
		dc_exec_run(s_ex);
		osal_sleep_ms(4);
	} while (osal_time_ms() - from < ms);
	gui_step();
	dc_exec_run(s_ex);
}

static void forget(void)
{
	uint32_t drop[TOLD];

	dc_exec_run(gui_dc_exec());
	(void)test_pulses(drop, NULL, TOLD);
	s_got.n = 0;
}

/* What the service says */
static void says(int32_t count)
{
	const struct test_main m = { .count = count };

	CHECK_EQ(dc_publish(&tapp_main, &m, sizeof(m)), DC_OK);
}

static void edit(int32_t day, int32_t most)
{
	const struct test_edit e = { .day = day, .max_day = most };

	CHECK_EQ(dc_publish(&tapp_edit, &e, sizeof(e)), DC_OK);
}

static int32_t value_of(lv_obj_t *obj)
{
	int32_t value = INT32_MIN;

	CHECK(obj != NULL && slider_value(obj, &value));
	return value;
}

static int32_t value(void)
{
	return value_of(s_level);
}

static lv_obj_t *part(const char *id)
{
	return lv_obj_find_by_name(s_obj, id);
}

static bool show(void)
{
	s_page = (struct gui_app_page){
		.path = PATH,
		.app = "tapp",
		.topics = s_topics,
		.ntopics = DC_ARRAY_SIZE(s_topics),
		.events = &tapp_ui,
	};
	wait_ready(&s_page, PATH);
	s_obj = gui_page_create(lv_screen_active(), &s_page);
	gui_preload_release(&s_page);
	s_level = s_obj ? part("level") : NULL;
	s_list = s_obj ? part("list") : NULL;
	CHECK(s_level != NULL && s_list != NULL);
	if (s_obj)
		lv_obj_update_layout(s_obj);
	run_for(20);
	forget();
	return s_level != NULL && s_list != NULL;
}

static void hide(void)
{
	gui_page_delete(s_obj, &s_page);
	s_obj = s_list = s_level = NULL;
}

/* A finger at so far from the middle of an element */
static void point(lv_obj_t *obj, int32_t dx, int32_t dy, bool down)
{
	lv_area_t a;

	lv_obj_get_coords(obj, &a);
	gui_pointer_report(s_pointer, (a.x1 + a.x2) / 2 + dx, (a.y1 + a.y2) / 2 + dy, down);
	lv_indev_read(s_indev);
}

/* One that is down goes from one place to another, a report of 4 px each 8 ms */
static void move(lv_obj_t *obj, lv_point_t from, lv_point_t to)
{
	int32_t all = LV_MAX(abs(to.x - from.x), abs(to.y - from.y));

	for (int32_t i = 4; i < all + 4; i += 4) {
		int32_t at = LV_MIN(i, all);

		point(obj, from.x + (to.x - from.x) * at / all, from.y + (to.y - from.y) * at / all,
		      true);
		run_for(8);
	}
}

/* So many contacts of the crown, four to a detent, a detent each every ms */
static void turn(int contacts, uint32_t every)
{
	int way = contacts > 0 ? 1 : -1, n = contacts * way;
	uint32_t from = osal_time_ms();

	for (int i = 0; i < n;) {
		uint32_t t = osal_time_ms() - from;
		int phases = 0;

		for (; i < n && t >= (uint32_t)(i / 4) * every + (uint32_t)(i % 4) * CONTACT_MS;
		     i++)
			phases += way;
		if (phases)
			CHECK(gui_crown_turn(s_obj, 0, phases));
		run_for(4);
	}
}

/* What was told goes one way without a repetition and ends with what is seen. No two of it are
 * closer than allowed, but for the last of each of so many movements, which waits for nothing */
static void check_told_at(int way, int32_t last, unsigned movements, int line)
{
	int before = test_failures;
	unsigned soon = 0;

	CHECK(s_got.n > 0);
	for (unsigned i = 1; i < s_got.n; i++) {
		CHECK((s_got.value[i] - s_got.value[i - 1]) * way > 0);
		soon += s_got.at[i] - s_got.at[i - 1] < TELL_MS - 5;
	}
	CHECK(soon <= movements);
	if (s_got.n)
		CHECK_EQ(s_got.value[s_got.n - 1], last);
	CHECK_EQ(value(), last);
	if (test_failures != before) {
		printf("  line %d:", line);
		for (unsigned i = 0; i < s_got.n; i++)
			printf(" %d", (int)s_got.value[i]);
		printf("\n");
	}
}
#define check_told(way, last, movements) check_told_at(way, last, movements, __LINE__)

/* The service's value shows, within the ends, without a word to the app */
static void check_shows(void)
{
	says(40);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value(), 40);
	CHECK_EQ(value_of(part("up")), 40);
	says(250);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value(), 100);
	CHECK_EQ(value_of(part("up")), 60);
	says(-250);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value(), 0);
	CHECK_EQ(value_of(part("up")), -60);
	CHECK_EQ(s_got.n, 0);
	CHECK(!gui_motion_busy());
}

/* A finger moves the value by as much as it moves, from anywhere on the bar, and holds it there */
static void check_finger(void)
{
	says(40);
	run_for(MOVE_MS + 60);
	forget();
	/* A touch or a tap is no change, nor is less than it takes to be sure */
	point(s_level, 60, 0, true);
	run_for(100);
	point(s_level, 60 + STILL_PX - 1, 0, true);
	run_for(20);
	point(s_level, 60 + STILL_PX - 1, 0, false);
	run_for(100);
	CHECK_EQ(value(), 40);
	CHECK_EQ(s_got.n, 0);
	/* 2 px each, 40 px on: 80 px less those it took. The first step is 4 px, the next 8 */
	point(s_level, -20, 0, true);
	run_for(16);
	move(s_level, (lv_point_t){ -20, 0 }, (lv_point_t){ 60, 0 });
	CHECK_EQ(value(), 40 + (80 - 8) / 2);
	run_for(200);
	CHECK_EQ(value(), 76);
	/* It is all there before the finger lifts, too */
	check_told(1, 76, 1);
	/* Along the bar only */
	move(s_level, (lv_point_t){ 60, 0 }, (lv_point_t){ 60, 60 });
	CHECK_EQ(value(), 76);
	CHECK_EQ(lv_obj_get_scroll_y(s_list), 0);
	/* Past the end it stays there, and a turn back is seen at once */
	move(s_level, (lv_point_t){ 60, 60 }, (lv_point_t){ 119, 60 });
	move(s_level, (lv_point_t){ 119, 60 }, (lv_point_t){ 109, 60 });
	CHECK_EQ(value(), 95);
	run_for(80);
	CHECK_EQ(s_got.value[s_got.n - 1], 95);
	point(s_level, 109, 60, false);
	run_for(300);
	CHECK_EQ(value(), 95);
	CHECK_EQ(s_got.value[s_got.n - 1], 95);
	/* One that fills from the bottom goes up with the finger, 1 px each */
	run_for(HOLD_MS);
	says(0);
	run_for(MOVE_MS + 60);
	forget();
	point(part("up"), 0, 20, true);
	run_for(16);
	move(part("up"), (lv_point_t){ 0, 20 }, (lv_point_t){ 0, -20 });
	CHECK_EQ(value_of(part("up")), 32);
	CHECK_EQ(lv_obj_get_scroll_y(s_list), 0);
	point(part("up"), 0, -20, false);
	run_for(60);
	CHECK_STR(s_got.who, "up");
	CHECK_EQ(s_got.value[s_got.n - 1], 32);
	CHECK_EQ(value(), 0);
	run_for(HOLD_MS + MOVE_MS + 100);
}

/* The list around a Slider scrolls by a finger that goes the other way, and the value stays */
static void check_list(void)
{
	says(40);
	run_for(MOVE_MS + 60);
	forget();
	point(s_level, 0, 10, true);
	run_for(16);
	move(s_level, (lv_point_t){ 0, 10 }, (lv_point_t){ 0, -40 });
	CHECK(lv_obj_get_scroll_y(s_list) > 10);
	/* Also once it goes along it */
	move(s_level, (lv_point_t){ 0, -40 }, (lv_point_t){ 60, -40 });
	point(s_level, 60, -40, false);
	run_for(600);
	CHECK_EQ(value(), 40);
	CHECK_EQ(s_got.n, 0);
	lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
	run_for(20);
}

/* A service that answers late does not pull back what a finger or the crown has set: for a second
 * after the last movement it is not shown, and then it is */
static void check_late(void)
{
	uint32_t from;

	says(20);
	run_for(MOVE_MS + 60);
	forget();
	point(s_level, 0, 0, true);
	run_for(16);
	move(s_level, (lv_point_t){ 0, 0 }, (lv_point_t){ 48, 0 });
	/* The answer to the first value told, while the finger is still down, and after */
	says(23);
	run_for(100);
	CHECK_EQ(value(), 40);
	point(s_level, 48, 0, false);
	from = osal_time_ms();
	says(31);
	run_for(HOLD_MS / 2);
	CHECK_EQ(value(), 40);
	/* More is set: the second begins again */
	turn(4, 40);
	run_for(HOLD_MS - 150);
	CHECK(osal_time_ms() - from > HOLD_MS);
	CHECK_EQ(value(), 45);
	/* The last answer is the value itself: nothing has moved, and nothing is told */
	says(45);
	run_for(400);
	CHECK_EQ(value(), 45);
	CHECK(!gui_motion_busy());
	/* One that says otherwise shows after the second, and is not told back */
	forget();
	turn(4, 40);
	run_for(100);
	CHECK_EQ(value(), 50);
	CHECK_EQ(s_got.n, 1);
	says(10);
	run_for(HOLD_MS - 300);
	CHECK_EQ(value(), 50);
	run_for(300 + MOVE_MS + 60);
	CHECK_EQ(value(), 10);
	CHECK_EQ(s_got.n, 1);
	/* And from then on at once */
	says(12);
	run_for(20);
	CHECK_EQ(value(), 12);
	run_for(MOVE_MS + 60);
}

/* The crown goes by steps from where the value is, contact by contact as it is seen, and rests at a
 * whole step; each is felt, and an end once */
static void check_crown(void)
{
	uint32_t pulse[TOLD];
	bool edge[TOLD];
	unsigned pulses;

	says(42);
	run_for(MOVE_MS + 60);
	forget();
	turn(8, 100);
	run_for(400);
	CHECK_EQ(value(), 52);
	check_told(1, 52, 1);
	dc_exec_run(gui_dc_exec());
	CHECK_EQ(test_pulses(pulse, edge, TOLD), 2);
	turn(-4, 100);
	run_for(400);
	CHECK_EQ(value(), 47);
	/* One contact is not enough for a step, three are */
	turn(1, 100);
	run_for(400);
	CHECK_EQ(value(), 47);
	turn(3, 100);
	run_for(400);
	CHECK_EQ(value(), 52);
	turn(-1, 100);
	run_for(400);
	CHECK_EQ(value(), 52);
	/* To the end, whatever is left to it, and past it nothing: felt, not told */
	forget();
	turn(4 * 11, 60);
	run_for(500);
	check_told(1, 100, 1);
	dc_exec_run(gui_dc_exec());
	/* One way all of it, also where the last step is no whole one */
	pulses = test_pulses(pulse, edge, TOLD);
	CHECK(pulses >= 6 && pulses <= 11);
	for (unsigned i = 0; i < pulses; i++)
		CHECK_EQ(edge[i], i == pulses - 1);
	forget();
	turn(12, 60);
	run_for(400);
	CHECK_EQ(value(), 100);
	CHECK_EQ(s_got.n, 0);
	dc_exec_run(gui_dc_exec());
	CHECK_EQ(test_pulses(pulse, edge, TOLD), 0);
	/* Back at once, by steps from the end, and to the other one */
	turn(-4, 100);
	run_for(400);
	CHECK_EQ(value(), 95);
	forget();
	turn(-4 * 21, 40);
	run_for(500);
	check_told(-1, 0, 1);
	/* Turned round on its way, it ends where the contacts have it */
	turn(4 * 5, 40);
	turn(-4 * 2, 40);
	run_for(500);
	CHECK_EQ(value(), 15);
	CHECK(!gui_motion_busy());
	says(15);
	run_for(HOLD_MS + MOVE_MS);
}

/* A turn that begins on the way to what the service says counts from there, and tells and feels
 * nothing of the way */
static void check_crown_early(void)
{
	uint32_t pulse[TOLD];
	bool edge[TOLD];

	says(70);
	run_for(MOVE_MS / 4);
	CHECK(gui_motion_busy());
	forget();
	turn(-4, 100);
	run_for(400);
	check_told(-1, 65, 1);
	dc_exec_run(gui_dc_exec());
	CHECK_EQ(test_pulses(pulse, edge, TOLD), 1);
	says(15);
	run_for(HOLD_MS + MOVE_MS);
}

/* The finger has it while it is there: the crown's turn comes to nothing then, and stops where the
 * finger comes in the middle of it */
static void check_together(void)
{
	int32_t at;

	says(40);
	run_for(MOVE_MS + 60);
	forget();
	point(s_level, 0, 0, true);
	run_for(16);
	turn(12, 60);
	run_for(100);
	CHECK_EQ(value(), 40);
	CHECK_EQ(s_got.n, 0);
	move(s_level, (lv_point_t){ 0, 0 }, (lv_point_t){ 28, 0 });
	CHECK_EQ(value(), 50);
	turn(-12, 60);
	CHECK_EQ(value(), 50);
	move(s_level, (lv_point_t){ 28, 0 }, (lv_point_t){ 48, 0 });
	CHECK_EQ(value(), 60);
	point(s_level, 48, 0, false);
	run_for(60);
	/* It lifts, and the crown goes on from there */
	turn(4, 100);
	run_for(400);
	check_told(1, 65, 3);
	/* On its way: it stops under the finger at once, and is a whole value */
	forget();
	turn(-4 * 6, 30);
	point(s_level, 10, 0, true);
	run_for(60);
	at = value();
	CHECK(at < 65 && at >= 35);
	CHECK(!gui_motion_busy());
	turn(-8, 30);
	run_for(100);
	CHECK_EQ(value(), at);
	point(s_level, 10, 0, false);
	run_for(400);
	check_told(-1, at, 1);
	/* And from the middle of the way to what the service says it goes on with the finger */
	says(at);
	run_for(HOLD_MS + MOVE_MS);
	says(at + 30);
	point(s_level, 0, 0, true);
	run_for(30);
	move(s_level, (lv_point_t){ 0, 0 }, (lv_point_t){ 28, 0 });
	CHECK_EQ(value(), at + 40);
	point(s_level, 28, 0, false);
	run_for(HOLD_MS + MOVE_MS + 100);
}

/* The maximum is another subject's: the value comes down with it, unasked and untold. With nothing
 * between the ends there is nothing to set */
static void check_most(void)
{
	lv_obj_t *obj = part("most");

	edit(20, 31);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value_of(obj), 20);
	edit(20, 12);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value_of(obj), 12);
	edit(20, 0);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value_of(obj), 0);
	forget();
	point(obj, 0, 0, true);
	run_for(16);
	move(obj, (lv_point_t){ 0, 0 }, (lv_point_t){ 40, 0 });
	point(obj, 40, 0, false);
	run_for(60);
	CHECK_EQ(value_of(obj), 0);
	edit(20, -7);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value_of(obj), 0);
	/* As far as an event has room for */
	edit(INT32_MAX, INT32_MAX);
	run_for(MOVE_MS + 60);
	CHECK_EQ(value_of(obj), 32767);
	CHECK_EQ(s_got.n, 0);
	/* One that comes down in the middle of a drag takes the value along, and leaves it to the
	 * finger */
	edit(20, 100);
	run_for(MOVE_MS + 60);
	point(obj, -20, 0, true);
	run_for(16);
	move(obj, (lv_point_t){ -20, 0 }, (lv_point_t){ 28, 0 });
	CHECK_EQ(value_of(obj), 60);
	edit(20, 50);
	run_for(16);
	CHECK_EQ(value_of(obj), 50);
	move(obj, (lv_point_t){ 28, 0 }, (lv_point_t){ 4, 0 });
	CHECK(value_of(obj) >= 38 && value_of(obj) <= 42);
	point(obj, 4, 0, false);
	run_for(60);
	CHECK_EQ(s_got.value[s_got.n - 1], value_of(obj));
	run_for(HOLD_MS + MOVE_MS);
}

/* However it ends, the last value is told: the finger is taken away, the screen goes off, the page
 * goes */
static void check_last(void)
{
	const struct dc_system_screen off = { .state = DC_SCREEN_OFF };
	const struct dc_system_screen on = { .state = DC_SCREEN_ON };

	says(40);
	run_for(MOVE_MS + 60);
	forget();
	point(s_level, 0, 0, true);
	run_for(16);
	move(s_level, (lv_point_t){ 0, 0 }, (lv_point_t){ 28, 0 });
	lv_indev_reset(s_indev, NULL);
	lv_indev_wait_release(s_indev);
	dc_exec_run(s_ex);
	check_told(1, 50, 1);
	move(s_level, (lv_point_t){ 28, 0 }, (lv_point_t){ 60, 0 });
	point(s_level, 60, 0, false);
	CHECK_EQ(value(), 50);

	/* A turn that is still seen on its way is there at once, and nothing runs in the dark */
	forget();
	turn(4 * 4, 20);
	CHECK(gui_motion_busy());
	CHECK_EQ(dc_publish(&dc_system_screen, &off, sizeof(off)), DC_OK);
	gui_set_dark(true);
	gui_step();
	dc_exec_run(s_ex);
	check_told(1, 70, 1);
	CHECK(!gui_motion_busy());
	/* What the crown does then is at its end at once, too */
	CHECK(gui_crown_turn(s_obj, 1, 4));
	gui_set_dark(false);
	CHECK_EQ(dc_publish(&dc_system_screen, &on, sizeof(on)), DC_OK);
	run_for(400);
	check_told(1, 75, 2);

	/* A page deleted while there is a value to tell tells it first */
	forget();
	point(s_level, 0, 0, true);
	run_for(16);
	move(s_level, (lv_point_t){ 0, 0 }, (lv_point_t){ 28, 0 });
	point(s_level, 30, 0, true);
	CHECK_EQ(value(), 86);
	dc_exec_run(s_ex);
	CHECK(s_got.n > 0 && s_got.value[s_got.n - 1] < 86);
	hide();
	dc_exec_run(s_ex);
	CHECK_EQ(s_got.value[s_got.n - 1], 86);
	lv_indev_wait_release(s_indev);
	gui_pointer_report(s_pointer, 0, 0, false);
	lv_indev_read(s_indev);
}

static unsigned timers(void)
{
	unsigned n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		n++;
	return n;
}

void test_slider(void)
{
	dc_exec_t ex = dc_exec_create(kick, NULL);
	dc_sub_t sub = dc_subscribe(&tapp_ui, ex, on_event, NULL);
	const struct dc_system_screen on = { .state = DC_SCREEN_ON };
	unsigned rest;

	s_ex = ex;
	s_pointer = gui_pointer_create(lv_display_get_default());
	s_indev = s_pointer ? gui_pointer_indev(s_pointer) : NULL;
	CHECK(ex && sub && s_indev);
	if (!ex || !sub || !s_indev)
		return;
	CHECK_EQ(dc_publish(&dc_system_screen, &on, sizeof(on)), DC_OK);
	says(0);
	edit(0, 31);
	if (show()) {
		CHECK(gui_crown_active(s_obj) == s_level);
		run_for(HOLD_MS);
		rest = timers();
		check_shows();
		check_finger();
		check_list();
		check_late();
		check_crown();
		check_crown_early();
		check_together();
		check_most();
		/* Nothing is left waiting */
		CHECK_EQ(timers(), rest);
		check_last();
	}
	hide();
	CHECK_EQ(lv_obj_get_child_count(lv_screen_active()), 0);
	dc_unsubscribe(sub);
	CHECK_EQ(dc_exec_delete(ex), DC_OK);
}
