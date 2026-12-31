// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the face picker (wm/face/picker.c) with three faces: Modular, the test's own, which is
 * in use, and Minimal, whose Chinese name is on no other page. The name is not there before the
 * outlines of all its glyphs are, and its picture is the one a label with them gives. What is
 * being prepared outlives a scroll. The second time the picker opens, no card is ever black.
 *
 * A part of test_control(), on its strip.
 */
#include "harness.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "gui/measure.h"
#include "gui/preload.h"
#include "gui/transition.h"
#include "osal/mem.h"
#include "wm/face.h"
#include "wm/layer.h"

#include <string.h>

/* A picture of the whole screen, of which the picker leaves room for four */
#define SCREEN (410 * 494 * 2)
#define LEFT   "modular"
#define IN_USE "tturn"
#define RIGHT  "minimal"
#define FACES  3

/* No face is ever built to its end, as if it had very much in it */
static bool s_long;

int __real_gui_face_live_step(lv_obj_t *box, const char *name, lv_obj_t **image);
int __wrap_gui_face_live_step(lv_obj_t *box, const char *name, lv_obj_t **image);

int __wrap_gui_face_live_step(lv_obj_t *box, const char *name, lv_obj_t **image)
{
	return s_long && *image ? 0 : __real_gui_face_live_step(box, name, image);
}

static lv_obj_t *part(const char *name)
{
	lv_obj_t *host = face_host();

	return host ? lv_obj_find_by_name(lv_obj_get_parent(host), name) : NULL;
}

/* The picture of the title, which lies under the strip */
static lv_obj_t *title_picture(void)
{
	lv_obj_t *title = part("title");

	return title ? lv_obj_get_child(lv_obj_get_parent(title), 0) : NULL;
}

/* The picture on top of a card, NULL if there is none; and the image without one yet, which a face
 * is being built for */
static lv_obj_t *image_on(const char *card, bool begun)
{
	lv_obj_t *box = part(card);

	for (int32_t i = box ? (int32_t)lv_obj_get_child_count(box) : 0; i-- > 0;) {
		lv_obj_t *child = lv_obj_get_child(box, i);

		if (!lv_obj_check_type(child, &lv_image_class))
			continue;
		if (begun ? !lv_image_get_src(child) :
			    lv_image_get_src(child) && !lv_obj_is_hidden(child))
			return child;
	}
	return NULL;
}

static const lv_draw_buf_t *shown(const char *card)
{
	lv_obj_t *image = image_on(card, false);

	return image ? lv_image_get_src(image) : NULL;
}

/* A copy of a picture's pixels, and whether a picture has the same */
static uint8_t *copy(const lv_draw_buf_t *of)
{
	uint8_t *pixels = of ? osal_malloc(of->data_size) : NULL;

	CHECK(pixels != NULL);
	if (pixels)
		memcpy(pixels, of->data, of->data_size);
	return pixels;
}

static bool same(const lv_draw_buf_t *picture, const uint8_t *pixels)
{
	return picture && pixels && !memcmp(picture->data, pixels, picture->data_size);
}

static bool lit(const lv_draw_buf_t *picture)
{
	uint32_t n = 0;

	for (uint32_t i = 0; picture && i < picture->data_size; i++)
		n += picture->data[i] != 0;
	return n > 500;
}

/* The picture of the title is there, and as one taken of the label now */
static void titled(const char *name, unsigned int line)
{
	lv_obj_t *title = part("title"), *image = title_picture();
	const lv_draw_buf_t *there = image ? lv_image_get_src(image) : NULL;
	lv_draw_buf_t *now = title ? gui_snapshot(title, LV_COLOR_FORMAT_RGB565) : NULL;

	if (!there || !now || strcmp(lv_label_get_text(title), name) || lv_obj_is_hidden(image) ||
	    !lit(there) || there->data_size != now->data_size ||
	    memcmp(there->data, now->data, now->data_size) != 0) {
		printf("  FAIL %s:%u: the title is not whole\n", __FILE__, line);
		test_failures++;
	}
	if (now)
		lv_draw_buf_destroy(now);
}

/* A drag across the strip by dx, held; the gui goes on between its contacts */
static void drag(int32_t x, int32_t dx)
{
	finger(0, x, 250, true);
	run_for(20);
	for (int i = 1; i <= 8; i++) {
		finger(0, x + dx * i / 8, 250, true);
		run_for(15);
	}
}

