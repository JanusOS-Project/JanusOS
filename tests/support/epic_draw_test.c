// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise LVGL dispatch and output recovery on a device.
 */
#include "screen/epic.h"
#include "trace/ui.h"
#include "wm/display.h"
#include "lvgl.h"
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/irq.h>
#include <zephyr/devicetree.h>
#include <string.h>
#include <stdlib.h>

LOG_MODULE_REGISTER(draw_test, CONFIG_JANUS_DRAW_TEST_LOG_LEVEL);

#define MAX_SIDE 224
#define PIXELS	 (MAX_SIDE * MAX_SIDE)
#define REPS	 5
static uint16_t output[PIXELS + 32] __aligned(32), reference[PIXELS];
static uint32_t source[PIXELS] __aligned(32);
static lv_obj_t *canvas;
static const int sizes[] = { 24, 48, 80, 81, 128, 224 };
enum operation {
	SOLID,
	FILL,
	COPY,
	BLEND,
	ARGB,
	COVERAGE,
	REDUCE,
	GROW,
	TURN,
	DIAGONAL,
	TRANSLUCENT,
	CLIPPED,
	ROUND,
	FAULT,
	INTERIOR,
	HALF_TURN,
	REVERSE,
	SHRINK,
	NEAREST,
	OFFSET,
	SECOND_FAULT,
	OPERATIONS
};
static unsigned index_test, errors;
static uint32_t times[REPS];

static int cmp(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return (x > y) - (x < y);
}

static void pattern(unsigned n, enum operation op)
{
	for (unsigned i = 0; i < n * n; i++) {
		unsigned x = i % n, y = i / n;
		unsigned r = x * 255 / n, g = y * 255 / n, b = (x + y) * 127 / n;
		unsigned a = 32 + (x * 2 + y) * 72 / n;
		if (op == NEAREST)
			((uint16_t *)source)[i] = ((x ^ y) & 1) ? 0xffff : 0;
		else if (op == COVERAGE)
			((uint8_t *)source)[i] = a;
		else if (op == ARGB || op == TRANSLUCENT || op == CLIPPED)
			source[i] = (a << 24) | (r << 16) | (g << 8) | b;
		else
			((uint16_t *)source)[i] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
	}
}

static void draw(int n, enum operation op)
{
	lv_area_t rect = { 0, 0, n - 1, n - 1 };
	lv_layer_t layer;
	lv_image_dsc_t img = { 0 };
	lv_canvas_init_layer(canvas, &layer);
	if (op == INTERIOR)
		layer._clip_area = (lv_area_t){ n / 4, n / 4, 3 * n / 4 - 1, 3 * n / 4 - 1 };
	if (op == CLIPPED || op == OFFSET)
		layer._clip_area = (lv_area_t){ 5, 3, n - 8, n - 9 };
	if (op == SOLID || op == FILL || op == ROUND) {
		lv_draw_fill_dsc_t fill;
		lv_draw_fill_dsc_init(&fill);
		fill.opa = op == FILL ? 127 : 255;
		fill.radius = op == ROUND ? 9 : 0;
		fill.color = lv_color_hex(0xff5634);
		lv_draw_fill(&layer, &fill, &rect);
	} else {
		lv_draw_image_dsc_t d;
		bool argb = op == ARGB || op == TRANSLUCENT || op == CLIPPED;
		lv_draw_image_dsc_init(&d);
		img.header.magic = LV_IMAGE_HEADER_MAGIC;
		img.header.w = img.header.h = n;
		img.header.cf = argb	       ? LV_COLOR_FORMAT_ARGB8888 :
				op == COVERAGE ? LV_COLOR_FORMAT_A8 :
						 LV_COLOR_FORMAT_RGB565;
		img.header.stride = n * (argb ? 4 : op == COVERAGE ? 1 : 2);
		img.data = (uint8_t *)source;
		img.data_size = img.header.stride * n;
		d.src = &img;
		d.opa = op == BLEND || op == FAULT || op == SECOND_FAULT || op == OFFSET ? 127 :
											   255;
		d.pivot = (lv_point_t){ n / 2, n / 2 };
		d.rotation = op == TURN			      ? 900 :
			     op == HALF_TURN		      ? 1800 :
			     op == REVERSE		      ? -900 :
			     op == DIAGONAL || op == INTERIOR ? 450 :
								0;
		d.scale_x = d.scale_y = op == REDUCE || op == TRANSLUCENT ? 192 :
					op == GROW			  ? 384 :
									    256;
		if (op == OFFSET) {
			d.pivot = (lv_point_t){ n / 3, n / 4 };
			d.rotation = 900;
		}
		if (op == NEAREST)
			d.antialias = false;
		if (op == SHRINK || op == NEAREST)
			d.scale_x = d.scale_y = 230;
		d.recolor = lv_color_hex(0xf78924);
		lv_draw_image(&layer, &d, &rect);
	}
	lv_canvas_finish_layer(canvas, &layer);
}

