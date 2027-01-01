// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the sheet, a screen that comes up over another one on a spring and goes down again.
 * Each frame is read back from the screen that is loaded: a column tells where the edge is, and
 * every pixel is one of the two pictures' at its place, the lower one's as dark as the sheet's
 * place says.
 */
#include "harness.h"

#include "compositor/still.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/transition.h"
#include "trace/ui.h"

#include <string.h>

#define SIDE   240
#define RADIUS 40
/* The spring's way over the whole height, and a frame more or less */
#define SHORTEST_MS 300
#define LONGEST_MS  480
#define FRAME_MS    CONFIG_LV_DEF_REFR_PERIOD
/* The screen under the sheet is black with so much of it free, and has its light from half on */
#define DARK 24

static struct {
	int n;
	bool completed;
	void *user;
} s_done;

static void on_done(void *user, bool completed)
{
	s_done.n++;
	s_done.completed = completed;
	s_done.user = user;
}

/* What LVGL was told to draw again since the last look, from the top of it. While it draws it asks
 * the size of a part of the buffer with the same event */
static int32_t s_top;
static bool s_draws;

static void on_display(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_RENDER_START || code == LV_EVENT_RENDER_READY)
		s_draws = code == LV_EVENT_RENDER_START;
	else if (code == LV_EVENT_INVALIDATE_AREA && !s_draws)
		s_top = LV_MIN(s_top, ((const lv_area_t *)lv_event_get_param(e))->y1);
}

static void run_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* An opaque screen with something in it that tells its rows and columns apart */
static lv_obj_t *screen(uint32_t color)
{
	lv_obj_t *s = lv_obj_create(NULL);

	lv_obj_remove_style_all(s);
	lv_obj_set_style_bg_color(s, lv_color_hex(color), 0);
	lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
	for (int i = 0; i < 6; i++) {
		lv_obj_t *b = lv_obj_create(s);

		lv_obj_remove_style_all(b);
		lv_obj_set_size(b, 30, 14);
		lv_obj_set_pos(b, 20 + 27 * i, 9 + 38 * i);
		lv_obj_set_style_bg_color(b, lv_color_hex(color * 3 + 0x101010 * i), 0);
		lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	}
	return s;
}

/* The light left of the screen under a sheet, in the 32nds that a blend counts in */
static int32_t light(int32_t top)
{
	int32_t opacity = LV_CLAMP(0, top - DARK, SIDE / 2 - DARK) * 255 / (SIDE / 2 - DARK);

	return (opacity + 4) / 8;
}

static uint16_t darker(uint16_t px, int32_t left)
{
	return (uint16_t)(((px >> 11) * left / 32) << 11 | ((px >> 5 & 63) * left / 32) << 5 |
			  (px & 31) * left / 32);
}

static uint16_t at(const lv_draw_buf_t *of, int32_t x, int32_t y)
{
	return *(const uint16_t *)lv_draw_buf_goto_xy(of, x, y);
}

/* Where the sheet's top is on the screen now, SIDE when it is out of sight, -1 if it is in no place
 * with the screen under it as dark as that says. The pixels of the frame are the pictures', a
 * corner's by its round edge apart */
static int32_t edge(const lv_draw_buf_t *sheet, const lv_draw_buf_t *under)
{
	lv_draw_buf_t *shot = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
	const int32_t x = SIDE - RADIUS - 1;
	uint16_t dark[SIDE];
	int32_t top = -1, y = 0;
	int bad = 0;

	CHECK(shot != NULL);
	if (!shot)
		return -1;
	/* The last column of the middle tells them apart */
	while (y < SIDE && top < SIDE) {
		top++;
		for (y = 0; y < SIDE; y++)
			if (at(shot, x, y) !=
			    (y < top ? darker(at(under, x, y), light(top)) : at(sheet, x, y - top)))
				break;
	}
	CHECK_EQ(y, SIDE);
	if (y < SIDE) {
		lv_draw_buf_destroy(shot);
		return -1;
	}
	for (y = 0; y < SIDE; y++) {
		const uint16_t *row = lv_draw_buf_goto_xy(shot, 0, y), *want;
		int32_t round = 0;

		if (y < top) {
			for (int32_t i = 0; i < SIDE; i++)
				dark[i] = darker(at(under, i, y), light(top));
			want = dark;
		} else {
			want = lv_draw_buf_goto_xy(sheet, 0, y - top);
			/* The lower corners come into sight at last, behind the panel's own */
			round = LV_MAX(top + RADIUS - y, y + 1 - (top + SIDE - RADIUS));
			round = top ? LV_MAX(0, round) : 0;
		}
		bad += memcmp(row + round, want + round, (SIDE - 2 * round) * 2) != 0;
		/* Outside a corner's circle the other screen is seen */
		if (y == top && top)
			bad += row[0] != darker(at(under, 0, y), light(top));
	}
	CHECK_EQ(bad, 0);
	lv_draw_buf_destroy(shot);
	return top;
}

