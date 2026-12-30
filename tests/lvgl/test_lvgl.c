// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * LVGL as we build it: the release the manifest pins, set up by its Kconfig, drawing a label
 * into a frame buffer in memory. It prints what it drew, so a second run that draws
 * differently shows up.
 */
#include "lvgl.h"
#include "osal/osal.h"

#include <stdio.h>
#include <stdlib.h>

#define W 96
#define H 24

static uint16_t s_fb[W * H];
static int s_failures;
static int s_flushes;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

/* Direct mode draws straight into s_fb, so there is nothing to copy */
static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	LV_UNUSED(area);
	LV_UNUSED(px);
	s_flushes++;
	lv_display_flush_ready(disp);
}

/* The label's pixels, one row per line: '#' lit, '.' black */
static unsigned int print_fb(void)
{
	unsigned int lit = 0;

	for (int y = 0; y < H; y++) {
		char row[W + 1];

		for (int x = 0; x < W; x++) {
			bool on = s_fb[y * W + x] != 0;

			row[x] = on ? '#' : '.';
			lit += on;
		}
		row[W] = '\0';
		printf("%s\n", row);
	}
	return lit;
}

static void runner(void *arg)
{
	lv_display_t *disp;
	lv_obj_t *label;
	unsigned int lit;

	(void)arg;
	printf("LVGL %d.%d.%d\n", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
	CHECK(LVGL_VERSION_MAJOR == 9 && LVGL_VERSION_MINOR == 6 && LVGL_VERSION_PATCH == 0);
	/* What the board files will build on: Kconfig reached LVGL, and LVGL locks nothing */
	CHECK(LV_COLOR_DEPTH == 16);
	CHECK(LV_USE_OS == LV_OS_NONE);
	CHECK(LV_USE_STDLIB_MALLOC == LV_STDLIB_BUILTIN);
	CHECK(LV_DRAW_BUF_ALIGN > 0 && LV_DPI_DEF > 0);
	CHECK(LV_MEM_SIZE == CONFIG_LV_MEM_SIZE);

	lv_init();
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);

	disp = lv_display_create(W, H);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
	lv_display_set_flush_cb(disp, flush);

	lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
	label = lv_label_create(lv_screen_active());
	lv_label_set_text(label, "JanusOS");
	lv_obj_set_style_text_font(label, &lv_font_montserrat_16, 0);
	lv_obj_set_style_text_color(label, lv_color_white(), 0);
	lv_obj_center(label);
	lv_refr_now(disp);

	lit = print_fb();
	printf("%u lit pixels, %d flush(es)\n", lit, s_flushes);
	CHECK(s_flushes > 0);
	/* A 16 px label of seven letters: a few hundred pixels, not none and not the screen */
	CHECK(lit > 100 && lit < W * H / 2);

	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, 16 * 1024, 10) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