static unsigned delta(uint16_t a, uint16_t b)
{
	return MAX(abs((a >> 11) - (b >> 11)),
		   MAX(abs(((a >> 5) & 63) - ((b >> 5) & 63)), abs((a & 31) - (b & 31))));
}

static void compare(unsigned n, enum operation op, enum epic_policy mode)
{
	unsigned peak = 0, beyond = 0, guards = 0;
	unsigned count = ui_trace_total(UI_EPIC_DONE).count;
	unsigned retries = ui_trace_total(UI_EPIC_RETRY).count;
	bool fault = op == FAULT || op == SECOND_FAULT;
	unsigned reps = fault ? 1 : REPS;
	epic_draw_policy(mode);
	for (unsigned k = 0; k < reps; k++) {
		uint32_t stamp;
		memset(output, 0x55, sizeof(output));
		if (op == FAULT && mode == EPIC_FORCE)
			irq_disable(DT_IRQN(DT_CHOSEN(janus_blitter)));
		if (op == SECOND_FAULT && mode == EPIC_FORCE)
			epic_draw_fail_second();
		stamp = k_cycle_get_32();
		draw(n, op);
		times[k] = k_cyc_to_us_floor32(k_cycle_get_32() - stamp);
		if (op == FAULT && mode == EPIC_FORCE)
			irq_enable(DT_IRQN(DT_CHOSEN(janus_blitter)));
		for (unsigned i = 0; i < 16; i++)
			guards += output[i] != 0x5555 || output[16 + n * n + i] != 0x5555;
	}
	if (mode == EPIC_SOFTWARE)
		memcpy(reference, output + 16, n * n * 2);
	for (unsigned i = 0; i < n * n; i++) {
		unsigned d = delta(output[16 + i], reference[i]);
		peak = MAX(peak, d);
		beyond += d > 2;
	}
	count = ui_trace_total(UI_EPIC_DONE).count - count;
	retries = ui_trace_total(UI_EPIC_RETRY).count - retries;
	qsort(times, reps, sizeof(*times), cmp);
	LOG_INF("sample %u %d %d %u %u %u %u %u %u", n, op, mode, times[reps / 2], count, retries,
		peak, beyond, guards);
	if (guards ||
	    (mode == EPIC_AUTO && ((op == SOLID && n == 81) || op == HALF_TURN) &&
	     (count || retries || peak)) ||
	    (mode == EPIC_SOFTWARE && (count || retries)) ||
	    ((op == ROUND || op == NEAREST) && (count || retries || peak)) ||
	    (op == SECOND_FAULT && mode == EPIC_FORCE && (count != 1 || retries != 1 || beyond)) ||
	    (op == FAULT && mode == EPIC_FORCE && (peak || retries != 1)) || (!fault && retries) ||
	    (op <= COVERAGE && beyond) || (mode == EPIC_AUTO && beyond) ||
	    (mode == EPIC_FORCE && op != ROUND && op != NEAREST && !fault && count < reps) ||
	    (mode == EPIC_AUTO && n == 128 &&
	     (op == REDUCE || op == TURN || op == INTERIOR || op == ARGB) && count < reps))
		errors++;
}