static struct {
	lv_obj_t *sheet, *under;
	lv_draw_buf_t *sheet_px, *under_px;
} s;

static int32_t top_now(void)
{
	return edge(s.sheet_px, s.under_px);
}

/* A press: the screen it leads to is there at once, moves with the first frame, does not turn back
 * on its way, and stops in its place */
static void check_way(bool up)
{
	lv_obj_t *to = up ? s.sheet : s.under;
	int n = s_done.n;
	int32_t last = up ? SIDE : 0;
	uint32_t t0 = osal_time_ms(), taken;
	struct tr_run *r = tr_sheet(s.sheet, s.under, up, RADIUS, 0, on_done, &s);

	CHECK(r != NULL && tr_busy());
	CHECK(lv_screen_active() == to);
	CHECK(tr_for(s.sheet) == r && tr_for(s.under) == r);
	/* Nothing a finger does moves it */
	tr_drag(r, TR_ONE / 2);
	tr_release(r, false);
	run_for(FRAME_MS + 5);
	CHECK(up ? top_now() < SIDE : top_now() > 0);
	while (tr_busy() && osal_time_ms() - t0 < 2000) {
		int32_t top = top_now();

		CHECK(up ? top <= last : top >= last);
		CHECK_EQ(s_done.n, n);
		s_top = SIDE;
		run_for(5);
		/* All of it is drawn again as the screen below gets darker or lighter, else only
		 * what is below the edge */
		if (tr_busy()) {
			int32_t drawn = s_top, now = top_now();

			if (light(now) != light(top))
				CHECK_EQ(drawn, 0);
			else
				CHECK(drawn >= LV_MIN(top, now));
		}
		last = top;
	}
	taken = osal_time_ms() - t0;
	CHECK(taken >= SHORTEST_MS && taken <= LONGEST_MS);
	CHECK_EQ(top_now(), up ? 0 : SIDE);
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed && s_done.user == &s);
	CHECK(lv_screen_active() == to);
	CHECK(tr_for(s.sheet) == NULL);
}

/* A press on its way turns it round where it is, with no jump, for the new caller only */
static void check_turned(void)
{
	int n = s_done.n, other = 0;
	int32_t at, now;

	tr_sheet(s.sheet, s.under, true, RADIUS, 0, on_done, &other);
	run_for(140);
	at = top_now();
	CHECK(at > SIDE / 10 && at < SIDE * 9 / 10);
	CHECK(tr_sheet(s.sheet, s.under, false, RADIUS, 0, on_done, &s) != NULL);
	CHECK(lv_screen_active() == s.under);
	now = top_now();
	CHECK_EQ(now, at);
	/* It still has its speed up, which the spring takes from it first */
	run_for(FRAME_MS);
	now = top_now();
	CHECK(now <= at && now > at - SIDE / 5);
	run_for(LONGEST_MS);
	CHECK(!tr_busy());
	CHECK_EQ(top_now(), SIDE);
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed && s_done.user == &s);
	CHECK(lv_screen_active() == s.under);
}

/* The screen under it is black with 24 px of it free, has half its light half-way from there and
 * all of it with half of the screen free: by the place alone, whichever way the finger goes */
