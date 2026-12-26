// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: how the content of an element that scrolls moves (loader/scroller.h), under a crown
 * whose four contacts come 8 ms apart at each detent, and under a finger. Past an end it gives less
 * and less, the same for both, and comes back to the end by itself, exactly, however it is let go
 * of: by a lift, by a throw that runs into the end, by a gesture that takes the finger away. Within
 * the content a finger's scroll is LVGL's. What is felt belongs to what is seen.
 */
#include "harness.h"

#include "gui/compositor.h"
#include "gui/crown.h"
#include "gui/follow.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "loader/loader.h"
#include "loader/scroller.h"
#include "screen/pointer.h"
#include "src/stdlib/builtin/lv_tlsf.h"

#include <stdlib.h>
#include <string.h>

/* 500 px of content in 200 px, but for the row and the others that say so */
#define PAGE  "S:test/xml/indicator.xml"
#define ROW   "S:test/xml/indicator_row.xml"
#define FITS  "S:test/xml/indicator_fits.xml"
#define STIFF "S:test/xml/scroller_stiff.xml"
#define SNAP  "S:test/xml/scroller_snap.xml"
#define PAGES "S:test/xml/scroller_pages.xml"
#define LONG  "S:test/xml/indicator_long.xml"

#define CONTACT_MS 8
#define SEEN	   1024
/* The longest a content takes back from past an end, seen by a test whose turns are 5 ms apart */
#define BACK_MS	 400
#define SLACK_MS 60
#define PULSES	 64

static struct gui_pointer *s_pointer;
static lv_indev_t *s_indev;
static uint32_t s_rest;

/* The page of a check, what scrolls on it, and which way */
static struct {
	const char *name;
	lv_obj_t *page, *obj;
	bool across;
} s_on;

/* Where the content has been, and when; and the pulses meanwhile */
static struct {
	int32_t at[SEEN];
	uint32_t when[SEEN];
	unsigned n;
	uint32_t pulse[PULSES];
	bool edge[PULSES];
	unsigned pulses;
} s_seen;

static bool open(const char *name, const char *path, const char *id, bool across)
{
	CHECK_EQ(test_component(name, path), 0);
	s_on.name = name;
	s_on.page = loader_create(lv_screen_active(), name);
	s_on.obj = s_on.page ? lv_obj_find_by_name(s_on.page, id) : NULL;
	s_on.across = across;
	CHECK(s_on.obj != NULL);
	if (s_on.obj) {
		lv_obj_update_layout(s_on.obj);
		return true;
	}
	if (s_on.page)
		lv_obj_delete(s_on.page);
	loader_component_drop(name);
	return false;
}

static void shut(void)
{
	lv_obj_delete(s_on.page);
	loader_component_drop(s_on.name);
}

static int32_t at(void)
{
	return scroller_position(s_on.obj, s_on.across);
}

static int32_t most(void)
{
	return scroller_limit(s_on.obj, s_on.across);
}

/* How far it is past an end */
static int32_t past(void)
{
	return at() < 0 ? -at() : LV_MAX(at() - most(), 0);
}

static int32_t view(void)
{
	return s_on.across ? lv_obj_get_width(s_on.obj) : lv_obj_get_height(s_on.obj);
}

/* Where something taken d px past an end is seen */
static int32_t gives(int32_t d)
{
	int32_t range = view() / SCROLLER_STRETCH;

	return d * range / (range + d);
}

static void to(int32_t place)
{
	if (s_on.across)
		lv_obj_scroll_to_x(s_on.obj, place, LV_ANIM_OFF);
	else
		lv_obj_scroll_to_y(s_on.obj, place, LV_ANIM_OFF);
}

static void look(void)
{
	int32_t now = at();

	if (s_seen.n && s_seen.at[s_seen.n - 1] == now)
		return;
	if (s_seen.n == SEEN)
		return;
	s_seen.at[s_seen.n] = now;
	s_seen.when[s_seen.n++] = osal_time_ms();
}

static void watch(void)
{
	uint32_t drop[PULSES];

	dc_exec_run(gui_dc_exec());
	(void)test_pulses(drop, NULL, PULSES);
	s_seen.n = 0;
	look();
}