/* A band from the draw unit's memory to a part of the output, and whether just that has changed */
static bool band(const lv_draw_buf_t *to, const lv_area_t *part, bool fails)
{
	unsigned w = lv_area_get_width(part), h = lv_area_get_height(part), pitch = ROUND_UP(w, 2);
	uint16_t *dst = output + part->y1 * MAX_SIDE + part->x1, *memory;
	size_t size = 0;
	bool failed;

	memory = epic_bands_open(to, &size);
	if (!memory || size < pitch * h * 2)
		return false;
	memset(output, 0x55, sizeof(output));
	for (unsigned i = 0; i < pitch * h; i++)
		memory[i] = i * 7919;
	if (fails)
		irq_disable(DT_IRQN(DT_CHOSEN(janus_blitter)));
	failed = epic_band_copy(dst, MAX_SIDE, memory, pitch, w, h) || epic_band_wait();
	if (fails)
		irq_enable(DT_IRQN(DT_CHOSEN(janus_blitter)));
	for (int i = 0; i < MAX_SIDE * MAX_SIDE; i++) {
		int x = i % MAX_SIDE - part->x1, y = i / MAX_SIDE - part->y1;
		bool in = x >= 0 && x < (int)w && y >= 0 && y < (int)h;

		if (in ? !fails && output[i] != (uint16_t)((y * pitch + x) * 7919) :
			 output[i] != 0x5555)
			return false;
	}
	/* What failed is there still, for the CPU to copy */
	for (unsigned i = 0; i < pitch * h; i++)
		if (memory[i] != (uint16_t)(i * 7919))
			return false;
	return failed == fails;
}

/* Bands of every color darkened by each step, against what the CPU makes of them (sample_dim()):
 * one step of a channel apart at most, nothing beside it changed, and the band still whole. Reports
 * how many pixels differ and how long one of all the output takes, beside a copy */
static unsigned dimmed(const lv_draw_buf_t *to)
{
	unsigned wrong = 0, apart = 0, peak = 0;
	uint32_t us[2];

	for (unsigned light = 1; light < 32; light++) {
		unsigned w = MAX_SIDE - 7, h, differ = 0;
		size_t size = 0;
		uint16_t *memory = epic_bands_open(to, &size);

		if (!memory)
			return 1;
		h = MIN(MAX_SIDE - 1, size / (MAX_SIDE * 2));
		memset(output, 0x55, sizeof(output));
		for (unsigned i = 0; i < MAX_SIDE * h; i++)
			memory[i] = (i + light * 2048) * 7919;
		if (epic_band_dim(output + MAX_SIDE + 3, MAX_SIDE, memory, MAX_SIDE, w, h, light) ||
		    epic_band_wait())
			wrong++;
		for (unsigned i = 0; i < PIXELS; i++) {
			unsigned x = i % MAX_SIDE - 3, y = i / MAX_SIDE - 1;
			uint16_t px = (y * MAX_SIDE + x + light * 2048) * 7919;
			unsigned d;

			if (x >= w || y >= h) {
				wrong += output[i] != 0x5555;
				continue;
			}
			px = ((px >> 11) * light / 32) << 11 | ((px >> 5 & 63) * light / 32) << 5 |
			     (px & 31) * light / 32;
			d = delta(output[i], px);
			differ += d != 0;
			peak = MAX(peak, d);
		}
		for (unsigned i = 0; i < MAX_SIDE * h; i++)
			wrong += memory[i] != (uint16_t)((i + light * 2048) * 7919);
		apart = MAX(apart, differ);
	}
	for (unsigned dims = 0; dims < 2; dims++) {
		size_t size = 0;
		uint16_t *memory = epic_bands_open(to, &size);
		unsigned h = MIN(MAX_SIDE, size / (MAX_SIDE * 2));
		uint32_t stamp = k_cycle_get_32();

		wrong +=
			(dims ? epic_band_dim(output, MAX_SIDE, memory, MAX_SIDE, MAX_SIDE, h, 16) :
				epic_band_copy(output, MAX_SIDE, memory, MAX_SIDE, MAX_SIDE, h)) ||
			epic_band_wait();
		us[dims] = k_cyc_to_us_floor32(k_cycle_get_32() - stamp);
	}
	LOG_INF("dimmed wrong %u, %u steps apart at most, in %u pixels of a band; %u us, a copy %u",
		wrong, peak, apart, us[1], us[0]);
	return wrong + (peak > 1);
}