static void check_dark(void)
{
	static const struct {
		int32_t top, light;
	} want[] = { { 0, 0 },	 { 12, 0 },   { 24, 0 },   { 36, 4 },	{ 48, 8 },   { 72, 16 },
		     { 96, 24 }, { 120, 32 }, { 180, 32 }, { 239, 32 }, { 120, 32 }, { 72, 16 },
		     { 24, 0 },	 { 96, 24 },  { 48, 8 },   { 0, 0 } };
	const int32_t x = SIDE - RADIUS - 1;
	struct tr_run *r;

	CHECK(lv_screen_active() == s.sheet);
	r = tr_sheet(s.sheet, s.under, false, RADIUS, TR_DRAG, on_done, &s);
	CHECK(r != NULL);
	for (unsigned i = 0; r && i < sizeof(want) / sizeof(want[0]); i++) {
		lv_draw_buf_t *shot;

		tr_drag(r, (want[i].top * TR_ONE + SIDE / 2) / SIDE);
		shot = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
		CHECK(shot != NULL);
		for (int32_t y = 0; shot && y < want[i].top; y += 7)
			CHECK_EQ(at(shot, x, y), darker(at(s.under_px, x, y), want[i].light));
		if (shot)
			lv_draw_buf_destroy(shot);
		CHECK_EQ(top_now(), want[i].top);
	}
	tr_fling(r, false, 0);
	run_for(LONGEST_MS);
	CHECK(!tr_busy() && lv_screen_active() == s.sheet);
}

/* Under a finger it is where the finger has it. Let go, it goes on or back from there */
static void check_drag(void)
{
	int n = s_done.n;
	struct tr_run *r;

	CHECK(lv_screen_active() == s.sheet);
	r = tr_sheet(s.sheet, s.under, false, RADIUS, TR_DRAG, on_done, &s);
	CHECK(r != NULL);
	CHECK_EQ(top_now(), 0);
	tr_drag(r, TR_ONE / 2);
	CHECK_EQ(top_now(), SIDE / 2);
	run_for(200);
	CHECK_EQ(top_now(), SIDE / 2);
	tr_drag(r, TR_ONE / 4);
	CHECK_EQ(top_now(), SIDE / 4);
	CHECK(lv_screen_active() == s.sheet);
	/* Back */
	tr_fling(r, false, 0);
	CHECK(lv_screen_active() == s.sheet && tr_busy());
	run_for(LONGEST_MS);
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 1);
	CHECK(!s_done.completed);
	CHECK_EQ(top_now(), 0);
	/* A finger takes one that is on its way, and it stays */
	tr_sheet(s.sheet, s.under, false, RADIUS, 0, on_done, &s);
	run_for(140);
	{
		int32_t at = top_now();

		r = tr_sheet(s.sheet, s.under, false, RADIUS, TR_DRAG, on_done, &s);
		run_for(100);
		CHECK_EQ(top_now(), at);
		tr_drag(r, TR_ONE / 8);
		CHECK_EQ(top_now(), at + SIDE / 8);
	}
	CHECK_EQ(s_done.n, n + 1);
	/* And lets it go on, at its speed */
	tr_fling(r, true, 4 * TR_ONE);
	CHECK(lv_screen_active() == s.under);
	run_for(200);
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 2);
	CHECK(s_done.completed);
	CHECK_EQ(top_now(), SIDE);
}

/* Whether the still of a screen is that screen as it is, and nothing else */
static void check_still(lv_obj_t *obj)
{
	lv_draw_buf_t *want = lv_snapshot_take(obj, LV_COLOR_FORMAT_RGB565);
	const lv_draw_buf_t *image;
	gui_surface_t still = 0;
	int bad = 0;

	CHECK_EQ(still_share(obj, SIDE, &still), 1);
	image = gui_surface_image(still);
	CHECK(want != NULL && image != NULL);
	for (int32_t y = 0; want && image && y < SIDE; y++)
		bad += memcmp(lv_draw_buf_goto_xy(want, 0, y), lv_draw_buf_goto_xy(image, 0, y),
			      SIDE * 2) != 0;
	CHECK_EQ(bad, 0);
	gui_surface_put(still);
	if (want)
		lv_draw_buf_destroy(want);
}

