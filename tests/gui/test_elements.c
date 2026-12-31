// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the elements for what comes and goes (Fade), for a text that may be longer than its
 * place (Marquee) and for a picture that code makes (Picture). Each moves when its value changes,
 * and only then: at rest there is no timer more and no frame.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/picture.h"

#include <string.h>

#define PATH "S:test/xml/elements.xml"
/* The page has them so */
#define WAIT_MS 200
#define SPEED	200
/* 84 percent, as LVGL has it */
#define SMALL 215

static const struct dc_topic *const s_topics[] = { &tapp_main, &tapp_edit };
static struct gui_app_page s_page;
static lv_obj_t *s_obj, *s_fade, *s_text, *s_picture;
static struct test_main s_main;

static void run_for(uint32_t ms)
{
	uint32_t from = osal_time_ms();

	do {
		gui_step();
		osal_sleep_ms(4);
	} while (osal_time_ms() - from < ms);
	gui_step();
}

static void says(int32_t count, const char *text)
{
	s_main.count = count;
	lv_strlcpy(s_main.label, text, sizeof(s_main.label));
	CHECK_EQ(dc_publish(&tapp_main, &s_main, sizeof(s_main)), DC_OK);
}

static void size(int32_t percent)
{
	const struct test_edit e = { .day = percent, .max_day = 100 };

	CHECK_EQ(dc_publish(&tapp_edit, &e, sizeof(e)), DC_OK);
}

static unsigned int timers(void)
{
	unsigned int n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		n += !lv_timer_get_paused(t);
	return n;
}

/* Whether it is drawn no more, and nothing waits */
static void check_rest(unsigned int before)
{
	unsigned int frames = frames_drawn();

	run_for(1000);
	CHECK_EQ(frames_drawn(), frames);
	CHECK_EQ(timers(), before);
	CHECK(!gui_motion_busy());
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
	CHECK(s_obj != NULL);
	if (!s_obj)
		return false;
	s_fade = lv_obj_find_by_name(s_obj, "fade");
	s_text = lv_obj_find_by_name(s_obj, "text");
	s_picture = lv_obj_find_by_name(s_obj, "picture");
	CHECK(s_fade && s_text && s_picture);
	run_for(50);
	return s_fade && s_text && s_picture;
}

static void hide(void)
{
	gui_page_delete(s_obj, &s_page);
	s_obj = NULL;
}

/* ---------------------------------------------------------------- Fade */

static lv_opa_t seen(void)
{
	return lv_obj_get_style_opa(s_fade, LV_PART_MAIN);
}

static void check_fade(unsigned int before)
{
	CHECK_EQ(seen(), LV_OPA_TRANSP);
	says(1, "");
	run_for(40);
	CHECK(seen() > LV_OPA_TRANSP && seen() < LV_OPA_COVER);
	run_for(160);
	CHECK_EQ(seen(), LV_OPA_COVER);
	/* Another value that is not 0 is no news */
	says(7, "");
	check_rest(before);
	CHECK_EQ(seen(), LV_OPA_COVER);
	/* It goes slower than it comes, and turns round where it is */
	says(0, "");
	run_for(160);
	CHECK(seen() > LV_OPA_TRANSP && seen() < LV_OPA_COVER);
	says(1, "");
	run_for(200);
	CHECK_EQ(seen(), LV_OPA_COVER);
	says(0, "");
	run_for(400);
	CHECK_EQ(seen(), LV_OPA_TRANSP);
	check_rest(before);
	/* What nobody sees is done at once */
	lv_obj_set_hidden(s_obj, true);
	says(1, "");
	run_for(10);
	CHECK_EQ(seen(), LV_OPA_COVER);
	CHECK(!gui_motion_busy());
	lv_obj_set_hidden(s_obj, false);
	says(0, "");
	run_for(40);
	CHECK(gui_motion_busy());
	lv_obj_set_hidden(s_obj, true);
	run_for(40);
	CHECK_EQ(seen(), LV_OPA_TRANSP);
	CHECK(!gui_motion_busy());
	lv_obj_set_hidden(s_obj, false);
	run_for(50);
}

/* ---------------------------------------------------------------- Marquee */

/* How far it has run */
static int32_t gone(void)
{
	return -lv_obj_get_style_x(lv_obj_get_child(s_text, 0), LV_PART_MAIN);
}

static lv_obj_t *label(int i)
{
	return lv_obj_get_child(lv_obj_get_child(s_text, 0), i);
}

