// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the pictures of pages at rest (gui/still.h). They are there before a slide asks for
 * them, and show the page to the pixel whatever has changed of it since, in sight or hidden: a
 * text, the place of what is beside it, a style, what an animation moved. After they are drawn
 * nothing runs. They are the first to go when anything else needs their room. A capture of a page
 * gets its still, which then stays as it is for as long as it is held; and one page that the
 * strip need not have, the one shown next, has its own.
 */
#include "harness.h"

#include "bind/bind.h"
#include "compositor/still.h"
#include "compositor/surface.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "loader/loader.h"
#include "trace/ui.h"
#include "osal/mem.h"

#include "datacenter/topics/power.h"

#include <stdio.h>
#include <string.h>

/* Longer than it takes to find that all is calm, and to draw three pages after it */
#define SETTLED_MS 700
/* Longer than one that is made ready for a motion is kept for it (compositor/still.c) */
#define KEPT_MS 1100

struct page {
	lv_obj_t *box, *first, *second, *key;
};

/* The recorder's clock: it counts what is drawn */
static uint32_t ticks(void)
{
	return osal_time_ms();
}

static uint32_t to_us(uint32_t ms)
{
	return ms * 1000;
}

static void run_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* Two labels of a column, the second's place depending on the first's size, and a key */
static struct page make(uint32_t ground)
{
	struct page p;