static void watched(void)
{
	dc_exec_run(gui_dc_exec());
	s_seen.pulses = test_pulses(s_seen.pulse, s_seen.edge, PULSES);
}

/* The gui's turns for so long */
static void run_for(uint32_t ms)
{
	uint32_t from = osal_time_ms();

	while (osal_time_ms() - from < ms) {
		osal_sleep_ms(4);
		gui_step();
		look();
	}
}

/* Until nothing moves the content, which is not for the indicator to say */
static void settle(void)
{
	uint32_t quiet = osal_time_ms(), from = quiet;
	unsigned n = s_seen.n;

	while (osal_time_ms() - quiet < 260 && osal_time_ms() - from < 4000) {
		run_for(10);
		if (s_seen.n != n || lv_obj_is_scrolling(s_on.obj))
			quiet = osal_time_ms();
		n = s_seen.n;
	}
	CHECK(!gui_motion_busy());
}

/* So many contacts of the crown, four to a detent, a detent each every ms; then so much longer */
static void turn(int contacts, uint32_t every, uint32_t after)
{
	int way = contacts > 0 ? 1 : -1;
	uint32_t from = osal_time_ms();

	for (int i = 0; i < contacts * way;) {
		uint32_t t = osal_time_ms() - from;
		int phases = 0;

		for (; i < contacts * way &&
		       t >= (uint32_t)(i / 4) * every + (uint32_t)(i % 4) * CONTACT_MS;
		     i++)
			phases += way;
		if (phases)
			CHECK(gui_crown_turn(s_on.page, 0, phases));
		run_for(4);
	}
	run_for(after);
}

static void point(int32_t along, bool down)
{
	lv_area_t a;
	int32_t x, y;

	lv_obj_get_coords(s_on.obj, &a);
	x = (a.x1 + a.x2) / 2 + (s_on.across ? along : 0);
	y = (a.y1 + a.y2) / 2 + (s_on.across ? 0 : along);
	gui_pointer_report(s_pointer, x, y, down);
	lv_indev_read(s_indev);
	look();
}

/* A finger that goes from a place along the content to another in steps, one report each */
static void drag(int32_t from, int32_t end, int32_t step)
{
	int32_t way = end > from ? 1 : -1;

	point(from, true);
	while (from != end) {
		from += way * LV_MIN(step, abs(end - from));
		run_for(CONTACT_MS);
		point(from, true);
	}
}

/* From the farthest it was seen, how long it took to be where it is */
static uint32_t took_back(void)
{
	int32_t end = at(), far = 0;
	unsigned last = 0;

	for (unsigned i = 0; i < s_seen.n; i++) {
		if (abs(s_seen.at[i] - end) >= far) {
			far = abs(s_seen.at[i] - end);
			last = i;
		}
	}
	return s_seen.n ? s_seen.when[s_seen.n - 1] - s_seen.when[last] : 0;
}

/* The farthest past an end since the last look; every place since was so far at least, and none
 * past the other end */
static int32_t farthest(int end)
{
	int32_t far = 0, limit = most();

	for (unsigned i = 0; i < s_seen.n; i++) {
		int32_t over = end > 0 ? s_seen.at[i] - limit : -s_seen.at[i];

		far = LV_MAX(far, over);
	}
	return far;
}

/* Once it was past the end it came back to it and no farther */
static bool only_back(int end)
{
	int32_t limit = most();
	bool out = false;

	for (unsigned i = 0; i < s_seen.n; i++) {
		int32_t over = end > 0 ? s_seen.at[i] - limit : -s_seen.at[i];

		out = out || over > 0;
		if (out && over < 0)
			return false;
	}
	return out;
}

/* Everything is as it was before anything moved */
static void check_rest(int32_t where)
{
	CHECK_EQ(at(), where);
	CHECK(!gui_motion_busy());
	CHECK(lv_indev_get_scroll_obj(s_indev) != s_on.obj);
	CHECK(lv_obj_is_scroll_momentum(s_on.obj));
}

