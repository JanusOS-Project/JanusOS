// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: functions run after the next frame. Each run notes the frames drawn and the
 * refreshes ended up to then; the test counts the refreshes with an LV_EVENT_REFR_READY handler
 * of its own, added after the gui's, so that it counts a refresh after the functions it ran. And
 * the animations, which a refresh brings up to its own moment.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "osal/osal.h"

static unsigned int s_refreshes;

static struct {
	int n;
	unsigned int frames;
	unsigned int refreshes;
	int order[4];
} s_ran;

static void on_refresh(lv_event_t *e)
{
	LV_UNUSED(e);
	s_refreshes++;
}

static void note(void *user)
{
	if (s_ran.n < 4)
		s_ran.order[s_ran.n] = (int)(intptr_t)user;
	s_ran.n++;
	s_ran.frames = frames_drawn();
	s_ran.refreshes = s_refreshes;
}

static void again(void *user)
{
	note(user);
	CHECK_EQ(gui_after_frame(note, (void *)2), 0);
}

/* Turns of the gui, 5 ms apart, until n functions have run, at most 100 */
static void until_ran(int n)
{
	for (int i = 0; i < 100 && s_ran.n < n; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK_EQ(s_ran.n, n);
}

static void increment(void *data)
{
	(*(int *)data)++;
}

static void replace(void *data)
{
	(*(int *)data) += 10;
}

static void tick(void *data, int32_t p, bool final)
{
	(void)data;
	(void)p;
	(void) final;
}

static void repaint(void *data, int32_t p, bool final)
{
	(void)data;
	(void)p;
	(void) final;
	lv_obj_invalidate(lv_screen_active());
}

/* A refresh that comes due between two steps of a motion, with nothing to draw yet, takes a step
 * of its own and draws it, instead of leaving it to the refresh after */
static void stepped(bool targeted)
{
	lv_display_t *disp = lv_display_get_default();
	lv_timer_t *refresh = lv_display_get_refr_timer(disp);
	struct gui_motion motion = { 0 };

	if (targeted)
		gui_motion_to(&motion, 1000, 400, repaint, NULL);
	else
		CHECK(gui_motion_run(&motion, repaint, NULL));
	for (int i = 0; i < 10; i++) {
		unsigned int frames;

		/* What the last step changed is drawn, past the gui's own refresh */
		gui_step();
		lv_refr_now(disp);
		osal_sleep_ms(4);
		frames = frames_drawn();
		lv_timer_resume(refresh);
		lv_timer_ready(refresh);
		gui_step();
		CHECK_EQ(frames_drawn(), frames + 1);
	}
	CHECK(motion.active);
	gui_motion_stop(&motion);
}

static void turns_for(uint32_t ms)
{
	uint32_t began = osal_time_ms();

	while (osal_time_ms() - began < ms) {
		gui_step();
		osal_sleep_ms(1);
	}
}

struct ticks {
	int32_t last;
	unsigned int n, backwards, finals;
};

static void count_ticks(void *data, int32_t now, bool final)
{
	struct ticks *t = data;

	t->n++;
	t->backwards += t->n > 1 && now <= t->last;
	t->finals += final;
	t->last = now;
}

/* A motion without a target is told the time at each step until it is stopped, and one it is
 * taken over from gets no last call */
static void untargeted(void)
{
	struct ticks before = { 0 }, ticks = { 0 };
	struct gui_motion motion = { 0 };
	uint32_t began;
	unsigned int n;

	gui_motion_set(&motion, 300, 50);
	gui_motion_to(&motion, 1000, 400, count_ticks, &before);
	CHECK(gui_motion_run(&motion, count_ticks, &ticks));
	CHECK(gui_motion_busy());
	n = before.n;
	began = lv_tick_get();
	/* Past the end of the animation that drives it, which begins again */
	while (lv_tick_elaps(began) < 1300) {
		gui_step();
		osal_sleep_ms(4);
	}
	CHECK_EQ(before.n, n);
	CHECK_EQ(before.finals, 0);
	CHECK(ticks.n > 1300 / CONFIG_LV_DEF_REFR_PERIOD / 2);
	CHECK_EQ(ticks.backwards, 0);
	CHECK_EQ(ticks.finals, 0);
	CHECK(lv_tick_elaps((uint32_t)ticks.last) < 100);
	CHECK_EQ(motion.value, 300);
	CHECK_EQ(motion.velocity, 50);
	n = ticks.n;
	gui_motion_stop(&motion);
	CHECK(!gui_motion_busy());
	for (int i = 0; i < 12; i++) {
		gui_step();
		osal_sleep_ms(4);
	}
	CHECK_EQ(ticks.n, n);
	CHECK_EQ(ticks.finals, 0);
}

/* Held, a motion gets no frame but its last one and keeps no work waiting; let go, it is where the
 * clock has it, and one can be started and stopped meanwhile */
static void stands_still(void)
{
	struct ticks ends = { 0 }, runs = { 0 };
	struct gui_motion a = { 0 }, b = { 0 };
	unsigned int n;

	gui_motion_to(&a, 1000, 300, count_ticks, &ends);
	CHECK(gui_motion_run(&b, count_ticks, &runs));
	turns_for(100);
	CHECK(ends.n > 0 && runs.n > 0);
	CHECK(gui_motion_busy());
	gui_motion_hold(true);
	CHECK(!gui_motion_busy());
	n = ends.n + runs.n;
	turns_for(100);
	CHECK_EQ(ends.n + runs.n, n);
	gui_motion_hold(false);
	CHECK(gui_motion_busy());
	n = runs.n;
	turns_for(50);
	CHECK(runs.n > n);
	CHECK(a.value > 700);
	CHECK(lv_tick_elaps((uint32_t)runs.last) < 50);

	/* One comes to its end meanwhile, and that is told */
	gui_motion_hold(true);
	n = runs.n;
	turns_for(200);
	CHECK_EQ(ends.finals, 1);
	CHECK_EQ(a.value, 1000);
	CHECK(!a.active);
	CHECK_EQ(runs.n, n);
	gui_motion_stop(&b);
	gui_motion_to(&a, 0, 300, count_ticks, &ends);
	CHECK(!gui_motion_busy());
	gui_motion_hold(false);
	CHECK(gui_motion_busy());
	gui_motion_stop(&a);
	CHECK(!gui_motion_busy());
}

static void scheduled(void)
{
	int values[17] = { 0 };
	struct gui_motion motion = { 0 };
	CHECK(gui_defer(NULL, values) != 0);
	CHECK(gui_defer(increment, NULL) != 0);
	for (unsigned i = 0; i < 14; i++)
		CHECK_EQ(gui_defer(increment, &values[i]), 0);
	CHECK(gui_defer(increment, &values[14]) != 0);
	CHECK_EQ(gui_schedule(increment, &values[14], true), 0);
	CHECK_EQ(gui_schedule(increment, &values[15], true), 0);
	CHECK(gui_schedule(increment, &values[16], true) != 0);
	CHECK_EQ(gui_defer(replace, values), 0);
	gui_cancel(&values[15]);
	gui_motion_to(&motion, 1000, 400, tick, NULL);
	for (int i = 0; i < 12; i++) {
		gui_step();
		osal_sleep_ms(4);
	}
	CHECK(gui_frame_busy());
	CHECK_EQ(values[14], 1);
	CHECK_EQ(values[15], 0);
	CHECK_EQ(values[0], 0);
	gui_motion_stop(&motion);
	for (int i = 0; i < 48; i++) {
		gui_step();
		osal_sleep_ms(4);
	}
	CHECK_EQ(values[0], 10);
	for (int i = 1; i <= 14; i++)
		CHECK_EQ(values[i], 1);
	CHECK_EQ(values[15], 0);
}

/* A step that takes ms, and queues itself until it has run n times */
struct chain {
	uint32_t ms;
	unsigned n;
};

static void link_step(void *data)
{
	struct chain *c = data;

	osal_sleep_ms(c->ms);
	if (--c->n)
		CHECK_EQ(gui_schedule(link_step, c, true), 0);
}

/* A motion that a step starts */
static void start_motion(void *data)
{
	gui_motion_to(data, 1000, 400, tick, NULL);
}

/* A step that asks for a file and queues itself until it is there */
static struct {
	const char *path;
	unsigned asked;
	enum gui_load rc;
} s_file;

static void ask_file(void *data)
{
	s_file.asked++;
	s_file.rc = gui_preload(data, s_file.path);
	if (s_file.rc == GUI_LOADING)
		CHECK_EQ(gui_schedule(ask_file, data, true), 0);
}

/* Queued steps share a turn: as many as fit before the next frame, one while something moves, and
 * none that would ask the file worker again before it has run */
static void shared_turn(void)
{
	struct chain quick = { 0, 6 }, slow = { CONFIG_LV_DEF_REFR_PERIOD * 3 / 8, 4 };
	struct gui_motion motion = { 0 };
	int values[3] = { 0 };
	unsigned before;

	for (int i = 0; i < 12; i++) {
		gui_step();
		osal_sleep_ms(4);
	}
	CHECK(!gui_frame_busy());
	CHECK(gui_preload_settled());

	/* Six steps that take no time: one turn */
	CHECK_EQ(gui_schedule(link_step, &quick, true), 0);
	gui_step();
	CHECK_EQ(quick.n, 0);

	/* Four of 3/8 of the refresh period: a third would end past it, so two at most each turn */
	CHECK_EQ(gui_schedule(link_step, &slow, true), 0);
	for (int i = 0; slow.n && i < 8; i++) {
		before = slow.n;
		gui_step();
		CHECK(before - slow.n <= 2);
		osal_sleep_ms(1);
	}
	CHECK_EQ(slow.n, 0);

	/* The motion a step starts gets its frame before the steps after it, which then go one a
	 * turn */
	CHECK_EQ(gui_schedule(start_motion, &motion, true), 0);
	for (int i = 0; i < 3; i++)
		CHECK_EQ(gui_schedule(increment, &values[i], true), 0);
	gui_step();
	CHECK(gui_motion_busy());
	CHECK_EQ(values[0], 0);
	for (int i = 0; i < 24; i++) {
		int sum = values[0] + values[1] + values[2];

		gui_step();
		CHECK(values[0] + values[1] + values[2] <= sum + 1);
		osal_sleep_ms(4);
	}
	CHECK_EQ(values[2], 1);
	gui_motion_stop(&motion);

	/* A file: asked for once a turn, so that the worker gets to read it */
	s_file.path = "S:test/xml/v2_default.xml";
	CHECK_EQ(gui_schedule(ask_file, &s_file, true), 0);
	gui_step();
	CHECK_EQ(s_file.asked, 1);
	for (int i = 0; s_file.rc == GUI_LOADING && i < 400; i++) {
		before = s_file.asked;
		gui_step();
		CHECK(s_file.asked <= before + 1);
		osal_sleep_ms(2);
	}
	CHECK_EQ(s_file.rc, GUI_READY);
	gui_preload_release(&s_file);
}

/* A motion that changes all of the screen, on a panel that keeps LVGL waiting for so long that no
 * turn has room for anything else. An input comes with each frame, if there is one */
static lv_indev_t *s_input;

static void fill(void *data, int32_t p, bool final)
{
	repaint(data, p, final);
	osal_sleep_ms(CONFIG_LV_DEF_REFR_PERIOD);
	if (s_input)
		gui_input_ready(s_input);
}

static void read_nothing(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	data->state = LV_INDEV_STATE_RELEASED;
}

/* When each step of a chain ran, and how long each takes */
static struct {
	unsigned n;
	uint32_t at[5], takes;
} s_steps;

static void step_starved(void *data)
{
	if (s_steps.n < 5)
		s_steps.at[s_steps.n] = osal_time_ms();
	if (s_steps.takes)
		osal_sleep_ms(s_steps.takes);
	if (++s_steps.n < 5)
		CHECK_EQ(gui_schedule(step_starved, data, true), 0);
}

/* Visible steps run all the same, a long one after every other frame or so and short ones together,
 * not before an input; what can wait does */
static void starved(void)
{
	const uint32_t scan = CONFIG_LV_DEF_REFR_PERIOD;
	struct gui_motion motion = { 0 };
	int deferred = 0;
	uint32_t last;

	CHECK(gui_motion_run(&motion, fill, NULL));
	turns_for(4 * scan);
	CHECK_EQ(gui_defer(increment, &deferred), 0);
	last = osal_time_ms();
	s_steps.takes = scan / 2;
	CHECK_EQ(gui_schedule(step_starved, &s_steps, true), 0);
	turns_for(30 * scan);
	CHECK_EQ(s_steps.n, 5);
	for (unsigned i = 0; i < LV_MIN(s_steps.n, 5); i++) {
		/* Asked for within a frame, and run after one */
		CHECK(s_steps.at[i] - last >= 2 * scan);
		CHECK(s_steps.at[i] - last <= 5 * scan);
		last = s_steps.at[i];
	}
	CHECK_EQ(deferred, 0);

	s_steps.n = s_steps.takes = 0;
	CHECK_EQ(gui_schedule(step_starved, &s_steps, true), 0);
	turns_for(10 * scan);
	CHECK_EQ(s_steps.n, 5);
	CHECK(s_steps.at[4] - s_steps.at[0] < scan);
	CHECK_EQ(deferred, 0);

	s_input = lv_indev_create();
	lv_indev_set_type(s_input, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(s_input, read_nothing);
	lv_indev_set_mode(s_input, LV_INDEV_MODE_EVENT);
	gui_step();
	s_steps.n = 0;
	CHECK_EQ(gui_schedule(step_starved, &s_steps, true), 0);
	turns_for(10 * scan);
	CHECK_EQ(s_steps.n, 0);
	lv_indev_delete(s_input);
	s_input = NULL;
	turns_for(30 * scan);
	CHECK_EQ(s_steps.n, 5);
	CHECK_EQ(deferred, 0);
	gui_motion_stop(&motion);
	turns_for(4 * scan);
	CHECK_EQ(deferred, 1);
}

void test_frame(void)
{
	lv_display_t *disp = lv_display_get_default();
	unsigned int frames, refreshes;

	lv_display_add_event_cb(disp, on_refresh, LV_EVENT_REFR_READY, NULL);
	CHECK_EQ(gui_after_frame(NULL, NULL), -1);

	/* Something to draw: they run once it is drawn, in order, not before */
	lv_obj_invalidate(lv_screen_active());
	frames = frames_drawn();
	CHECK_EQ(gui_after_frame(note, (void *)0), 0);
	CHECK_EQ(gui_after_frame(note, (void *)1), 0);
	CHECK_EQ(s_ran.n, 0);
	until_ran(2);
	CHECK_EQ(s_ran.order[0], 0);
	CHECK_EQ(s_ran.order[1], 1);
	CHECK_EQ(s_ran.frames, frames + 1);

	/* Nothing to draw: a refresh comes all the same, and they run as it ends */
	s_ran.n = 0;
	frames = frames_drawn();
	refreshes = s_refreshes;
	CHECK_EQ(gui_after_frame(note, (void *)0), 0);
	until_ran(1);
	CHECK_EQ(s_ran.frames, frames);
	CHECK_EQ(s_ran.refreshes, refreshes);

	/* One added as they run waits for the refresh after */
	s_ran.n = 0;
	refreshes = s_refreshes;
	CHECK_EQ(gui_after_frame(again, (void *)1), 0);
	until_ran(2);
	CHECK_EQ(s_ran.order[0], 1);
	CHECK_EQ(s_ran.order[1], 2);
	CHECK_EQ(s_ran.refreshes, refreshes + 1);

	lv_display_remove_event_cb_with_user_data(disp, on_refresh, NULL);
	stepped(true);
	stepped(false);
	untargeted();
	stands_still();
	scheduled();
	shared_turn();
	starved();
}