	p.box = lv_obj_create(lv_screen_active());
	lv_obj_remove_style_all(p.box);
	lv_obj_set_size(p.box, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(p.box, lv_color_hex(ground), 0);
	lv_obj_set_style_bg_opa(p.box, LV_OPA_COVER, 0);
	lv_obj_set_style_text_color(p.box, lv_color_white(), 0);
	lv_obj_set_flex_flow(p.box, LV_FLEX_FLOW_ROW);
	p.first = lv_label_create(p.box);
	lv_label_set_text(p.first, "10");
	p.second = lv_label_create(p.box);
	lv_label_set_text(p.second, "beside it");
	p.key = lv_obj_create(p.box);
	lv_obj_remove_style_all(p.key);
	lv_obj_set_size(p.key, 60, 30);
	lv_obj_set_style_bg_opa(p.key, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(p.key, lv_color_hex(0x606060), 0);
	lv_obj_set_style_bg_color(p.key, lv_color_hex(0xf0f0f0), LV_STATE_PRESSED);
	return p;
}

/* How often LVGL has drawn into a picture, and that many timers there are */
static unsigned int drawings(void)
{
	return ui_trace_total(UI_CAPTURE_BAND).count + ui_trace_total(UI_SNAPSHOT).count;
}

static unsigned int timers(void)
{
	unsigned int n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		n++;
	return n;
}

/* Whether a picture shows the page as it would be drawn now */
static void check_shows(gui_surface_t picture, lv_obj_t *page, int line)
{
	const lv_draw_buf_t *is = gui_surface_image(picture);
	bool hidden = lv_obj_is_hidden(page);
	lv_draw_buf_t *want;
	int bad = 0;

	gui_still_quiet(true);
	lv_obj_set_hidden(page, false);
	want = lv_snapshot_take(page, LV_COLOR_FORMAT_RGB565);
	lv_obj_set_hidden(page, hidden);
	gui_still_quiet(false);
	CHECK(is != NULL && want != NULL);
	for (uint32_t y = 0; is && want && y < want->header.h; y++) {
		if (memcmp(lv_draw_buf_goto_xy(is, 0, y), lv_draw_buf_goto_xy(want, 0, y),
			   want->header.w * 2))
			bad++;
	}
	if (bad)
		printf("  %d rows differ, line %d\n", bad, line);
	CHECK_EQ(bad, 0);
	if (want)
		lv_draw_buf_destroy(want);
}

static void move_key(void *var, int32_t v)
{
	lv_obj_set_style_bg_color(var, lv_color_hex(0x010101 * (uint32_t)v), 0);
}

static void tick(void *data, int32_t p, bool final)
{
	(void)data;
	(void)p;
	(void) final;
}

/* What a slide would show of the page, then given back */
static void check_taken(lv_obj_t *page, int line)
{
	gui_surface_t picture = still_take(page, STILL_ALL);

	check_shows(picture, page, line);
	still_give(page, picture);
}
#define SHOWS(page) check_taken(page, __LINE__)

/* Drawn once all is calm, by steps, and after that nothing at all */
static void check_rest(const struct page *a, const struct page *b)
{
	lv_obj_t *const pages[] = { a->box, b->box };
	size_t bytes = gui_surface_bytes(), one;
	unsigned int before = timers(), frames, drawn;

	one = (size_t)lv_obj_get_width(a->box) * (size_t)lv_obj_get_height(a->box) * 2;
	ui_trace_reset();
	gui_still_pages(pages, 2);
	run_for(200);
	/* Not yet: it has not been calm for long */
	CHECK_EQ(gui_surface_bytes(), bytes);
	CHECK_EQ(drawings(), 0);
	run_for(SETTLED_MS);
	CHECK_EQ(gui_surface_bytes(), bytes + 2 * one);
	/* In steps, none of them a whole page */
	drawn = drawings();
	CHECK(drawn > 2);
	CHECK_EQ(ui_trace_total(UI_SNAPSHOT).count, 0);
	/* At rest: no timer more than before, no step, nothing drawn, no frame */
	CHECK_EQ(timers(), before);
	frames = frames_drawn();
	ui_trace_reset();
	run_for(5000);
	CHECK_EQ(timers(), before);
	CHECK_EQ(drawings(), 0);
	CHECK_EQ(ui_trace_total(UI_DEFER).count, 0);
	CHECK_EQ(frames_drawn(), frames);
	/* The slide has nothing to draw */
	SHOWS(a->box);
	SHOWS(b->box);
	CHECK_EQ(drawings(), 0);
}

/* A page in sight that changes: nothing is drawn into its still until something asks for it */
static void check_seen(const struct page *a, const struct page *b)
{
	unsigned int before = timers();

	SHOWS(a->box);
	run_for(SETTLED_MS);
	ui_trace_reset();
	for (int i = 0; i < 30; i++) {
		lv_label_set_text_fmt(a->first, "%d", 10 + i);
		run_for(20);
	}
	CHECK_EQ(drawings(), 0);
	CHECK_EQ(timers(), before);
	SHOWS(a->box);
	/* The area that changed alone, not the page */
	CHECK(ui_trace_total(UI_CAPTURE_BAND).value <
	      (uint64_t)lv_obj_get_width(a->box) * (uint64_t)lv_obj_get_height(a->box) / 2);
	/* More areas than are kept apart, all over the page */
	for (int i = 0; i < 12; i++) {
		lv_area_t at = { 20 * i, 19 * i, 20 * i + 5, 19 * i + 5 };

		lv_obj_invalidate_area(a->box, &at);
	}
	lv_label_set_text(a->second, "changed");
	run_for(20);
	SHOWS(a->box);
	SHOWS(b->box);
}

/* A hidden page, of whose changes LVGL does not tell */
static void check_hidden(const struct page *b)
{
	static lv_style_t full;
	struct dc_power_battery battery = { .percent = 41 };
	lv_subject_t *charging;

	lv_style_init(&full);
	lv_style_set_border_width(&full, 8);
	lv_style_set_border_color(&full, lv_color_hex(0xff0000));
	CHECK(lv_obj_is_hidden(b->box));
	/* A text of the same size, one of another that moves what is beside it, and none at all */
	CHECK_EQ(gui_text_set(b->first, "11"), 0);
	SHOWS(b->box);
	CHECK_EQ(gui_text_set(b->first, "a longer one"), 0);
	SHOWS(b->box);
	CHECK_EQ(gui_text_set(b->first, ""), 0);
	SHOWS(b->box);
	CHECK_EQ(gui_text_set(b->first, "back"), 0);
	SHOWS(b->box);

	/* Values from the data center: a text of one, and a style that follows another */
	CHECK_EQ(gui_text_bind(b->first, "{power/battery.percent}%"), 0);
	charging = loader_subject_find(NULL, "power/battery.charging");
	CHECK(charging != NULL);
	if (charging != NULL)
		CHECK(lv_obj_bind_style(b->key, &full, 0, charging, DC_CHARGE_FULL) != NULL);
	bind_sync();
	run_for(50);
	SHOWS(b->box);
	ui_trace_reset();
	CHECK_EQ(dc_publish(&dc_power_battery, &battery, sizeof(battery)), DC_OK);
	run_for(50);
	/* Noted, not drawn */
	CHECK_EQ(drawings(), 0);
	CHECK(strcmp(lv_label_get_text(b->first), "41%") == 0);
	SHOWS(b->box);
	CHECK(drawings() > 0);
	battery.charging = DC_CHARGE_FULL;
	CHECK_EQ(dc_publish(&dc_power_battery, &battery, sizeof(battery)), DC_OK);
	run_for(50);
	SHOWS(b->box);
	CHECK_EQ(lv_obj_get_style_border_width(b->key, 0), 8);

	/* A widget changed by C code that says so */
	gui_still_changed(b->key);
	lv_obj_set_style_bg_color(b->key, lv_color_hex(0x00ff00), 0);
	SHOWS(b->box);
	/* One that goes out of sight, and comes back, with what is beside it in its place */
	for (int hide = 1; hide >= 0; hide--) {
		gui_still_changed(b->first);
		lv_obj_set_hidden(b->first, hide);
		SHOWS(b->box);
	}
	/* One out of sight below the page: nothing to draw as it changes there */
	lv_obj_set_ignore_layout(b->key, true);
	gui_still_changed(b->key);
	lv_obj_set_y(b->key, 2 * lv_obj_get_height(b->box));
	SHOWS(b->box);
	ui_trace_reset();
	gui_still_changed(b->key);
	lv_obj_set_style_bg_color(b->key, lv_color_hex(0x123456), 0);
	SHOWS(b->box);
	CHECK_EQ(drawings(), 0);
	gui_still_changed(b->key);
	lv_obj_set_y(b->key, 100);
	SHOWS(b->box);
	/* The outlines of a font: all pages */
	still_changed_all();
	lv_obj_set_style_text_color(b->box, lv_color_hex(0xffff00), 0);
	SHOWS(b->box);
	/* Deleted before it is drawn, and its memory used for something else */
	gui_still_changed(b->second);
	lv_obj_delete(b->second);
	{
		static void *blocks[400];

		for (int i = 0; i < 400; i++) {
			blocks[i] = lv_malloc(48);
			if (blocks[i])
				memset(blocks[i], 0x5b, 48);
		}
		SHOWS(b->box);
		for (int i = 0; i < 400; i++)
			lv_free(blocks[i]);
	}
}

/* The pixels of a picture, in a number */
static uint32_t sum(gui_surface_t picture)
{
	const lv_draw_buf_t *is = gui_surface_image(picture);
	uint32_t h = 2166136261u;

	CHECK(is != NULL);
	for (uint32_t y = 0; is && y < is->header.h; y++) {
		const uint8_t *row = lv_draw_buf_goto_xy(is, 0, y);

		for (uint32_t x = 0; x < is->header.w * 2u; x++)
			h = (h ^ row[x]) * 16777619u;
	}
	return h;
}

/* A picture of a page by steps, as the launcher has it, and how many that took */
static gui_surface_t capture(lv_obj_t *page, int *steps)
{
	struct gui_capture_job job = { 0 };
	gui_surface_t picture = 0;
	int rc = 0;

	for (*steps = 0; !rc && *steps < 100; (*steps)++)
		rc = gui_capture_step(&job, page, 32, &picture);
	CHECK_EQ(rc, 1);
	return picture;
}

/* Held by one more: nothing is drawn, nothing copied. What changes after that is not drawn into a
 * picture that someone shows, and a slide gets another one */
static void check_shared(const struct page *a, const struct page *b)
{
	gui_surface_t first, second, third, lent;
	size_t bytes, one = (size_t)lv_obj_get_width(b->box) * lv_obj_get_height(b->box) * 2;
	lv_anim_t anim;
	uint32_t was;
	int steps;

	still_unsettle();
	run_for(SETTLED_MS);
	bytes = gui_surface_bytes();
	ui_trace_reset();
	first = capture(b->box, &steps);
	CHECK_EQ(steps, 1);
	second = capture(b->box, &steps);
	CHECK_EQ(steps, 1);
	CHECK_EQ(second, first);
	CHECK_EQ(drawings(), 0);
	CHECK_EQ(gui_surface_bytes(), bytes);
	CHECK(surface_shared(first));
	check_shows(first, b->box, __LINE__);
	gui_surface_put(second);
	CHECK(surface_shared(first));
	gui_surface_put(first);
	CHECK(!surface_shared(first));
	CHECK(gui_surface_image(first) != NULL);

	/* The same picture, brought up to date: nobody shows it */
	CHECK_EQ(gui_text_set(b->first, "12"), 0);
	first = capture(b->box, &steps);
	CHECK_EQ(first, second);
	check_shows(first, b->box, __LINE__);

	/* Another one while the first is held, which stays as it was */
	was = sum(first);
	CHECK_EQ(gui_text_set(b->first, "13"), 0);
	ui_trace_reset();
	second = capture(b->box, &steps);
	CHECK(second != first);
	/* A copy of that, in which what has changed is drawn */
	CHECK(drawings() > 0 && ui_trace_total(UI_CAPTURE_BAND).value < one / 2);
	/* Which is the still from now on */
	CHECK(surface_shared(second));
	check_shows(second, b->box, __LINE__);
	CHECK_EQ(sum(first), was);
	CHECK_EQ(gui_surface_bytes(), bytes + one);
	gui_surface_put(first);
	CHECK(gui_surface_image(first) == NULL);
	CHECK_EQ(gui_surface_bytes(), bytes);

	/* A slide draws into its picture as the page changes */
	was = sum(second);
	ui_trace_reset();
	lent = still_take(b->box, STILL_ALL);
	CHECK(lent != 0 && lent != second && !surface_shared(lent));
	CHECK_EQ(drawings(), 0);
	gui_still_changed(b->first);
	lv_label_set_text(b->first, "14");
	still_update(b->box, lent, STILL_ALL);
	check_shows(lent, b->box, __LINE__);
	/* Meanwhile a capture is one of its own */
	third = capture(b->box, &steps);
	CHECK(steps > 1 && third != second && third != lent);
	check_shows(third, b->box, __LINE__);
	gui_surface_put(third);
	still_give(b->box, lent);
	CHECK_EQ(sum(second), was);
	gui_surface_put(second);
	CHECK(gui_surface_image(second) == NULL);

	/* What moves by itself is drawn as it is now */
	still_unsettle();
	run_for(SETTLED_MS);
	CHECK_EQ(gui_surface_bytes(), bytes);
	lv_anim_init(&anim);
	lv_anim_set_var(&anim, b->key);
	lv_anim_set_exec_cb(&anim, move_key);
	lv_anim_set_values(&anim, 0x20, 0xd0);
	lv_anim_set_duration(&anim, 200);
	CHECK(lv_anim_start(&anim) != NULL);
	run_for(60);
	first = capture(b->box, &steps);
	CHECK(steps > 1);
	check_shows(first, b->box, __LINE__);
	gui_surface_put(first);
	lv_anim_delete(b->key, move_key);
	still_changed_all();
	SHOWS(a->box);
	SHOWS(b->box);

	/* So is a page in sight, though LVGL tells of each change there. But as long as nothing has
	 * changed, as while a scroll indicator waits to fade, there is nothing to draw */
	still_unsettle();
	run_for(SETTLED_MS);
	lv_anim_init(&anim);
	lv_anim_set_var(&anim, a->key);
	lv_anim_set_exec_cb(&anim, move_key);
	lv_anim_set_values(&anim, 0x20, 0xd0);
	lv_anim_set_duration(&anim, 200);
	lv_anim_set_delay(&anim, 100);
	lv_anim_set_early_apply(&anim, false);
	CHECK(lv_anim_start(&anim) != NULL);
	run_for(20);
	ui_trace_reset();
	first = capture(a->box, &steps);
	CHECK_EQ(steps, 1);
	CHECK_EQ(drawings(), 0);
	check_shows(first, a->box, __LINE__);
	gui_surface_put(first);
	run_for(150);
	first = capture(a->box, &steps);
	CHECK(steps > 1);
	check_shows(first, a->box, __LINE__);
	gui_surface_put(first);
	lv_anim_delete(a->key, move_key);
	still_changed_all();
	SHOWS(a->box);
	SHOWS(b->box);
}

/* A text that gets longer in the middle of a page which lays nothing out moves nothing else */
static void check_alone(void)
{
	lv_obj_t *page = lv_obj_create(lv_screen_active()), *label;

	lv_obj_remove_style_all(page);
	lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
	lv_obj_set_style_text_color(page, lv_color_white(), 0);
	lv_obj_set_hidden(page, true);
	label = lv_label_create(page);
	lv_label_set_text(label, "10");
	lv_obj_align(label, LV_ALIGN_CENTER, 0, 40);
	gui_still_next(page, false);
	run_for(SETTLED_MS);
	for (int i = 0; i < 4; i++) {
		static const char *const texts[] = { "a longer one", "1", "11", "back" };

		ui_trace_reset();
		CHECK_EQ(gui_text_set(label, texts[i]), 0);
		SHOWS(page);
		CHECK(ui_trace_total(UI_CAPTURE_BAND).value <
		      (uint64_t)lv_obj_get_width(page) * (uint64_t)lv_obj_get_height(page) / 4);
	}
	lv_obj_delete(page);
}

/* Whether a page has a still that is all drawn */
static bool has_still(lv_obj_t *page)
{
	gui_surface_t picture = 0;

	if (still_share(page, 1, &picture) != 1)
		return false;
	gui_surface_put(picture);
	return true;
}

/* The page shown next, which the strip has not: drawn once at rest, or under a motion if it is
 * needed soon; what changes of it is only noted until its owner asks again */
static void check_next(const struct page *a, const struct page *b)
{
	struct page c = make(0x203010), d = make(0x301020);
	struct gui_motion motion = { 0 };
	size_t bytes, one = (size_t)lv_obj_get_width(a->box) * lv_obj_get_height(a->box) * 2;
	unsigned int before;
	gui_surface_t picture;
	int steps;

	lv_obj_set_hidden(c.box, true);
	lv_obj_set_hidden(d.box, true);
	still_changed_all();
	still_unsettle();
	run_for(SETTLED_MS);
	before = timers();
	bytes = gui_surface_bytes();

	gui_still_next(c.box, false);
	run_for(100);
	CHECK_EQ(gui_surface_bytes(), bytes + one);
	ui_trace_reset();
	picture = capture(c.box, &steps);
	CHECK_EQ(steps, 1);
	check_shows(picture, c.box, __LINE__);
	gui_surface_put(picture);
	CHECK_EQ(gui_text_set(c.first, "it changes"), 0);
	run_for(2000);
	CHECK_EQ(drawings(), 0);
	CHECK_EQ(timers(), before);
	gui_still_next(c.box, false);
	run_for(100);
	CHECK(drawings() > 0);
	ui_trace_reset();
	SHOWS(c.box);
	CHECK_EQ(drawings(), 0);

	/* Another one, whose steps wait for the motion unless it is needed soon */
	CHECK(gui_motion_run(&motion, tick, NULL));
	gui_still_next(d.box, false);
	CHECK_EQ(gui_surface_bytes(), bytes);
	run_for(300);
	CHECK_EQ(gui_surface_bytes(), bytes);
	gui_still_next(d.box, true);
	run_for(300);
	CHECK_EQ(gui_surface_bytes(), bytes + one);
	ui_trace_reset();
	SHOWS(d.box);
	CHECK_EQ(drawings(), 0);
	gui_motion_stop(&motion);

	/* None: the strip's keep theirs, and one of the strip's may be next, too */
	gui_still_next(NULL, false);
	CHECK_EQ(gui_surface_bytes(), bytes);
	gui_still_next(b->box, false);
	run_for(100);
	gui_still_next(NULL, false);
	CHECK_EQ(gui_surface_bytes(), bytes);
	SHOWS(b->box);
	CHECK_EQ(drawings(), 0);

	/* Whatever is needed takes its room */
	{
		gui_surface_t hog[16] = { 0 };
		size_t limit = CONFIG_JANUS_COMPOSITOR_KB * 1024u;
		unsigned int held = 0;

		gui_still_next(c.box, false);
		run_for(100);
		CHECK_EQ(gui_surface_bytes(), bytes + one);
		/* Up to the limit, and then in the place of the three stills */
		while (held < 13 && (gui_surface_bytes() + one <= limit || has_still(c.box))) {
			hog[held] = surface_blank(lv_obj_get_width(a->box),
						  lv_obj_get_height(a->box), SURFACE_NEEDED);
			CHECK(hog[held] != 0);
			CHECK(gui_surface_bytes() <= limit);
			held++;
		}
		CHECK(!has_still(c.box));
		while (held)
			gui_surface_put(hog[--held]);
	}
	gui_still_next(NULL, false);
	lv_obj_delete(c.box);
	lv_obj_delete(d.box);
	still_unsettle();
	run_for(SETTLED_MS);
}

/* A page in sight with something over it, that comes and goes: its still stays good, and shows what
 * changed of it meanwhile, by a text or by itself */
static void check_covered(const struct page *a)
{
	lv_obj_t *over;
	lv_anim_t anim;

	SHOWS(a->box);
	gui_still_cover(a->box, true);
	ui_trace_reset();
	gui_still_quiet(true);
	over = lv_obj_create(lv_screen_active());
	gui_still_quiet(false);
	lv_obj_set_size(over, LV_PCT(100), LV_PCT(100));
	run_for(50);
	lv_obj_set_hidden(a->box, true);
	run_for(50);
	SHOWS(a->box);
	CHECK_EQ(drawings(), 0);
	for (int hidden = 1; hidden >= 0; hidden--) {
		lv_obj_set_hidden(a->box, hidden);
		CHECK_EQ(gui_text_set(a->first, hidden ? "10:59" : "11:00"), 0);
		SHOWS(a->box);
	}
	/* Changed, then uncovered, and then asked for */
	CHECK_EQ(gui_text_set(a->first, "11:01"), 0);
	gui_still_cover(a->box, false);
	gui_still_quiet(true);
	lv_obj_delete(over);
	gui_still_quiet(false);
	SHOWS(a->box);
	run_for(50);
	SHOWS(a->box);

	/* It moves as it is covered, and rests before anyone asks */
	lv_anim_init(&anim);
	lv_anim_set_var(&anim, a->key);
	lv_anim_set_exec_cb(&anim, move_key);
	lv_anim_set_values(&anim, 0x20, 0xd0);
	lv_anim_set_duration(&anim, 200);
	CHECK(lv_anim_start(&anim) != NULL);
	run_for(50);
	gui_still_cover(a->box, true);
	lv_obj_set_hidden(a->box, true);
	run_for(400);
	{
		int steps;
		gui_surface_t picture = capture(a->box, &steps);

		check_shows(picture, a->box, __LINE__);
		gui_surface_put(picture);
	}
	lv_obj_set_hidden(a->box, false);
	gui_still_cover(a->box, false);
	run_for(50);
	SHOWS(a->box);
	run_for(SETTLED_MS);
}

/* An animation that never ends on a page in sight: its still is drawn once, not after each frame */
static void check_endless(const struct page *a, const struct page *b)
{
	unsigned int before = timers(), drawn;
	lv_anim_t anim;

	lv_anim_init(&anim);
	lv_anim_set_var(&anim, a->key);
	lv_anim_set_exec_cb(&anim, move_key);
	lv_anim_set_values(&anim, 0x20, 0xd0);
	lv_anim_set_duration(&anim, 200);
	lv_anim_set_repeat_count(&anim, LV_ANIM_REPEAT_INFINITE);
	CHECK(lv_anim_start(&anim) != NULL);
	still_unsettle();
	run_for(SETTLED_MS);
	drawn = drawings();
	run_for(2000);
	CHECK_EQ(drawings(), drawn);
	CHECK_EQ(timers(), before);
	SHOWS(a->box);
	lv_anim_delete(a->key, move_key);
	SHOWS(b->box);
	run_for(SETTLED_MS);
}

/* What moves by itself while a slide hides its page is not told by anyone */
static void check_blind(const struct page *a, const struct page *b)
{
	struct tr_run *r;
	lv_anim_t anim;

	run_for(SETTLED_MS);
	lv_anim_init(&anim);
	lv_anim_set_var(&anim, a->key);
	lv_anim_set_exec_cb(&anim, move_key);
	lv_anim_set_values(&anim, 0x20, 0xd0);
	lv_anim_set_duration(&anim, 300);
	CHECK(lv_anim_start(&anim) != NULL);
	r = tr_start(b->box, a->box, TR_FROM_RIGHT, 0, NULL, NULL);
	CHECK(r != NULL);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SETTLED_MS + 200);
	CHECK(!tr_busy());
	CHECK(lv_obj_is_hidden(a->box));
	ui_trace_reset();
	SHOWS(a->box);
	SHOWS(b->box);
	/* Drawn again by itself once it was over */
	CHECK_EQ(drawings(), 0);
	r = tr_start(a->box, b->box, TR_FROM_LEFT, 0, NULL, NULL);
	CHECK(r != NULL);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SETTLED_MS);
	CHECK(!tr_busy());
}