static void check_marquee(unsigned int before)
{
	int32_t way, was;
	uint32_t from;

	/* One that fits stands, and nothing runs for it */
	says(0, "ab");
	run_for(50);
	CHECK(lv_obj_get_width(label(0)) < 40);
	CHECK(lv_obj_get_x(label(1)) >= 40);
	CHECK_EQ(gone(), 0);
	check_rest(before);
	CHECK_EQ(gone(), 0);

	/* A longer one waits, goes to where the second has the place of the first, and waits */
	says(0, "WWWWWW");
	run_for(WAIT_MS / 2);
	CHECK_EQ(gone(), 0);
	way = lv_obj_get_x(label(1));
	CHECK(way > lv_obj_get_width(label(0)));
	run_for(WAIT_MS);
	was = gone();
	CHECK(was > 0 && was < SPEED / 5);
	/* The same text again, with something else that is new, does not hold it up */
	says(5, "WWWWWW");
	run_for(100);
	CHECK(gone() > was && gone() < was + SPEED / 5);
	/* Held with the motions it stands, for something to draw it, and is then where it would
	 * have been */
	gui_motion_hold(true);
	was = gone();
	run_for(100);
	CHECK_EQ(gone(), was);
	gui_motion_hold(false);
	run_for(50);
	CHECK(gone() >= was + SPEED / 10);
	from = osal_time_ms();
	while (gone() && osal_time_ms() - from < 5000)
		run_for(4);
	CHECK(osal_time_ms() - from < (uint32_t)way * 1000 / SPEED + 100);
	run_for(WAIT_MS / 2);
	CHECK_EQ(gone(), 0);
	run_for(WAIT_MS);
	CHECK(gone() > 0);

	/* Another starts at its beginning, also one that is as long */
	says(5, "WWWWWV");
	run_for(8);
	CHECK_EQ(gone(), 0);
	run_for(WAIT_MS + 100);
	CHECK(gone() > 0);
	says(5, "ab");
	run_for(400);
	CHECK_EQ(gone(), 0);
	check_rest(before);

	/* Out of sight it is back at its beginning and stands, and it goes on from there */
	says(5, "WWWWWW");
	run_for(WAIT_MS + 150);
	CHECK(gone() > 0);
	lv_obj_set_hidden(s_obj, true);
	run_for(50);
	CHECK_EQ(gone(), 0);
	run_for(WAIT_MS + 150);
	CHECK_EQ(gone(), 0);
	CHECK_EQ(timers(), before);
	lv_obj_set_hidden(s_obj, false);
	run_for(WAIT_MS / 2);
	CHECK_EQ(gone(), 0);
	run_for(WAIT_MS);
	CHECK(gone() > 0);
	says(0, "ab");
	run_for(400);
}

/* ---------------------------------------------------------------- Picture */

static int32_t scale(void)
{
	return lv_image_get_scale_x(s_picture);
}

static void check_picture(const lv_draw_buf_t *one, const lv_draw_buf_t *two, unsigned int before)
{
	int32_t least = LV_SCALE_NONE;
	uint32_t from;

	/* It was there before the page */
	CHECK(lv_image_get_src(s_picture) == one);
	CHECK_EQ(gui_picture_set("test.one", two), 0);
	CHECK(lv_image_get_src(s_picture) == two);
	CHECK_EQ(gui_picture_set("test.one", NULL), 0);
	CHECK(lv_image_get_src(s_picture) == NULL);
	CHECK_EQ(gui_picture_set("test.one", one), 0);
	run_for(50);
	check_rest(before);

	/* To another size by a spring, which goes past it by a little and ends */
	CHECK_EQ(scale(), LV_SCALE_NONE);
	size(84);
	from = osal_time_ms();
	while (osal_time_ms() - from < 1500) {
		run_for(4);
		least = LV_MIN(least, scale());
		if (osal_time_ms() - from < 40)
			CHECK(scale() > SMALL);
	}
	CHECK(least < SMALL && least > SMALL - 10);
	CHECK_EQ(scale(), SMALL);
	check_rest(before);
	/* Turned round on its way, and at once where nobody sees it */
	size(100);
	run_for(60);
	CHECK(scale() > SMALL && scale() < LV_SCALE_NONE);
	size(84);
	run_for(1500);
	CHECK_EQ(scale(), SMALL);
	lv_obj_set_hidden(s_obj, true);
	size(100);
	run_for(8);
	CHECK_EQ(scale(), LV_SCALE_NONE);
	CHECK(!gui_motion_busy());
	lv_obj_set_hidden(s_obj, false);
	run_for(50);

	/* Four names there are, and none too long */
	CHECK_EQ(gui_picture_set("test.a name of 24 letters", one), -1);
	CHECK_EQ(gui_picture_set("test.two", NULL), 0);
	CHECK_EQ(gui_picture_set("test.three", NULL), 0);
	CHECK_EQ(gui_picture_set("test.four", NULL), 0);
	CHECK_EQ(gui_picture_set("test.five", NULL), -1);
	CHECK_EQ(gui_picture_set("test.one", one), 0);
}

void test_elements(void)
{
	lv_draw_buf_t *one = lv_draw_buf_create(40, 40, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	lv_draw_buf_t *two = lv_draw_buf_create(40, 40, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	unsigned int before;

	CHECK(one != NULL && two != NULL);
	if (!one || !two)
		return;
	lv_draw_buf_clear(one, NULL);
	lv_draw_buf_clear(two, NULL);
	says(0, "");
	size(100);
	CHECK_EQ(gui_picture_set("test.one", one), 0);
	if (show()) {
		run_for(1000);
		before = timers();
		check_fade(before);
		check_marquee(before);
		check_picture(one, two, before);
		/* Closed with all three on their way */
		says(1, "WWWWWW");
		run_for(WAIT_MS + 50);
		says(0, "WWWWWW");
		size(84);
		run_for(30);
		CHECK(gui_motion_busy());
	}
	if (s_obj)
		hide();
	CHECK(!gui_motion_busy());
	run_for(400);
	/* As the groups after this one expect them */
	says(0, "");
	CHECK_EQ(dc_publish(&tapp_edit, &(struct test_edit){ 0 }, sizeof(struct test_edit)), DC_OK);
	CHECK_EQ(gui_picture_set("test.one", NULL), 0);
	lv_draw_buf_destroy(one);
	lv_draw_buf_destroy(two);
}
