// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the breathing session (gui/breath.h). Its time at the corners and between them, that
 * nothing jumps there, the flower's circles, its pixels against a slow and exact drawing of the
 * same circles, that they are the same in whatever parts they are drawn, and the element of a
 * page: what it draws again, when it asks for frames and when not.
 */
#include "harness.h"

#include "gui/breath.h"
#include "gui/compositor.h"
#include "gui/motion.h"
#include "loader/loader.h"
#include "widgets/petals.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PETAL 92
#define SIZE  376

static const struct breath_size size = { PETAL, 48, -51 };

static struct breath at(uint32_t ms, uint32_t minutes)
{
	struct breath b;

	breath_at(&b, ms, minutes);
	return b;
}

static struct breath_flower flower(uint32_t ms)
{
	struct breath b = at(ms, 5);
	struct breath_flower f;

	breath_flower(&f, &b, &size);
	return f;
}

/* Seven breaths are a minute to the ms, and each phase begins and ends where it should */
static void check_corners(void)
{
	struct breath b = at(0, 1), rest;
	uint32_t minute = BREATH_LEAD_MS + 60000;

	CHECK_EQ(b.phase, BREATH_BEFORE);
	CHECK_EQ(b.left_ms, BREATH_LEAD_MS);
	/* It begins as the flower at rest is */
	breath_rest(&rest);
	CHECK_EQ(b.open, rest.open);
	CHECK_EQ(b.rest, rest.rest);
	CHECK_EQ(b.word, 0);
	b = at(1200, 1);
	CHECK_EQ(b.open, 0);
	CHECK_EQ(b.rest, 0);
	b = at(BREATH_LEAD_MS - 1, 1);
	CHECK_EQ(b.phase, BREATH_BEFORE);
	CHECK_EQ(b.left_ms, 1);

	b = at(BREATH_LEAD_MS, 1);
	CHECK_EQ(b.phase, BREATH_IN);
	CHECK_EQ(b.done, 0);
	CHECK_EQ(b.gone_ms, 0);
	CHECK_EQ(b.left_ms, BREATH_IN_MS);
	CHECK_EQ(b.open, 0);
	CHECK_EQ(at(BREATH_LEAD_MS + BREATH_IN_MS / 2, 1).open, BREATH_ONE / 2);
	CHECK_EQ(at(BREATH_LEAD_MS + BREATH_IN_MS - 1, 1).phase, BREATH_IN);
	b = at(BREATH_LEAD_MS + BREATH_IN_MS, 1);
	CHECK_EQ(b.phase, BREATH_OUT);
	CHECK_EQ(b.open, BREATH_ONE);
	CHECK_EQ(b.left_ms, 4571);
	b = at(BREATH_LEAD_MS + 8570, 1);
	CHECK_EQ(b.phase, BREATH_OUT);
	CHECK_EQ(b.left_ms, 1);
	CHECK(b.open <= 1);
	b = at(BREATH_LEAD_MS + 8571, 1);
	CHECK_EQ(b.phase, BREATH_IN);
	CHECK_EQ(b.done, 1);
	CHECK_EQ(b.open, 0);

	CHECK_EQ(breath_begins(0), BREATH_LEAD_MS);
	CHECK_EQ(breath_begins(7), minute);
	CHECK_EQ(breath_begins(35), BREATH_LEAD_MS + 300000);
	CHECK_EQ(at(minute - 1, 1).phase, BREATH_OUT);
	CHECK_EQ(at(minute - 1, 1).done, 6);
	b = at(minute, 1);
	CHECK_EQ(b.phase, BREATH_OVER);
	CHECK_EQ(b.done, 7);
	CHECK_EQ(b.open, 0);
	CHECK_EQ(at(minute, 2).phase, BREATH_IN);
	CHECK_EQ(at(minute, 2).done, 7);
	CHECK_EQ(at(UINT32_MAX, 5).phase, BREATH_OVER);
}