/* A slide shows the stills, has nothing to draw, and leaves them good for the next one */
static void check_slides(const struct page *a, const struct page *b)
{
	size_t bytes;

	run_for(SETTLED_MS);
	bytes = gui_surface_bytes();
	ui_trace_reset();
	for (int i = 0; i < 4; i++) {
		lv_obj_t *in = i % 2 ? a->box : b->box, *out = i % 2 ? b->box : a->box;

		CHECK(tr_start(in, out, i % 2 ? TR_FROM_LEFT : TR_FROM_RIGHT, 0, NULL, NULL) !=
		      NULL);
		CHECK_EQ(gui_surface_bytes(), bytes);
		run_for(CONFIG_JANUS_TR_SLIDE_MS + 50);
		CHECK(!tr_busy());
		CHECK_EQ(gui_surface_bytes(), bytes);
	}
	CHECK_EQ(drawings(), 0);
	SHOWS(a->box);
	SHOWS(b->box);
}

/* What LVGL draws by way of a layer of its own, as a symbol that is smaller under a finger */
static void check_layer(const struct page *a, const struct page *b)
{
	const struct page *const each[] = { a, b };

	for (unsigned int i = 0; i < 2; i++) {
		lv_obj_t *key = each[i]->key;

		lv_obj_set_style_transform_pivot_x(key, 30, 0);
		lv_obj_set_style_transform_pivot_y(key, 15, 0);
		for (int32_t scale = 200; scale <= LV_SCALE_NONE; scale += 56) {
			lv_obj_set_style_transform_scale(key, scale, 0);
			/* LVGL tells nothing of what is hidden */
			gui_still_changed(each[i]->box);
			SHOWS(each[i]->box);
		}
	}
}