/* The crown past both ends, a detent and then many: farther, but never as far as it was turned, nor
 * more than it gives; there for as long as the turn goes on, and then back */
static void check_crown_ends(const char *path, const char *id, bool across)
{
	if (!open("t_scroller", path, id, across))
		return;
	for (int end = -1; end <= 1; end += 2) {
		int32_t limit = end > 0 ? most() : 0, first, range = view() / SCROLLER_STRETCH;

		to(limit);
		settle();
		watch();
		turn(4 * end, 100, 0);
		settle();
		first = farthest(end);
		CHECK(first > 20 && first <= gives(56));
		CHECK(only_back(end));
		check_rest(limit);

		watch();
		turn(24 * end, 100, 0);
		CHECK(past() > first);
		CHECK_EQ(past(), farthest(end));
		settle();
		CHECK(farthest(end) > first && farthest(end) < range);
		CHECK(only_back(end));
		CHECK(took_back() <= BACK_MS + SLACK_MS);
		check_rest(limit);

		/* Turned back meanwhile, the content comes in with the first contact, not after as
		 * many as took it out */
		turn(24 * end, 100, 0);
		CHECK(past() > 0);
		turn(-4 * end, 100, 0);
		settle();
		CHECK_EQ(at(), limit - end * 56);
	}
	shut();
}

/* A finger past both ends: at every report the content is where the curve has it, also for a
 * finger too slow for LVGL to take notice; it stays there under the finger and comes back at the
 * lift */
static void check_finger_ends(const char *path, const char *id, bool across)
{
	if (!open("t_scroller", path, id, across))
		return;
	for (int end = -1; end <= 1; end += 2) {
		int32_t limit = end > 0 ? most() : 0, way = 0, held;

		to(limit);
		settle();
		watch();
		point(0, true);
		for (int i = 1; i <= 6; i++) {
			run_for(CONTACT_MS);
			point(-end * 12 * i, true);
			way = 12 * i;
			CHECK(LV_ABS(past() - gives(way)) <= 1);
		}
		held = past();
		for (int i = 1; i <= 20; i++) {
			run_for(17);
			point(-end * (way + i), true);
			CHECK(past() >= held);
			held = past();
		}
		run_for(40);
		CHECK(LV_ABS(past() - gives(way + 20)) <= 1);
		held = at();
		run_for(300);
		CHECK_EQ(at(), held);
		/* Back towards the end it takes the way it took out, and through it goes on as LVGL
		 * has it */
		point(-end * way, true);
		CHECK(LV_ABS(past() - gives(way)) <= 1);
		point(-end * (way + 20), true);
		watch();
		point(-end * (way + 20), false);
		settle();
		CHECK(only_back(end));
		CHECK(took_back() <= BACK_MS + SLACK_MS);
		check_rest(limit);

		/* In one touch out and in again: within the content it follows the finger 1 to 1 */
		drag(0, -end * 48, 12);
		drag(-end * 48, end * 36, 12);
		CHECK_EQ(past(), 0);
		CHECK_EQ(at(), limit - end * 36);
		run_for(100);
		point(end * 36, false);
		settle();
		check_rest(at());
		CHECK_EQ(past(), 0);
	}
	shut();
}

/* A throw that runs into an end goes past it by its speed, at most half of what the end gives, and
 * comes back; one that does not is LVGL's to its end */
static void check_throw(void)
{
	int32_t limit, slow, fast;

	if (!open("t_scroller", PAGE, "list", false))
		return;
	limit = most();
	to(limit - 90);
	settle();
	watch();
	drag(0, -60, 10);
	point(-60, false);
	settle();
	slow = farthest(1);
	CHECK(slow > 0 && slow < view() / SCROLLER_STRETCH);
	CHECK(only_back(1));
	CHECK(took_back() <= BACK_MS + SLACK_MS);
	check_rest(limit);

	to(limit - 90);
	settle();
	watch();
	drag(0, -88, 22);
	point(-88, false);
	settle();
	fast = farthest(1);
	CHECK(fast > slow && fast < view() / SCROLLER_STRETCH);
	check_rest(limit);
	shut();

	if (!open("t_scroller", LONG, "long", false))
		return;
	to(4000);
	settle();
	watch();
	drag(0, -60, 10);
	point(-60, false);
	settle();
	/* On from where the finger left it, and to rest */
	CHECK(at() > 4060 && at() < 5500);
	check_rest(at());
	shut();
}