/* Every ms of the longest session: the phases follow each other without a gap, and the flower
 * passes no two ms with more between them than its fastest */
static void check_continuous(void)
{
	struct breath last = at(0, 5);
	unsigned phases = 0;

	for (uint32_t ms = 1; ms <= breath_begins(35); ms++) {
		struct breath b = at(ms, 5);
		int32_t fastest = b.phase == BREATH_BEFORE ? 75 : 32;

		if (last.left_ms > 1) {
			CHECK_EQ(b.phase, last.phase);
			CHECK_EQ(b.gone_ms, last.gone_ms + 1);
			CHECK_EQ(b.left_ms, last.left_ms - 1);
		} else {
			CHECK_EQ(b.gone_ms, 0);
			CHECK_EQ(b.done, last.done + (last.phase == BREATH_OUT));
			phases++;
		}
		CHECK(abs(b.open - last.open) <= fastest);
		CHECK(b.phase != BREATH_IN || last.phase != BREATH_IN || b.open >= last.open - 1);
		CHECK(b.phase != BREATH_OUT || last.phase != BREATH_OUT || b.open <= last.open + 1);
		CHECK(abs(b.word - last.word) <= 1);
		if (test_failures)
			break;
		last = b;
	}
	/* Still, 35 times in and out, over */
	CHECK_EQ(phases, 71);
	CHECK_EQ(last.phase, BREATH_OVER);
}

/* How far the farthest point of a circle has moved between two flowers, in 1/256 px */
static int32_t moved(const struct breath_flower *a, const struct breath_flower *b)
{
	int32_t most = 0;

	for (unsigned i = 0; i < BREATH_PETALS; i++) {
		double x = a->petal[i].x - b->petal[i].x, y = a->petal[i].y - b->petal[i].y;
		int32_t d = (int32_t)sqrt(x * x + y * y) + abs(a->radius - b->radius);

		most = d > most ? d : most;
	}
	return most;
}

/* From frame to frame no circle moves by more than a px and a half, nor by much more or less than
 * in the frame before: no step, at the turns neither. Where it is said to be calm, it is */
static void check_smooth(void)
{
	const uint32_t frame = 16;
	struct breath_flower last = flower(0), before = last;

	for (uint32_t ms = frame; ms < breath_begins(3); ms += frame) {
		struct breath_flower f = flower(ms), later = flower(ms + 100);
		bool lead = ms < BREATH_LEAD_MS;

		CHECK(moved(&f, &last) <= (lead ? 700 : 400));
		CHECK(abs(moved(&f, &last) - moved(&last, &before)) <= (lead ? 70 : 8));
		if (at(ms, 5).calm && at(ms + 100, 5).calm)
			CHECK(moved(&f, &later) < 256);
		before = last;
		last = f;
	}
}