/* Not with the screen off, nor under a motion, and not for a page a slide cannot use */
static void check_not(const struct page *a, const struct page *b)
{
	lv_obj_t *const pages[] = { a->box, b->box };
	size_t bytes;

	gui_still_pages(NULL, 0);
	bytes = gui_surface_bytes();
	gui_still_pages(pages, 2);
	gui_set_dark(true);
	run_for(SETTLED_MS);
	CHECK_EQ(gui_surface_bytes(), bytes);
	gui_set_dark(false);
	run_for(SETTLED_MS);
	CHECK(gui_surface_bytes() > bytes);
	gui_still_pages(NULL, 0);
	CHECK_EQ(gui_surface_bytes(), bytes);

	/* Seen through: a slide captures it with alpha */
	lv_obj_set_style_bg_opa(a->box, LV_OPA_50, 0);
	gui_still_pages(pages, 1);
	run_for(SETTLED_MS);
	CHECK_EQ(gui_surface_bytes(), bytes);
	CHECK_EQ(gui_still_step(a->box, 1000), -1);
	lv_obj_set_style_bg_opa(a->box, LV_OPA_COVER, 0);
}

/* The one needed least goes first, before a surface that is only offered; none displaces another */
static void check_room(const struct page *a, const struct page *b)
{
	lv_obj_t *const pages[] = { a->box, b->box };
	gui_surface_t hog[16] = { 0 }, spare;
	struct osal_heap_stats heap;
	unsigned int held = 0, left = 0;
	size_t one, bytes;
	void *block;

	gui_still_pages(NULL, 0);
	spare = gui_capture(a->key, LV_COLOR_FORMAT_RGB565);
	CHECK(gui_surface_offer(spare));
	gui_surface_put(spare);
	bytes = gui_surface_bytes();
	gui_still_pages(pages, 2);
	run_for(SETTLED_MS);
	one = (gui_surface_bytes() - bytes) / 2;
	CHECK(one > 0);
	bytes = gui_surface_bytes();
	/* Until there is room for two pages less one: then the stills go one by one */
	while (held < 16 && gui_surface_bytes() + one <= CONFIG_JANUS_COMPOSITOR_KB * 1024u)
		CHECK((hog[held++] = gui_capture(a->box, LV_COLOR_FORMAT_RGB565)) != 0);
	CHECK_EQ(gui_surface_bytes(), bytes + held * one);
	CHECK((hog[held++] = gui_capture(a->box, LV_COLOR_FORMAT_RGB565)) != 0);
	CHECK_EQ(gui_surface_bytes(), bytes + (held - 1) * one);
	/* The page in front has kept its own: nothing to draw */
	ui_trace_reset();
	still_give(a->box, still_take(a->box, STILL_ALL));
	CHECK_EQ(drawings(), 0);
	/* And that of the other has no room, and takes none from the spare one */
	still_unsettle();
	run_for(SETTLED_MS);
	CHECK_EQ(gui_surface_bytes(), bytes + (held - 1) * one);
	CHECK(gui_surface_image(spare) != NULL);
	/* Asked for the other way round, the one in front takes the place of the other */
	{
		lv_obj_t *const turned[] = { b->box, a->box };

		gui_still_pages(turned, 2);
		run_for(SETTLED_MS);
		CHECK_EQ(gui_surface_bytes(), bytes + (held - 1) * one);
		ui_trace_reset();
		still_give(b->box, still_take(b->box, STILL_ALL));
		CHECK_EQ(drawings(), 0);
		gui_still_pages(pages, 2);
		run_for(SETTLED_MS);
	}
	/* A page being opened is needed now */
	CHECK(gui_still_step(b->box, 1000) == 1);
	SHOWS(b->box);
	while (held)
		gui_surface_put(hog[--held]);
	run_for(SETTLED_MS);

	/* The heap runs short: they go until others have room again, and do not come back */
	still_unsettle();
	run_for(SETTLED_MS);
	CHECK_EQ(gui_surface_bytes(), bytes);
	gui_still_trim();
	CHECK_EQ(gui_surface_bytes(), bytes);
	CHECK_EQ(osal_heap_stats(&heap), OSAL_OK);
	block = osal_malloc(heap.size - heap.used - 5 * one / 2);
	CHECK(block != NULL);
	gui_still_trim();
	left = (gui_surface_bytes() + 2 * one - bytes) / one;
	CHECK_EQ(left, 1);
	still_unsettle();
	run_for(SETTLED_MS);
	CHECK_EQ((gui_surface_bytes() + 2 * one - bytes) / one, 1);
	SHOWS(a->box);
	/* Two that are made ready for a motion wait for it, however often anyone looks: given up
	 * they would be drawn again, each in the other's place */
	run_for(KEPT_MS);
	CHECK(gui_still_step(b->box, 1000) == 1);
	gui_still_trim();
	CHECK(gui_still_step(a->box, 1000) == 1);
	run_for(KEPT_MS / 2);
	gui_still_trim();
	ui_trace_reset();
	CHECK(gui_still_step(a->box, 1000) == 1);
	CHECK(gui_still_step(b->box, 1000) == 1);
	CHECK_EQ(drawings(), 0);
	/* None comes: they go as the others do */
	run_for(KEPT_MS);
	gui_still_trim();
	CHECK((gui_surface_bytes() + 2 * one - bytes) / one < 2);
	osal_free(block);
	gui_surface_put(gui_surface_take(spare));
}