/* On its way back the content is caught by another finger where it is, without a jump, and by the
 * crown, which goes on from the end */
static void check_caught(void)
{
	int32_t limit, was;

	if (!open("t_scroller", PAGE, "list", false))
		return;
	limit = most();
	to(limit);
	drag(0, -80, 10);
	run_for(100);
	point(-80, false);
	run_for(50);
	was = past();
	CHECK(was > 5);
	point(0, true);
	point(-14, true);
	/* What the finger has moved it on, and what it came back before that */
	CHECK(abs(past() - was) <= 14);
	run_for(60);
	was = past();
	run_for(120);
	CHECK_EQ(past(), was);
	point(-14, false);
	settle();
	check_rest(limit);

	drag(0, -80, 10);
	run_for(100);
	point(-80, false);
	run_for(50);
	CHECK(past() > 5);
	turn(-4, 100, 0);
	settle();
	check_rest(limit - 56);
	shut();
}

/* A gesture that takes the finger away from the content, which LVGL tells nobody of, and a page
 * that goes with its content out, in motion or in a finger's hold */
static void check_taken(void)
{
	lv_mem_monitor_t before, after;
	size_t split = lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead();

	if (!open("t_scroller", PAGE, "list", false))
		return;
	drag(0, 80, 10);
	CHECK(past() > 0);
	watch();
	lv_indev_reset(s_indev, NULL);
	lv_indev_wait_release(s_indev);
	settle();
	CHECK_EQ(at(), 0);
	CHECK(!gui_motion_busy());
	point(80, false);
	/* The next finger finds LVGL's throw as it was */
	drag(0, -60, 10);
	point(-60, false);
	settle();
	CHECK(at() > 60);
	check_rest(at());
	shut();

	for (int i = 0; i < 9; i++) {
		if (i == 3)
			lv_mem_monitor(&before);
		if (!open("t_scroller", PAGE, "list", false))
			return;
		if (i % 3 == 0) {
			turn(-8, 100, 0);
		} else {
			drag(0, 80, 10);
			if (i % 3 == 1)
				point(80, false);
			run_for(20);
		}
		CHECK(gui_motion_busy());
		shut();
		CHECK(!gui_motion_busy());
		point(80, false);
		run_for(40);
	}
	lv_mem_monitor(&after);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK(before.free_size < after.free_size + split);
}

/* elastic="false": both ends hold, for the crown and for a finger, and the crown feels them */
static void check_stiff(void)
{
	if (!open("t_scroller", STIFF, "list", false))
		return;
	for (int end = -1; end <= 1; end += 2) {
		int32_t limit = end > 0 ? most() : 0;

		to(limit - end * 100);
		settle();
		watch();
		turn(end * 24, 60, 0);
		settle();
		watched();
		CHECK_EQ(farthest(end), 0);
		check_rest(limit);
		CHECK(s_seen.pulses > 0 && s_seen.edge[s_seen.pulses - 1]);
		watch();
		drag(0, -end * 80, 10);
		run_for(40);
		CHECK_EQ(at(), limit);
		point(-end * 80, false);
		settle();
		CHECK_EQ(farthest(end), 0);
		check_rest(limit);
	}
	shut();
}

/* Content that changes while it is past its end: where a child has gone LVGL lays the rest out
 * within its ends, and it stays out all the same until it is let go of, then ends at the end there
 * is now */