static void paint(lv_obj_t *const *which, const lv_color_t *color)
{
	for (int i = 0; i < 2; i++) {
		gui_still_changed(which[i]);
		lv_obj_set_style_bg_color(which[i], color[i], 0);
	}
}

/*
 * What changes of the screen that takes the finger, as the sheet goes the rest of its way, shows
 * in the picture of that screen, and nothing else does: the view of both pictures is on the very
 * screen. The two widgets are where that shows the one screen, and the other
 */
static void check_changed(bool goes)
{
	const lv_color_t after[2] = { lv_color_hex(0xf0f0f0), lv_color_hex(0x20f060) };
	lv_obj_t *both[] = { s.sheet, s.under }, *to = both[goes];
	lv_obj_t *which[2] = { lv_obj_get_child(to, 0), lv_obj_get_child(to, 3) };
	lv_draw_buf_t **px = goes ? &s.under_px : &s.sheet_px, *was = *px, *now;
	lv_color_t before[2];
	int32_t top, last;
	struct tr_run *r;

	CHECK(lv_screen_active() == s.sheet && !tr_busy());
	for (int i = 0; i < 2; i++)
		before[i] = lv_obj_get_style_bg_color(which[i], 0);
	paint(which, after);
	now = lv_snapshot_take(to, LV_COLOR_FORMAT_RGB565);
	paint(which, before);
	run_for(50);
	gui_still_pages(both, 2);
	CHECK(now != NULL);
	r = tr_sheet(s.sheet, s.under, false, RADIUS, TR_DRAG, on_done, &s);
	tr_drag(r, TR_ONE / 3);
	last = top_now();
	CHECK_EQ(last, SIDE / 3);
	tr_fling(r, goes, 0);
	run_for(2 * FRAME_MS);
	CHECK(tr_busy());
	paint(which, after);
	*px = now;
	run_for(FRAME_MS + 5);
	CHECK(tr_busy());
	while (tr_busy()) {
		top = top_now();
		CHECK(goes ? top >= last : top <= last);
		last = top;
		run_for(5);
	}
	CHECK_EQ(top_now(), goes ? SIDE : 0);
	check_still(to);
	gui_still_pages(NULL, 0);
	paint(which, before);
	run_for(50);
	*px = was;
	if (now)
		lv_draw_buf_destroy(now);
}

/* A press on the page under it does not wait for the motion, which goes on */
static void check_settled(void)
{
	int n = s_done.n;
	struct tr_run *r = tr_sheet(s.sheet, s.under, false, RADIUS, 0, on_done, &s);
	int32_t at;

	run_for(140);
	at = top_now();
	tr_settle(r);
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed);
	CHECK(tr_for(s.sheet) == NULL && tr_for(s.under) == NULL && tr_busy());
	CHECK_EQ(top_now(), at);
	run_for(40);
	CHECK(top_now() > at && top_now() < SIDE);
	/* And can turn round from there, too */
	CHECK(tr_sheet(s.sheet, s.under, true, RADIUS, 0, on_done, &s) != NULL);
	run_for(LONGEST_MS + 100);
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 2);
	CHECK(lv_screen_active() == s.sheet);
	CHECK_EQ(top_now(), 0);
}

/* What is wanted at once, and what there are no pictures for, is there without a motion */
static void check_at_once(void)
{
	gui_surface_t hog[16];
	unsigned held = 0;
	int n = s_done.n;
	struct tr_run *r;

	tr_sheet(s.sheet, s.under, false, RADIUS, 0, on_done, &s);
	run_for(60);
	tr_finish_all();
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed);
	CHECK_EQ(top_now(), SIDE);

	while (held < 16 && (hog[held] = gui_capture(s.under, LV_COLOR_FORMAT_RGB565)))
		held++;
	CHECK(held > 0 && held < 16);
	CHECK(tr_sheet(s.sheet, s.under, true, RADIUS, 0, on_done, &s) == NULL);
	CHECK_EQ(s_done.n, n + 2);
	CHECK(s_done.completed && !tr_busy());
	CHECK(lv_screen_active() == s.sheet);
	/* A finger has nothing to move, and decides as it lets go */
	r = tr_sheet(s.sheet, s.under, false, RADIUS, TR_DRAG, on_done, &s);
	CHECK(r != NULL);
	tr_drag(r, TR_ONE / 2);
	CHECK(lv_screen_active() == s.sheet);
	CHECK_EQ(top_now(), 0);
	tr_fling(r, true, 0);
	CHECK_EQ(s_done.n, n + 3);
	CHECK(s_done.completed && !tr_busy());
	CHECK(lv_screen_active() == s.under);
	while (held)
		gui_surface_put(hog[--held]);
}