/*
 * A picture of a screen that shows nothing but a page is the page's, whose still is there already:
 * to look at, to make ready and to take, and the page has none then. Not so with anything in front
 */
static void check_front(const struct page *a)
{
	lv_obj_t *const pages[] = { a->box }, *screen = lv_screen_active(), *over;
	size_t bytes = gui_surface_bytes(), one;
	gui_surface_t picture = 0, same = 0;
	struct gui_capture_job job = { 0 };

	one = (size_t)lv_obj_get_width(a->box) * (size_t)lv_obj_get_height(a->box) * 2;
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	gui_still_pages(pages, 1);
	run_for(SETTLED_MS);
	bytes = gui_surface_bytes();
	ui_trace_reset();
	CHECK_EQ(gui_still_step(screen, 1), 1);
	CHECK_EQ(gui_capture_step(&job, screen, 1, &picture), 1);
	CHECK_EQ(drawings(), 0);
	CHECK_EQ(gui_surface_bytes(), bytes);
	check_shows(picture, screen, __LINE__);
	/* What changes of the page is drawn, and that alone */
	gui_surface_put(picture);
	lv_label_set_text(a->first, "11");
	run_for(50);
	while (gui_still_step(screen, 8) == 0) {
	}
	CHECK(drawings() > 0);
	CHECK(ui_trace_total(UI_CAPTURE_BAND).value < one / 2);
	CHECK_EQ(still_share(a->box, 1, &same), 1);
	gui_surface_put(same);
	ui_trace_reset();
	picture = still_take(screen, STILL_ALL);
	CHECK_EQ(picture, same);
	CHECK_EQ(still_share(a->box, 1, &same), -1);
	CHECK_EQ(drawings(), 0);
	CHECK_EQ(gui_surface_bytes(), bytes);
	check_shows(picture, screen, __LINE__);
	still_give(screen, picture);
	/* The page has one again once all is calm */
	still_unsettle();
	run_for(SETTLED_MS);
	CHECK_EQ(still_share(a->box, 1, &same), 1);
	gui_surface_put(same);

	/* Something in front, and a page that lets some of what is behind it through */
	over = lv_obj_create(screen);
	lv_obj_remove_style_all(over);
	lv_obj_set_size(over, 20, 20);
	lv_obj_set_style_bg_color(over, lv_color_hex(0xff0000), 0);
	lv_obj_set_style_bg_opa(over, LV_OPA_COVER, 0);
	for (int i = 0; i < 2; i++) {
		run_for(50);
		ui_trace_reset();
		while (gui_still_step(screen, 96) == 0) {
		}
		CHECK(ui_trace_total(UI_CAPTURE_BAND).value >= one);
		picture = still_take(screen, STILL_ALL);
		CHECK(picture != 0 && picture != same);
		check_shows(picture, screen, __LINE__);
		still_give(screen, picture);
		lv_obj_set_hidden(over, true);
		lv_obj_set_style_opa(a->box, LV_OPA_50, 0);
	}
	lv_obj_remove_local_style_prop(a->box, LV_STYLE_OPA, 0);
	lv_obj_delete(over);
	gui_still_pages(NULL, 0);
}