static void check_resized(void)
{
	lv_obj_t *last;
	int32_t limit;

	if (!open("t_scroller", PAGE, "list", false))
		return;
	last = lv_obj_get_child(s_on.obj, -1);
	for (int crown = 0; crown < 2; crown++) {
		to(LV_COORD_MAX);
		settle();
		if (crown)
			turn(8, 100, 20);
		else
			drag(0, -60, 10);
		CHECK(past() > 0);
		lv_obj_set_height(lv_obj_create(s_on.obj), 5);
		lv_obj_update_layout(s_on.obj);
		CHECK(past() > 0);
		lv_obj_delete(lv_obj_get_child(s_on.obj, -1));
		lv_obj_update_layout(s_on.obj);
		CHECK(past() > 0);
		run_for(20);
		CHECK(past() > 0);
		for (int32_t by = -10; by <= 10; by += 20) {
			lv_obj_set_height(last, 100 + by);
			lv_obj_update_layout(s_on.obj);
			CHECK(past() > 0);
			run_for(20);
			CHECK(past() > 0);
		}
		lv_obj_set_height(last, 60);
		lv_obj_update_layout(s_on.obj);
		limit = most();
		if (!crown)
			point(-60, false);
		settle();
		CHECK_EQ(most(), limit);
		check_rest(limit);
		lv_obj_set_height(last, 100);
		lv_obj_update_layout(s_on.obj);
	}
	shut();
}

/* Content that fits gives to the crown, as both of its ends are where it is; a finger is LVGL's,
 * which finds nothing to scroll */
static void check_fits(void)
{
	if (!open("t_scroller", FITS, "list", false))
		return;
	CHECK_EQ(most(), 0);
	for (int end = -1; end <= 1; end += 2) {
		watch();
		turn(end * 8, 100, 0);
		settle();
		CHECK(farthest(end) > 20);
		CHECK(only_back(end));
		check_rest(0);
	}
	watch();
	drag(0, -80, 10);
	point(-80, false);
	settle();
	CHECK_EQ(s_seen.n, 1);
	shut();
}

/* An item snap: the content goes along with each contact, and once the turn is over the child that
 * is nearest to the start goes there */
static void check_snap(void)
{
	static const int32_t starts[] = { 0, 60, 160, 240 };
	/* The children that so many contacts end at; the last start is as far as the content
	 * goes */
	static const uint8_t ends[] = { 0, 0, 1, 1, 1, 1, 2, 2, 2 };

	if (!open("t_scroller", SNAP, "list", false))
		return;
	CHECK_EQ(most(), 320);
	for (int contacts = 1; contacts <= 8; contacts++) {
		to(0);
		settle();
		watch();
		turn(contacts, 100, 60);
		CHECK(at() > 0);
		settle();
		check_rest(starts[ends[contacts]]);
	}
	/* Whichever way, and past both ends */
	to(240);
	settle();
	turn(-4, 100, 0);
	settle();
	check_rest(160);
	turn(-1, 100, 0);
	settle();
	check_rest(160);
	watch();
	turn(40, 60, 0);
	settle();
	CHECK(farthest(1) > 0 && only_back(1));
	check_rest(320);
	watch();
	turn(-40, 60, 0);
	settle();
	CHECK(farthest(-1) > 0 && only_back(-1));
	check_rest(0);
	shut();
}

/* Pages one above the other, as high as what scrolls them: a finger leaves it at one, however fast
 * it goes the next one at most, and the crown goes from page to page over the same way */