/* Taking the memory while the draw unit still writes: its fill is complete then */
static bool drained(const lv_draw_buf_t *to)
{
	lv_area_t rect = { 0, 0, MAX_SIDE - 1, MAX_SIDE - 1 };
	lv_draw_fill_dsc_t fill;
	lv_layer_t layer;
	size_t size;
	bool done;

	memset(output, 0x55, sizeof(output));
	lv_canvas_set_buffer(canvas, output, MAX_SIDE, MAX_SIDE, LV_COLOR_FORMAT_RGB565);
	lv_canvas_init_layer(canvas, &layer);
	lv_draw_fill_dsc_init(&fill);
	fill.color = lv_color_white();
	lv_draw_fill(&layer, &fill, &rect);
	lv_draw_dispatch_layer(NULL, &layer);
	done = epic_bands_open(to, &size) != NULL;
	for (unsigned i = 0; i < PIXELS; i++)
		done &= output[i] == 0xffff;
	lv_canvas_finish_layer(canvas, &layer);
	return done;
}

/* Copies of bands of any shape, one that is lost and one after it; and no memory where a copy could
 * touch what is not the buffer's, or without the device */
static unsigned bands(void)
{
	static const lv_area_t parts[] = { { 0, 0, 223, 99 },  { 0, 3, 223, 148 },
					   { 3, 5, 63, 51 },   { 1, 0, 223, 30 },
					   { 7, 9, 7, 9 },     { 0, 190, 223, 223 },
					   { 200, 1, 210, 1 }, { 16, 16, 31, 200 } };
	lv_draw_buf_t to = { .header = { .cf = LV_COLOR_FORMAT_RGB565,
					 .w = MAX_SIDE,
					 .h = MAX_SIDE,
					 .stride = MAX_SIDE * 2 },
			     .data = (uint8_t *)output,
			     .data_size = PIXELS * 2 };
	lv_draw_buf_t bad = to;
	unsigned wrong = 0;
	uint32_t stamp;
	size_t size;

	epic_draw_policy(EPIC_AUTO);
	for (unsigned i = 0; i < ARRAY_SIZE(parts); i++) {
		wrong += !band(&to, &parts[i], false);
		wrong += !band(&to, &parts[i], true);
		wrong += !band(&to, &parts[i], false);
	}
	bad.data += 16;
	wrong += epic_bands_open(&bad, &size) != NULL;
	bad = to;
	bad.header.h = MAX_SIDE - 1;
	bad.header.w = bad.header.h;
	bad.header.stride = bad.header.w * 2;
	bad.data_size = bad.header.stride * bad.header.h;
	wrong += epic_bands_open(&bad, &size) != NULL;
	epic_draw_policy(EPIC_SOFTWARE);
	wrong += epic_bands_open(&to, &size) != NULL;
	epic_draw_policy(EPIC_FORCE);
	wrong += !drained(&to);
	wrong += dimmed(&to);
	stamp = k_cycle_get_32();
	wrong += !band(&to, &parts[1], false);
	LOG_INF("bands %u wrong %u, one of %u pixels %u us", 3 * (unsigned)ARRAY_SIZE(parts) + 6,
		wrong, lv_area_get_size(&parts[1]), k_cyc_to_us_floor32(k_cycle_get_32() - stamp));
	return wrong;
}

void epic_draw_test(void);
void epic_draw_test(void)
{
	unsigned n;
	enum operation op;
	if (index_test >= ARRAY_SIZE(sizes) * OPERATIONS || k_uptime_get() < 3000)
		return;
	/* The GUI thread rests while the screen is off */
	wm_display_used();
	if (!canvas) {
		canvas = lv_canvas_create(lv_layer_sys());
		lv_obj_set_hidden(canvas, true);
	}
	n = sizes[index_test / OPERATIONS];
	op = index_test % OPERATIONS;
	index_test++;
	lv_canvas_set_buffer(canvas, output + 16, n, n, LV_COLOR_FORMAT_RGB565);
	pattern(n, op);
	compare(n, op, EPIC_SOFTWARE);
	compare(n, op, EPIC_FORCE);
	compare(n, op, EPIC_AUTO);
	epic_draw_policy(CONFIG_JANUS_EPIC_POLICY);
	if (index_test == ARRAY_SIZE(sizes) * OPERATIONS) {
		errors += bands();
		lv_obj_delete(canvas);
		epic_draw_policy(CONFIG_JANUS_EPIC_POLICY);
		LOG_INF("complete %u errors %u", index_test, errors);
	}
}