static uint32_t in_us(uint32_t ms)
{
	return ms * 1000;
}

/*
 * A sheet nobody has a picture of yet comes with a finger all the same: it is drawn from the top
 * down, always as far as it is in sight and some rows ahead, also once the finger has let go.
 * top_now() looks at each pixel in sight
 */
static void check_revealed(void)
{
	const size_t row = SIDE * 2;
	struct tr_run *r;
	uint64_t before = 0;
	int n = s_done.n;

	CHECK(lv_screen_active() == s.under);
	ui_trace_init(osal_time_ms, in_us);
	while (gui_still_step(s.under, SIDE) == 0) {
	}
	ui_trace_reset();
	r = tr_sheet(s.sheet, s.under, true, RADIUS, TR_DRAG, on_done, &s);
	CHECK(r != NULL);
	CHECK_EQ(ui_trace_total(UI_CAPTURE_BAND).count + ui_trace_total(UI_SNAPSHOT).count, 0);
	/* Its edge is as far behind a finger as that went down above it */
	CHECK_EQ(tr_behind(r, (lv_point_t){ 10, SIDE - 1 }), 1);
	CHECK_EQ(tr_behind(r, (lv_point_t){ 10, SIDE - 45 }), 45);
	for (int32_t top = SIDE - 10; top > SIDE / 2; top -= 15) {
		uint64_t drawn;

		tr_drag(r, (SIDE - top) * TR_ONE / SIDE);
		CHECK_EQ(top_now(), top);
		drawn = ui_trace_total(UI_CAPTURE_BAND).value;
		/* Something each time, and never much more than is seen */
		CHECK(drawn >= (size_t)(SIDE - top) * row);
		CHECK(drawn - before <= (15 + 32) * row);
		before = drawn;
		run_for(20);
	}
	tr_drag(r, TR_ONE / 10);
	CHECK_EQ(top_now(), SIDE - SIDE / 10);
	tr_fling(r, true, 3 * TR_ONE);
	while (tr_busy()) {
		CHECK(top_now() >= 0);
		run_for(5);
	}
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed && top_now() == 0);
	/* No row twice */
	CHECK(ui_trace_total(UI_CAPTURE_BAND).value <= SIDE * row);
	CHECK_EQ(ui_trace_total(UI_SNAPSHOT).count, 0);

	/* One that goes, or is taken on its way, a finger has where it goes down */
	r = tr_sheet(s.sheet, s.under, false, RADIUS, TR_DRAG, on_done, &s);
	CHECK_EQ(tr_behind(r, (lv_point_t){ 10, 5 }), 0);
	/* What changes of it as it goes is not to be seen any more: no frame waits for that */
	gui_still_changed(s.sheet);
	ui_trace_reset();
	tr_drag(r, TR_ONE / 2);
	CHECK_EQ(top_now(), SIDE / 2);
	CHECK_EQ(ui_trace_total(UI_CAPTURE_BAND).count, 0);
	r = tr_sheet(s.sheet, s.under, true, RADIUS, TR_DRAG, on_done, &s);
	CHECK_EQ(tr_behind(r, (lv_point_t){ 10, SIDE - 20 }), 0);
	CHECK_EQ(tr_behind(r, (lv_point_t){ 10, SIDE / 2 - 20 }), 20);
	tr_fling(r, false, 0);
	run_for(LONGEST_MS);
	CHECK(!tr_busy() && lv_screen_active() == s.under);
	CHECK_EQ(tr_behind(r, (lv_point_t){ 10, 0 }), 0);
	CHECK_EQ(tr_behind(NULL, (lv_point_t){ 10, 0 }), 0);
	ui_trace_init(NULL, NULL);
}