static void check_pages(void)
{
	static const struct {
		int32_t start, from, to, step, rests, end;
	} drags[] = {
		/* A flick, and the hardest there is room for: one page */
		{ 0, 20, -40, 20, 0, 200 },
		{ 0, 90, -90, 45, 0, 200 },
		{ 400, -90, 90, 45, 0, 200 },
		/* A short way and still: back; a long one goes on */
		{ 200, 0, -40, 4, 200, 200 },
		{ 200, 0, 40, 4, 200, 200 },
		{ 0, 90, -60, 6, 200, 200 },
		{ 400, -60, 90, 6, 200, 200 },
		/* Out of either end and back */
		{ 0, -40, 40, 20, 0, 0 },
		{ 400, 40, -40, 20, 0, 400 },
	};

	if (!open("t_scroller", PAGES, "pages", false))
		return;
	CHECK_EQ(most(), 400);
	for (size_t i = 0; i < sizeof(drags) / sizeof(drags[0]); i++) {
		to(drags[i].start);
		settle();
		drag(drags[i].from, drags[i].to, drags[i].step);
		if (drags[i].rests)
			run_for((uint32_t)drags[i].rests);
		point(drags[i].to, false);
		settle();
		if (at() != drags[i].end)
			printf("  drag %u\n", (unsigned)i);
		check_rest(drags[i].end);
	}
	/* A detent is a page */
	to(0);
	settle();
	turn(4, 100, 0);
	settle();
	check_rest(200);
	turn(4, 100, 0);
	settle();
	check_rest(400);
	turn(-8, 200, 0);
	settle();
	check_rest(0);
	/* The crown takes over from a flick that is on its way, and a finger from the crown: on a
	 * page in the end, whoever was the last */
	for (int late = 20; late <= 200; late += 60) {
		to(0);
		settle();
		drag(20, -40, 20);
		point(-40, false);
		run_for((uint32_t)late);
		turn(4, 100, 0);
		settle();
		if (at() != 200 && at() != 400)
			printf("  %d ms: %d\n", late, (int)at());
		CHECK(at() == 200 || at() == 400);
		to(0);
		settle();
		turn(4, 100, (uint32_t)late);
		drag(20, -40, 20);
		point(-40, false);
		settle();
		if (at() != 200 && at() != 400)
			printf("  %d ms: %d\n", late, (int)at());
		CHECK(at() == 200 || at() == 400);
	}
	shut();
}

/* A turn may be so slow that the content rests before the next contact comes: the picture of the
 * list (gui/scroll.h) is still there then, and goes after the last. So it is as the content is past
 * an end and comes back */
static void check_picture(void)
{
	uint32_t from;

	if (!open("t_scroller", PAGE, "list", false))
		return;
	/* Drawn, as it is on the screen */
	run_for(100);
	for (int i = 0; i < 3; i++) {
		CHECK_EQ(gui_surface_bytes(), 0);
		watch();
		from = osal_time_ms();
		/* A quarter of a detent, which is soon there */
		turn(1, 400, 80);
		while (osal_time_ms() - from < GUI_FOLLOW_OVER_MS - 10) {
			CHECK(gui_surface_bytes() > 0);
			run_for(5);
		}
		/* It has rested for much longer than a picture is kept otherwise, 120 ms */
		CHECK(s_seen.n > 1);
		CHECK(osal_time_ms() - s_seen.when[s_seen.n - 1] > 200);
		run_for(900);
	}
	CHECK_EQ(gui_surface_bytes(), 0);
	to(most());
	settle();
	turn(8, 100, 0);
	CHECK(past() > 0 && gui_surface_bytes() > 0);
	shut();
	CHECK_EQ(gui_surface_bytes(), 0);
}

/* The first time the content is so far, in ms, or 0 */
static uint32_t reached(int32_t place, bool down)
{
	for (unsigned i = 1; i < s_seen.n; i++) {
		if (down ? s_seen.at[i] >= place : s_seen.at[i] <= place)
			return s_seen.when[i];
	}
	return 0;
}

/* A pulse for each detent the content moves, as it is halfway through it, less what the motor takes
 * to start; none so close before an end that the end's would be lost; and that one as the content
 * gets there. The same slowly and fast, and none under a finger */