static void check_words(void)
{
	static const struct {
		uint32_t ms;
		uint8_t word;
	} cases[] = {
		{ 400, 0 },
		{ 650, 127 },
		{ 900, 255 },
		{ 1900, 255 },
		{ 2400, 0 },
		{ BREATH_LEAD_MS + 100, 0 },
		{ BREATH_LEAD_MS + 400, 127 },
		{ BREATH_LEAD_MS + 700, 255 },
		{ BREATH_LEAD_MS + 2700, 255 },
		{ BREATH_LEAD_MS + 3500, 0 },
		{ BREATH_LEAD_MS + 4000, 0 },
		{ BREATH_LEAD_MS + 4700, 255 },
		{ BREATH_LEAD_MS + 8071, 0 },
		/* The third breath, and the fourth, which has none */
		{ BREATH_LEAD_MS + 17142 + 2000, 255 },
		{ BREATH_LEAD_MS + 25714 + 2000, 0 },
		{ BREATH_LEAD_MS + 25714 + 6000, 0 },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		CHECK_EQ(at(cases[i].ms, 5).word, cases[i].word);
}

static void check_circles(void)
{
	struct breath b;
	struct breath_flower f = flower(BREATH_LEAD_MS + BREATH_IN_MS);
	int32_t x = 0, y = 0;

	/* Open: the first circle 75 degrees from the top, clockwise, each center a radius away */
	CHECK_EQ(f.radius, PETAL * 256);
	CHECK_EQ(f.reach, 2 * PETAL * 256);
	CHECK_EQ(f.y, 0);
	CHECK(abs(f.petal[0].x - 22750) <= 2);
	CHECK(abs(f.petal[0].y + 6096) <= 2);
	for (unsigned i = 0; i < BREATH_PETALS; i++) {
		double away = sqrt((double)f.petal[i].x * f.petal[i].x +
				   (double)f.petal[i].y * f.petal[i].y);

		CHECK(fabs(away - PETAL * 256) < 3);
		/* As far from the next one */
		double dx = f.petal[i].x - f.petal[(i + 1) % BREATH_PETALS].x;
		double dy = f.petal[i].y - f.petal[(i + 1) % BREATH_PETALS].y;

		CHECK(fabs(sqrt(dx * dx + dy * dy) - PETAL * 256) < 3);
		x += f.petal[i].x;
		y += f.petal[i].y;
	}
	CHECK(abs(x) <= 6 && abs(y) <= 6);

	/* Closed: one on the other, two fifths as large */
	f = flower(BREATH_LEAD_MS);
	CHECK_EQ(f.radius, PETAL * 256 * 2 / 5);
	CHECK_EQ(f.reach, f.radius);
	for (unsigned i = 0; i < BREATH_PETALS; i++)
		CHECK(f.petal[i].x == 0 && f.petal[i].y == 0);

	/* At rest: in its own size, where it is put */
	breath_rest(&b);
	breath_flower(&f, &b, &size);
	CHECK_EQ(f.y, -51 * 256);
	CHECK_EQ(f.radius, 48 * 256 * 832 / 1000);
	CHECK(abs(f.petal[3].y + f.petal[0].y + 2 * 51 * 256) <= 2);
}

static struct petals_ink ink;
static struct petals petals;
static uint16_t *whole, *parts;

static void draw(uint32_t ms, uint16_t *to, const struct petals_box *box)
{
	struct breath_flower f = flower(ms);

	petals_set(&petals, &ink, &f);
	petals_paint(&petals, to + (box->y1 + SIZE / 2) * SIZE + box->x1 + SIZE / 2, SIZE, box);
}

static const struct petals_box all = { -SIZE / 2, -SIZE / 2, SIZE / 2 - 1, SIZE / 2 - 1 };

static void channels(uint16_t color, int *c)
{
	c[0] = (color >> 11) * 255 / 31;
	c[1] = (color >> 5 & 63) * 255 / 63;
	c[2] = (color & 31) * 255 / 31;
}

/*
 * The design: six circles of their own color, each over those before it, half opaque times 0.62 in
 * its middle, 0.72 at three quarters and 0.92 at its rim, with an edge a pixel wide. What is drawn
 * lets the light through as they do, to a step of RGB565 and its half, and its color is on average
 * within 2 % of theirs.
 */
static void check_pixels(uint32_t ms)
{
	static const double teal[3] = { 38, 178, 206 }, green[3] = { 126, 230, 150 };
	struct breath_flower f = flower(ms);
	double off = 0;
	unsigned count = 0, bad = 0;

	draw(ms, whole, &all);
	for (int y = -SIZE / 2; y < SIZE / 2; y += 7) {
		for (int x = -SIZE / 2; x < SIZE / 2; x += 3) {
			double want[3] = { 0 }, dark = 1, light = 0;
			int got[3];

			for (unsigned i = 0; i < BREATH_PETALS; i++) {
				double dx = x + 0.5 - f.petal[i].x / 256.0;
				double dy = y + 0.5 - f.petal[i].y / 256.0;
				double d = sqrt(dx * dx + dy * dy), r = f.radius / 256.0;
				double u = d < r ? d / r : 1, a, t = (i > 3 ? 6 - i : i) / 3.0;

				if (d >= r + 0.5)
					continue;
				/* As far along as (1 - cos(60 i)) / 2 */
				t = t == 0 ? 0 : t < 0.5 ? 0.25 : t < 1 ? 0.75 : 1;
				a = u < 0.75 ? 0.62 + 0.1 * u / 0.75 : 0.72 + 0.8 * (u - 0.75);
				a *= 0.5 * (d > r - 0.5 ? r + 0.5 - d : 1);
				dark *= 1 - a;
				for (unsigned c = 0; c < 3; c++)
					want[c] = want[c] * (1 - a) +
						  (teal[c] + (green[c] - teal[c]) * t) * a;
			}
			channels(whole[(y + SIZE / 2) * SIZE + x + SIZE / 2], got);
			/* Its hue is not known, so a bound: from the darker of the two ends to the
			 * brighter one of green, the channel that says most */
			light = got[1];
			if (light < (1 - dark) * teal[1] - 16 ||
			    light > (1 - dark) * green[1] + 16) {
				printf("  %d %d: %d for %d\n", x, y, got[1],
				       (int)((1 - dark) * 204));
				bad++;
			}
			if (dark == 1) {
				if (whole[(y + SIZE / 2) * SIZE + x + SIZE / 2] != 0)
					bad++;
				continue;
			}
			for (unsigned c = 0; c < 3; c++, count++)
				off += fabs(got[c] - want[c]);
		}
	}
	CHECK_EQ(bad, 0);
	CHECK(count > 500);
	CHECK(off / count < 5.1);
	if (off / count >= 5.1)
		printf("  %u ms: %d/100 off\n", (unsigned)ms, (int)(off * 100 / count));
}

/* All that is not black is in its box, which is no larger than the circles need */
static void check_box(uint32_t ms)
{
	struct breath_flower f = flower(ms);
	struct petals_box box = petals_box(&f);
	unsigned beside = 0;

	draw(ms, whole, &all);
	for (int y = all.y1; y <= all.y2; y++)
		for (int x = all.x1; x <= all.x2; x++)
			if (whole[(y - all.y1) * SIZE + x - all.x1] &&
			    (x < box.x1 || x > box.x2 || y < box.y1 || y > box.y2))
				beside++;
	CHECK_EQ(beside, 0);
	for (unsigned i = 0; i < BREATH_PETALS; i++) {
		CHECK((f.petal[i].x + f.radius) >> 8 <= box.x2 + 1);
		CHECK((f.petal[i].y + f.radius) >> 8 <= box.y2 + 1);
	}
	CHECK((box.x2 - box.x1 + 1) * 256 <= 2 * f.reach + 768);
	CHECK((box.y2 - box.y1 + 1) * 256 <= 2 * f.reach + 768);
}

static unsigned roll(uint32_t *seed, unsigned range)
{
	*seed = *seed * 1664525U + 1013904223U;
	return (*seed >> 8) % range;
}

/* A part has the pixels the whole has there, and none beside it is written */
static void check_parts(void)
{
	uint32_t seed = 5;

	for (unsigned round = 0; round < 60; round++) {
		uint32_t ms = roll(&seed, 12000);
		struct petals_box box;
		unsigned wrong = 0;

		box.x1 = (int)roll(&seed, SIZE) - SIZE / 2;
		box.x2 = box.x1 + (int)roll(&seed, (unsigned)(SIZE / 2 - box.x1));
		box.y1 = (int)roll(&seed, SIZE) - SIZE / 2;
		box.y2 = box.y1 + (int)roll(&seed, (unsigned)(SIZE / 2 - box.y1));
		draw(ms, whole, &all);
		memset(parts, 0x5a, SIZE * SIZE * 2);
		draw(ms, parts, &box);
		for (int y = all.y1; y <= all.y2; y++)
			for (int x = all.x1; x <= all.x2; x++) {
				unsigned i = (unsigned)((y - all.y1) * SIZE + x - all.x1);
				bool in = x >= box.x1 && x <= box.x2 && y >= box.y1 && y <= box.y2;

				wrong += parts[i] != (in ? whole[i] : 0x5a5a);
			}
		CHECK_EQ(wrong ? (int)round : -1, -1);
	}
}

/* Where the flower turns, a frame moves an edge by a fraction of a pixel, and the pixels show just
 * that: something changes, and nothing by as much as the edge of a circle that jumps by one */
static void check_steps(void)
{
	for (uint32_t ms = BREATH_LEAD_MS + BREATH_IN_MS - 240;
	     ms < BREATH_LEAD_MS + BREATH_IN_MS + 240; ms += 48) {
		struct breath_flower a = flower(ms), b = flower(ms + 48);
		int32_t way = moved(&a, &b);
		int most = 0;
		unsigned changed = 0;

		draw(ms, whole, &all);
		draw(ms + 48, parts, &all);
		for (unsigned i = 0; i < SIZE * SIZE; i++) {
			int one[3], two[3];

			channels(whole[i], one);
			channels(parts[i], two);
			most = LV_MAX(most, abs(one[1] - two[1]));
			changed += whole[i] != parts[i];
		}
		/* The edge of a circle is up to 0.46 * 230 = 106 bright, worked out to an eighth of
		 * a pixel, and a step of green is 4 */
		CHECK(most <= way * 106 / 256 + 13 + 8);
		if (most > way * 106 / 256 + 13 + 8)
			printf("  %u ms: %d for %d/256 px\n", (unsigned)ms, most, (int)way);
		CHECK(way < 8 || changed > 0);
	}
}

/* Pictures that are worked out, drawn on a canvas among other things */
#define CANVAS 60
static struct {
	uint16_t memory[256];
	size_t size;
	bool pending;
	unsigned copies, fail;
} band;

static void *band_open(const lv_draw_buf_t *to, size_t *bytes)
{
	LV_UNUSED(to);
	*bytes = band.size;
	return band.size ? band.memory : NULL;
}

static int band_copy(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		     unsigned width, unsigned height)
{
	CHECK(!band.pending);
	if (++band.copies == band.fail)
		return -1;
	for (unsigned y = 0; y < height; y++)
		memcpy(to + y * to_stride, from + y * from_stride, width * 2);
	band.pending = true;
	return 0;
}

static int band_wait(void)
{
	band.pending = false;
	return 0;
}

static unsigned painted;

/* Each pixel says where it is, and which picture it is of */
static void paint_places(void *user, uint16_t *to, unsigned stride, const lv_area_t *area)
{
	uint16_t base = *(const uint16_t *)user;

	for (int32_t y = area->y1; y <= area->y2; y++, to += stride)
		for (int32_t x = area->x1; x <= area->x2; x++, painted++)
			to[x - area->x1] = (uint16_t)(base + y * CANVAS + x);
}

static void check_rows(void)
{
	static const struct gui_bands with = { band_open, band_copy, band_wait, NULL };
	static uint16_t pixels[CANVAS * CANVAS], first = 10000, second = 20000;
	lv_obj_t *canvas = lv_canvas_create(lv_screen_active());
	lv_area_t clip = { 5, 7, 54, 51 }, a = { -10, 0, 30, 40 }, b = { 20, 30, 80, 80 };
	lv_area_t none = { 0, 0, 59, 6 }, mark = { 25, 32, 28, 34 };
	lv_draw_fill_dsc_t white;
	lv_layer_t layer;

	lv_canvas_set_buffer(canvas, pixels, CANVAS, CANVAS, LV_COLOR_FORMAT_RGB565);
	lv_draw_fill_dsc_init(&white);
	white.color = lv_color_white();
	gui_scene_bands(&with);
	for (unsigned round = 0; round < 4; round++) {
		unsigned wrong = 0;

		/* Straight into the canvas, in bands of one row and of several, and with a copy
		 * that does not start */
		band.size = round == 0 ? 0 : round == 1 ? 200 : 512;
		band.fail = round == 3 ? 2 : 0;
		band.copies = painted = 0;
		memset(pixels, 0, sizeof(pixels));
		lv_canvas_init_layer(canvas, &layer);
		layer._clip_area = clip;
		CHECK(gui_rows_draw(&layer, &none, paint_places, &first));
		CHECK(gui_rows_draw(&layer, &a, paint_places, &first));
		CHECK(gui_rows_draw(&layer, &b, paint_places, &second));
		lv_draw_fill(&layer, &white, &mark);
		CHECK_EQ(painted, 0);
		lv_canvas_finish_layer(canvas, &layer);
		CHECK(round == 0 || band.copies > 0);
		CHECK(!band.pending);
		/* Only what is in the clip was asked for */
		CHECK_EQ(painted, 26 * 34 + 35 * 22);
		for (int y = 0; y < CANVAS; y++)
			for (int x = 0; x < CANVAS; x++) {
				bool in = x >= 5 && x <= 54 && y >= 7 && y <= 51;
				uint16_t place = (uint16_t)(y * CANVAS + x), want = 0;

				if (in && x <= 30 && y <= 40)
					want = first + place;
				if (in && x >= 20 && y >= 30)
					want = second + place;
				if (x >= 25 && x <= 28 && y >= 32 && y <= 34)
					want = 0xffff;
				wrong += pixels[y * CANVAS + x] != want;
			}
		CHECK_EQ(wrong, 0);
	}

	/* As many as there is room for in a frame, and room again after it */
	for (unsigned round = 0; round < 2; round++) {
		lv_canvas_init_layer(canvas, &layer);
		for (unsigned i = 0; i < 4; i++)
			CHECK(gui_rows_draw(&layer, &a, paint_places, &first));
		CHECK(!gui_rows_draw(&layer, &a, paint_places, &first));
		lv_canvas_finish_layer(canvas, &layer);
	}
	/* A faded layer takes none */
	lv_canvas_init_layer(canvas, &layer);
	layer.opa = LV_OPA_50;
	CHECK(!gui_rows_draw(&layer, &a, paint_places, &first));
	layer.opa = LV_OPA_COVER;
	lv_canvas_finish_layer(canvas, &layer);
	gui_scene_bands(NULL);
	lv_obj_delete(canvas);
}

/* What the display is told to draw again, but while it draws, when LVGL asks for the size of a part
 * of the buffer in the same way */
static lv_area_t s_dirty;
static unsigned s_marks;
static bool s_rendering;

/* The word whose opacity in the next frame is wanted, and that, -1 before the frame */
static lv_obj_t *s_word;
static int s_first;

static void on_render(lv_event_t *e)
{
	s_rendering = lv_event_get_code(e) == LV_EVENT_RENDER_START;
	if (s_word && s_first < 0)
		s_first = lv_obj_get_style_opa(s_word, 0);
}

static void on_dirty(lv_event_t *e)
{
	const lv_area_t *a = lv_event_get_param(e);

	if (s_rendering)
		return;
	if (s_marks++ == 0)
		s_dirty = *a;
	else
		s_dirty = (lv_area_t){ LV_MIN(s_dirty.x1, a->x1), LV_MIN(s_dirty.y1, a->y1),
				       LV_MAX(s_dirty.x2, a->x2), LV_MAX(s_dirty.y2, a->y2) };
}

/* Turns of the gui for so long: how many frames were drawn */
static unsigned turns(uint32_t ms)
{
	uint32_t began = osal_time_ms();
	unsigned frames = frames_drawn();

	s_marks = 0;
	while (osal_time_ms() - began < ms) {
		lv_timer_handler();
		osal_sleep_ms(1);
	}
	return frames_drawn() - frames;
}

/* Frames there can be in so many ms */
#define FRAMES(ms) ((ms) / CONFIG_LV_DEF_REFR_PERIOD)

static uint8_t opacity(lv_obj_t *obj)
{
	return lv_obj_get_style_opa(obj, 0);
}

static void check_element(void)
{
	lv_display_t *disp = lv_display_get_default();
	lv_subject_t *start = lv_subject_create(LV_SUBJECT_TYPE_INT);
	lv_subject_t *length = lv_subject_create(LV_SUBJECT_TYPE_INT);
	lv_obj_t *page, *obj, *word;
	uint32_t began;

	CHECK_EQ(test_component("t_breath_bad", "S:test/xml/breath_bad.xml"), 0);
	CHECK(loader_create(lv_screen_active(), "t_breath_bad") == NULL);
	loader_component_drop("t_breath_bad");

	CHECK_EQ(test_component("t_breath", "S:test/xml/breath.xml"), 0);
	CHECK_EQ(loader_subject("t_breath", "s.start", start), 0);
	CHECK_EQ(loader_subject("t_breath", "s.length", length), 0);
	page = loader_create(lv_screen_active(), "t_breath");
	CHECK(page != NULL);
	if (!page)
		return;
	obj = lv_obj_find_by_name(page, "flower");
	word = lv_obj_find_by_name(page, "word");
	CHECK(!lv_obj_is_clickable(obj));
	turns(100);
	/* No session: at rest, nothing moves and nothing is drawn */
	CHECK_EQ(turns(300), 0);
	CHECK_EQ(opacity(word), 0);

	/* A session: a frame each time there can be one, all in the box of the flower and of the
	 * word, and work that waits for a rest waits */
	lv_display_add_event_cb(disp, on_dirty, LV_EVENT_INVALIDATE_AREA, NULL);
	lv_display_add_event_cb(disp, on_render, LV_EVENT_RENDER_START, NULL);
	lv_display_add_event_cb(disp, on_render, LV_EVENT_RENDER_READY, NULL);
	began = osal_time_ms();
	lv_subject_set_int(start, (int32_t)began);
	lv_subject_set_int(length, 1);
	CHECK(turns(300) >= FRAMES(300) * 9 / 10);
	CHECK(gui_motion_busy());
	/* From the flower at rest at 120, 70 down to the middle, 120, 100. The word is not there
	 * yet */
	CHECK(s_dirty.x1 >= 120 - 60 && s_dirty.x2 <= 120 + 60);
	CHECK(s_dirty.y1 >= 70 - 40 && s_dirty.y2 <= 100 + 50);
	turns(700);
	CHECK_EQ(opacity(word), 255);

	/* Between closing and the first breath nothing changes: no frame, and calm */
	turns(began + 2420 - osal_time_ms());
	CHECK_EQ(turns(100), 0);
	CHECK(!gui_motion_busy());
	/* The first breath */
	turns(began + BREATH_LEAD_MS + 1000 - osal_time_ms());
	CHECK(gui_motion_busy());
	CHECK(turns(500) >= FRAMES(500) * 9 / 10);
	CHECK(s_dirty.x1 >= 120 - 80 && s_dirty.x2 <= 120 + 80);
	CHECK(s_dirty.y1 >= 100 - 80 && s_dirty.y2 <= 100 + 80);

	/* Out of sight it stops at once, and in sight again it is where it belongs by then */
	lv_obj_set_hidden(page, true);
	turns(40);
	CHECK(!gui_motion_busy());
	CHECK_EQ(turns(300), 0);
	osal_sleep_ms(began + BREATH_LEAD_MS + 4500 - osal_time_ms());
	CHECK(opacity(word) > 200);
	lv_obj_set_hidden(page, false);
	CHECK(turns(200) >= FRAMES(200) * 8 / 10);
	CHECK(gui_motion_busy());
	/* 700 ms into breathing out: 600 of 600 */
	CHECK_EQ(at(osal_time_ms() - began, 1).phase, BREATH_OUT);
	CHECK(abs(opacity(word) - at(osal_time_ms() - began, 1).word) < 12);

	/* From open to closed at once: where the flower was is drawn again too */
	lv_subject_set_int(start, (int32_t)(osal_time_ms() - BREATH_LEAD_MS - BREATH_IN_MS));
	turns(40);
	s_marks = 0;
	lv_subject_set_int(start, (int32_t)(osal_time_ms() - BREATH_LEAD_MS));
	CHECK(s_marks > 0 && s_dirty.x1 <= 120 - 70 && s_dirty.x2 >= 120 + 70);
	CHECK(s_dirty.y1 <= 100 - 70 && s_dirty.y2 >= 100 + 70);

	/* In the dark the gui takes no turns. The first frame in the light is of the moment it is
	 * drawn: from 200 ms before the end of breathing in, the word gone, to 700 ms after it */
	began = osal_time_ms() - BREATH_LEAD_MS - 3800;
	lv_subject_set_int(start, (int32_t)began);
	turns(40);
	CHECK_EQ(opacity(word), 0);
	osal_sleep_ms(900);
	s_word = word;
	s_first = -1;
	lv_obj_invalidate(lv_screen_active());
	lv_timer_ready(lv_display_get_refr_timer(disp));
	turns(20);
	s_word = NULL;
	CHECK(s_first > 200);

	/* Its end by its own clock, and by its owner's word */
	began = osal_time_ms() - breath_begins(7) + 50;
	lv_subject_set_int(start, (int32_t)began);
	turns(120);
	CHECK(!gui_motion_busy());
	CHECK_EQ(turns(200), 0);
	began = osal_time_ms() - BREATH_LEAD_MS - 1500;
	lv_subject_set_int(start, (int32_t)began);
	CHECK(turns(100) > 0);
	CHECK(gui_motion_busy());
	lv_subject_set_int(length, 0);
	CHECK(!gui_motion_busy());
	turns(40);
	CHECK_EQ(turns(200), 0);

	/* Deleted while it moves */
	lv_subject_set_int(length, 1);
	turns(40);
	CHECK(gui_motion_busy());
	lv_obj_delete(page);
	CHECK(!gui_motion_busy());
	lv_display_remove_event_cb_with_user_data(disp, on_dirty, NULL);
	lv_display_remove_event_cb_with_user_data(disp, on_render, NULL);
	loader_component_drop("t_breath");
}

void test_breath(void)
{
	check_corners();
	check_continuous();
	check_smooth();
	check_words();
	check_circles();
}

void test_breath_picture(void)
{
	uint32_t t;

	whole = osal_malloc(SIZE * SIZE * 2);
	parts = osal_malloc(SIZE * SIZE * 2);
	CHECK(whole && parts);
	if (whole && parts) {
		petals_mix(&ink);
		check_pixels(0);
		check_pixels(BREATH_LEAD_MS);
		check_pixels(BREATH_LEAD_MS + 1500);
		check_pixels(BREATH_LEAD_MS + 2300);
		check_pixels(BREATH_LEAD_MS + BREATH_IN_MS);
		for (uint32_t ms = 0; ms < 7000; ms += 610)
			check_box(ms);
		check_parts();
		check_steps();
		/* An instruction is a ns here: what a frame takes, for the design's table */
		for (uint32_t ms = BREATH_LEAD_MS; ms <= BREATH_LEAD_MS + 4000; ms += 1000) {
			struct breath_flower f = flower(ms);
			struct petals_box box = petals_box(&f);

			t = osal_time_ms();
			for (unsigned i = 0; i < 100; i++)
				draw(ms, whole, &box);
			printf("  %u ms: %d x %d px, %u instructions\n", (unsigned)ms,
			       (int)(box.x2 - box.x1 + 1), (int)(box.y2 - box.y1 + 1),
			       (unsigned)((osal_time_ms() - t) * 10000));
		}
	}
	osal_free(whole);
	osal_free(parts);
}

void test_breath_element(void)
{
	check_rows();
	check_element();
}