/* How much of the page was drawn last, as what it shows is told that is made only as needed */
static int32_t rows_drawn;

static void on_drawn(lv_event_t *e)
{
	rows_drawn = gui_rows_drawn(e);
}

/* One that is taken as far as it is in sight is drawn so far, and no further before it is asked */
static void check_part(const struct page *b)
{
	size_t row = (size_t)lv_obj_get_width(b->box) * 2;
	int32_t h = lv_obj_get_height(b->box);
	gui_surface_t picture;

	CHECK(lv_obj_is_hidden(b->box));
	gui_still_pages(NULL, 0);
	ui_trace_reset();
	picture = still_take(b->box, 0);
	CHECK(picture != 0);
	CHECK_EQ(drawings(), 0);
	lv_obj_add_event_cb(b->box, on_drawn, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
	still_update(b->box, picture, 30);
	CHECK_EQ(ui_trace_total(UI_CAPTURE_BAND).value, 30 * row);
	CHECK_EQ(rows_drawn, 30);
	still_update(b->box, picture, 30);
	still_update(b->box, picture, 10);
	CHECK_EQ(ui_trace_total(UI_CAPTURE_BAND).value, 30 * row);
	/* A change above that and one that moves what is beside it, too */
	gui_still_changed(b->first);
	lv_label_set_text(b->first, "1000");
	still_update(b->box, picture, h / 2);
	CHECK_EQ(rows_drawn, h / 2);
	still_update(b->box, picture, STILL_ALL);
	CHECK_EQ(rows_drawn, h);
	lv_obj_remove_event_cb(b->box, on_drawn);
	check_shows(picture, b->box, __LINE__);
	/* Given back with some of it missing, that is still to be drawn */
	still_give(b->box, picture);
	gui_still_pages(&b->box, 1);
	picture = still_take(b->box, 20);
	still_give(b->box, picture);
	SHOWS(b->box);
}

void test_still(void)
{
	size_t bytes = gui_surface_bytes();
	struct page a, b;

	ui_trace_init(ticks, to_us);
	a = make(0x102030);
	b = make(0x402010);
	lv_obj_set_hidden(b.box, true);
	run_for(50);
	check_rest(&a, &b);
	check_seen(&a, &b);
	check_slides(&a, &b);
	check_blind(&a, &b);
	check_endless(&a, &b);
	check_shared(&a, &b);
	check_covered(&a);
	check_next(&a, &b);
	check_alone();
	check_hidden(&b);
	check_layer(&a, &b);
	check_not(&a, &b);
	check_room(&a, &b);
	check_front(&a);
	check_part(&b);
	gui_still_pages((lv_obj_t *const[]){ a.box, b.box }, 2);
	/* A page that goes takes its still with it */
	run_for(SETTLED_MS);
	CHECK(gui_surface_bytes() > bytes);
	lv_obj_delete(a.box);
	lv_obj_delete(b.box);
	CHECK_EQ(gui_surface_bytes(), bytes);
	bind_sync();
	gui_still_pages(NULL, 0);
	run_for(SETTLED_MS);
	ui_trace_init(NULL, NULL);
}