static void check_felt(void)
{
	static const uint32_t every[] = { 250, 100, 60 };

	if (!open("t_scroller", PAGE, "list", false))
		return;
	for (unsigned i = 0; i < DC_ARRAY_SIZE(every); i++) {
		unsigned passed = 0;

		to(0);
		settle();
		/* A detent there and back, so that marks count from the start */
		turn(4, 100, 0);
		settle();
		turn(-4, 100, 0);
		settle();
		watch();
		turn(40, every[i], 0);
		settle();
		watched();
		CHECK(s_seen.pulses > 2);
		for (unsigned k = 0; k < s_seen.pulses; k++) {
			uint32_t nearest = UINT32_MAX, seen;

			if (k)
				CHECK(s_seen.pulse[k] - s_seen.pulse[k - 1] >=
				      CONFIG_JANUS_GUI_TICK_GAP_MS);
			CHECK_EQ(s_seen.edge[k], k == s_seen.pulses - 1);
			if (s_seen.edge[k]) {
				seen = reached(most() - 1, true);
				nearest = (uint32_t)abs((int)(seen - s_seen.pulse[k]));
			}
			for (int32_t mark = 28; !s_seen.edge[k] && mark < most(); mark += 56) {
				seen = reached(mark, true);
				nearest = LV_MIN(nearest,
						 (uint32_t)abs((int)(seen - s_seen.pulse[k])));
			}
			CHECK(nearest <= CONFIG_JANUS_GUI_TICK_LEAD_MS + 35);
		}
		for (int32_t mark = 28; mark < most(); mark += 56)
			passed++;
		CHECK(s_seen.pulses <= passed + 1);
		/* Slowly all of them are felt, but one that the end's is too close to */
		if (!i)
			CHECK(s_seen.pulses + 1 >= passed);
	}
	/* So many contacts at once that the content is at its end before a motor has done with the
	 * first pulse: the end is felt all the same, and as a pulse of its own */
	for (int from = 0; from <= 160; from += 20) {
		int contacts = from % 40 ? 80 : (most() - from) / 14 + 3;

		to(from);
		settle();
		watch();
		CHECK(gui_crown_turn(s_on.page, contacts / 4, contacts));
		settle();
		watched();
		CHECK(s_seen.pulses > 0 && s_seen.edge[s_seen.pulses - 1]);
		CHECK(farthest(1) > 0 && only_back(1));
		for (unsigned k = 1; k < s_seen.pulses; k++)
			CHECK(s_seen.pulse[k] - s_seen.pulse[k - 1] >=
			      CONFIG_JANUS_GUI_TICK_GAP_MS);
	}
	/* A finger on the content is not felt: in strokes from end to end, held past one or thrown
	 * there. The next turn against that end is */
	to(0);
	settle();
	watch();
	for (int k = 0; k < 3; k++) {
		drag(80, -80, 5);
		run_for(80);
		point(-80, false);
		run_for(20);
	}
	settle();
	watched();
	CHECK(farthest(1) > 0);
	CHECK_EQ(s_seen.pulses, 0);
	for (int thrown = 0; thrown < 2; thrown++) {
		to(most() - 30);
		settle();
		watch();
		point(0, true);
		point(-29, true);
		run_for(CONTACT_MS);
		point(-75, true);
		if (thrown)
			point(-75, false);
		run_for(200);
		point(-75, false);
		settle();
		watched();
		CHECK_EQ(s_seen.pulses, 0);
		check_rest(most());
		watch();
		turn(8, 60, 0);
		settle();
		watched();
		CHECK(s_seen.pulses == 1 && s_seen.edge[0]);
	}
	/* Of a finger that has the content a turn takes nothing */
	to(100);
	settle();
	drag(0, -20, 10);
	run_for(30);
	watch();
	turn(8, 60, 200);
	CHECK_EQ(s_seen.n, 1);
	point(-20, false);
	settle();
	shut();

	/* What the crown does not turn is not felt */
	if (!open("t_scroller", LONG, "long", false))
		return;
	watch();
	drag(0, -80, 5);
	drag(0, 80, 5);
	point(80, false);
	settle();
	watched();
	CHECK_EQ(s_seen.pulses, 0);
	shut();
}

void test_scroller(void)
{
	s_pointer = gui_pointer_create(lv_display_get_default());
	s_indev = s_pointer ? gui_pointer_indev(s_pointer) : NULL;
	CHECK(s_indev != NULL);
	if (!s_indev)
		return;
	s_rest = lv_anim_count_running();
	check_crown_ends(PAGE, "list", false);
	check_crown_ends(ROW, "row", true);
	check_finger_ends(PAGE, "list", false);
	check_finger_ends(ROW, "row", true);
	check_throw();
	check_caught();
	check_taken();
	check_stiff();
	check_resized();
	check_fits();
	check_snap();
	check_pages();
	check_picture();
	check_felt();
	CHECK_EQ(lv_anim_count_running(), s_rest);
}