/* The stills of both are lent and come back as they were: the next sheet draws nothing. And
 * nothing is left behind */
static void check_kept(void)
{
	lv_obj_t *both[] = { s.sheet, s.under };
	lv_mem_monitor_t before, after;
	size_t bytes;

	gui_still_pages(both, 2);
	for (int i = 0; i < 2; i++)
		CHECK_EQ(gui_still_step(both[i], SIDE), 1);
	bytes = gui_surface_bytes();
	lv_mem_monitor(&before);
	for (int i = 0; i < 2; i++) {
		check_way(!i);
		CHECK_EQ(gui_surface_bytes(), bytes);
		for (int k = 0; k < 2; k++) {
			gui_surface_t still = 0;

			CHECK_EQ(still_share(both[k], 1, &still), 1);
			gui_surface_put(still);
		}
	}
	lv_mem_monitor(&after);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	gui_still_pages(NULL, 0);
}

/* The screen it leaves may go on the way, and what is not there is no sheet */
static void check_gone(void)
{
	lv_obj_t *third = screen(0x204010);
	int n = s_done.n;
	size_t bytes = gui_surface_bytes();

	CHECK(tr_sheet(NULL, s.under, true, RADIUS, 0, on_done, NULL) == NULL);
	CHECK(tr_sheet(s.sheet, NULL, true, RADIUS, 0, on_done, NULL) == NULL);
	CHECK(tr_sheet(s.under, s.under, true, RADIUS, 0, on_done, NULL) == NULL);
	/* Neither is loaded */
	CHECK(tr_sheet(third, s.sheet, true, RADIUS, 0, on_done, NULL) == NULL);
	CHECK_EQ(s_done.n, n);
	CHECK(!tr_busy());

	CHECK(tr_sheet(third, s.under, true, RADIUS, 0, on_done, NULL) != NULL);
	tr_finish_all();
	CHECK(tr_sheet(third, s.under, false, RADIUS, 0, on_done, NULL) != NULL);
	run_for(60);
	lv_obj_delete(third);
	CHECK(tr_busy());
	run_for(LONGEST_MS);
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 2);
	CHECK(lv_screen_active() == s.under);
	CHECK_EQ(top_now(), SIDE);
	CHECK_EQ(gui_surface_bytes(), bytes);
}

void test_sheet(void)
{
	lv_obj_t *was = lv_screen_active();
	size_t bytes = gui_surface_bytes();

	s.sheet = screen(0x402010);
	s.under = screen(0x102030);
	lv_screen_load(s.under);
	run_for(50);
	s.sheet_px = lv_snapshot_take(s.sheet, LV_COLOR_FORMAT_RGB565);
	s.under_px = lv_snapshot_take(s.under, LV_COLOR_FORMAT_RGB565);
	CHECK(s.sheet_px != NULL && s.under_px != NULL);
	if (s.sheet_px && s.under_px) {
		lv_display_add_event_cb(lv_display_get_default(), on_display, LV_EVENT_ALL, NULL);
		check_way(true);
		check_way(false);
		check_turned();
		tr_sheet(s.sheet, s.under, true, RADIUS, 0, NULL, NULL);
		tr_finish_all();
		check_dark();
		check_drag();
		tr_sheet(s.sheet, s.under, true, RADIUS, 0, NULL, NULL);
		tr_finish_all();
		check_changed(false);
		check_changed(true);
		tr_sheet(s.sheet, s.under, true, RADIUS, 0, NULL, NULL);
		tr_finish_all();
		check_settled();
		check_at_once();
		check_revealed();
		check_kept();
		check_gone();
		lv_display_remove_event_cb_with_user_data(lv_display_get_default(), on_display,
							  NULL);
	}
	lv_draw_buf_destroy(s.sheet_px);
	lv_draw_buf_destroy(s.under_px);
	/* Nothing is left to do for the groups to come */
	run_for(1000);
	lv_screen_load(was);
	lv_obj_delete(s.sheet);
	lv_obj_delete(s.under);
	CHECK_EQ(gui_surface_bytes(), bytes);
}