static void lift(int32_t x)
{
	finger(0, x, 250, false);
	run_for(1200);
}

/* Until all faces are drawn: the image a face is built for has its picture */
static void all_live(void)
{
	for (int i = 0; i < 2000 && test_log_hits < FACES; i++)
		run_for(5);
	CHECK_EQ(test_log_hits, FACES);
	run_for(400);
	CHECK(!image_on(LEFT, true) && !image_on(IN_USE, true) && !image_on(RIGHT, true));
}

/* From the first frame of its zoom on */
static void opened(void)
{
	test_log_watch(" live");
	CHECK_EQ(picker_open(), 0);
	for (int i = 0; i < 1000 && !lv_obj_is_hidden(face_host()); i++)
		run_for(5);
	CHECK(part("faces") != NULL);
}

static void closed(void)
{
	test_log_watch(NULL);
	picker_close();
	run_for(100);
	CHECK(part("faces") == NULL);
}

/* The name of the card in the middle */
static void names(void)
{
	struct gui_preload_stats before, after;

	gui_preload_stats(&before);
	opened();
	all_live();
	titled("Turn", __LINE__);
	/* The other one, whose glyphs are on no page: they have been asked for */
	drag(330, -220);
	lift(110);
	titled("极简", __LINE__);
	/* The one that is two away now has let its live face go */
	CHECK(lit(shown(LEFT)));
	gui_preload_stats(&after);
	CHECK_EQ(after.fallback, before.fallback);
	/* As if they were still being read: no name, rather than the one before or half of one */
	test_texts_wait = true;
	drag(110, 220);
	lift(330);
	CHECK(lv_obj_is_hidden(title_picture()) && lv_obj_is_hidden(part("title")));
	test_texts_wait = false;
	run_for(60);
	titled("Turn", __LINE__);
	closed();
}

/* A scroll before a face is built, which waits for its end, and one while it is being built. What
 * has been read is not read again, what has been built not built again */
static void scrolled_over(void)
{
	struct gui_preload_stats before, after;
	lv_obj_t *image;

	opened();
	gui_preload_stats(&before);
	s_long = true;
	drag(330, -60);
	run_for(600);
	CHECK(!image_on(RIGHT, true) && !image_on(IN_USE, true) && !image_on(LEFT, true));
	lift(270);
	image = image_on(RIGHT, true);
	CHECK(image != NULL);
	drag(330, -60);
	run_for(300);
	CHECK(image_on(RIGHT, true) == image);
	lift(270);
	CHECK(image_on(RIGHT, true) == image);
	s_long = false;
	all_live();
	CHECK(image_on(RIGHT, false) == image);
	gui_preload_stats(&after);
	printf("  picker: %u files asked for, %u given up\n", after.queued - before.queued,
	       after.cancelled - before.cancelled);
	CHECK_EQ(after.cancelled, before.cancelled);
	closed();
}

/* Opened again, each card shows its face from the first frame to the live one, as it was the last
 * time. That goes when memory is short, and nothing else does */
static void again(void)
{
	static const char *const cards[] = { LEFT, IN_USE, RIGHT };
	struct osal_heap_stats heap, less;
	uint8_t *last[FACES] = { NULL };
	unsigned int turns = 0;
	void *most;

	opened();
	for (; test_log_hits < 1 && turns < 2000; turns++) {
		for (size_t i = 0; i < FACES; i++) {
			CHECK(lit(shown(cards[i])));
			if (!last[i])
				last[i] = copy(shown(cards[i]));
			CHECK(same(shown(cards[i]), last[i]));
		}
		run_for(5);
	}
	CHECK(turns > 5);
	all_live();
	/* With the picker open and its faces live */
	CHECK_EQ(osal_heap_stats(&heap), 0);
	most = osal_malloc(heap.size - heap.used - 2 * SCREEN);
	CHECK(most != NULL);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	picker_trim();
	CHECK_EQ(osal_heap_stats(&less), 0);
	CHECK(less.used + FACES * 170 * 1024 <= heap.used);
	run_for(300);
	for (size_t i = 0; i < FACES; i++) {
		CHECK(lit(shown(cards[i])));
		osal_free(last[i]);
	}
	osal_free(most);
	closed();
}

void test_picker(void)
{
	publish_language("zh");
	run_for(1500);
	CHECK_EQ(gui_face_put_on(IN_USE), 0);
	names();
	scrolled_over();
	again();
	publish_language("en");
	run_for(1500);
}
