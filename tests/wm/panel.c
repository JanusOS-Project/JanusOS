// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The panel of panel.h.
 */
#include "harness.h"
#include "panel.h"

#include "osal/mem.h"
#include "screen/screen.h"

#include <string.h>

static struct {
	uint16_t *is;
	int32_t w, h, align;
	/* LVGL draws now; it has drawn since the last look; it has something to draw */
	bool drawing, drawn, due;
	/* Frames looked at, those among them that differ, and those something was due after */
	unsigned int frames, bad, passed, pixels;
} s_panel;

static void event(lv_event_t *e)
{
	switch (lv_event_get_code(e)) {
	case LV_EVENT_INVALIDATE_AREA:
		screen_align(lv_event_get_param(e), s_panel.align);
		/* While it draws, this asks for a height that fits its buffer */
		s_panel.due |= !s_panel.drawing;
		break;
	case LV_EVENT_RENDER_START:
		s_panel.drawing = true;
		s_panel.due = false;
		break;
	case LV_EVENT_RENDER_READY:
		s_panel.drawing = false;
		s_panel.drawn = true;
		break;
	default:
		break;
	}
}

static void take(const lv_area_t *area, const uint8_t *px)
{
	int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);

	CHECK(area->x1 % s_panel.align == 0 && area->y1 % s_panel.align == 0 &&
	      w % s_panel.align == 0 && h % s_panel.align == 0);
	for (int32_t y = 0; y < h; y++)
		memcpy(s_panel.is + (area->y1 + y) * s_panel.w + area->x1, px + y * w * 2,
		       (size_t)w * 2);
	s_panel.pixels += (unsigned int)(w * h);
}

bool panel_start(int32_t align)
{
	lv_display_t *display = lv_display_get_default();

	memset(&s_panel, 0, sizeof(s_panel));
	s_panel.w = lv_display_get_horizontal_resolution(display);
	s_panel.h = lv_display_get_vertical_resolution(display);
	s_panel.align = align;
	s_panel.is = osal_malloc((size_t)(s_panel.w * s_panel.h) * 2);
	CHECK(s_panel.is != NULL);
	if (s_panel.is == NULL)
		return false;
	lv_display_add_event_cb(display, event, LV_EVENT_ALL, NULL);
	flush_hook = take;
	lv_obj_invalidate(lv_screen_active());
	lv_refr_now(display);
	CHECK_EQ(s_panel.pixels, s_panel.w * s_panel.h);
	s_panel.pixels = 0;
	return true;
}

uint16_t panel_at(int32_t x, int32_t y)
{
	return s_panel.is[y * s_panel.w + x];
}

void panel_look(const char *file, unsigned int line)
{
	lv_draw_buf_t *whole;
	lv_area_t differs = { INT32_MAX, INT32_MAX, -1, -1 };
	int n = 0;

	if (s_panel.is == NULL || !s_panel.drawn)
		return;
	s_panel.drawn = false;
	if (s_panel.due) {
		s_panel.passed++;
		return;
	}
	s_panel.frames++;
	whole = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
	CHECK(whole != NULL);
	if (whole == NULL)
		return;
	for (int32_t y = 0; y < s_panel.h; y++) {
		const uint16_t *want = lv_draw_buf_goto_xy(whole, 0, (uint32_t)y);

		for (int32_t x = 0; x < s_panel.w; x++) {
			if (panel_at(x, y) == want[x])
				continue;
			n++;
			differs.x1 = LV_MIN(differs.x1, x);
			differs.y1 = LV_MIN(differs.y1, y);
			differs.x2 = LV_MAX(differs.x2, x);
			differs.y2 = LV_MAX(differs.y2, y);
		}
	}
	lv_draw_buf_destroy(whole);
	if (n == 0)
		return;
	test_failures++;
	if (s_panel.bad++ < 8)
		printf("  FAIL %s:%u: frame %u: %d px differ, in %d,%d to %d,%d\n", file, line,
		       s_panel.frames, n, (int)differs.x1, (int)differs.y1, (int)differs.x2,
		       (int)differs.y2);
}

void panel_stop(const char *what, unsigned int frames)
{
	lv_display_t *display = lv_display_get_default();

	if (s_panel.is == NULL)
		return;
	printf("  %s on %dx%d: %u frames, %u not as if drawn whole, %u not looked at; %u px\n",
	       what, (int)s_panel.w, (int)s_panel.h, s_panel.frames, s_panel.bad, s_panel.passed,
	       s_panel.pixels);
	CHECK(s_panel.frames >= frames);
	flush_hook = NULL;
	lv_display_remove_event_cb_with_user_data(display, event, NULL);
	osal_free(s_panel.is);
	s_panel.is = NULL;
}
