/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief LVGL's two calls that may take long, layout and snapshot, timed for the trace.
 *
 * Use them rather than LVGL's own, so that CONFIG_JANUS_GUI_PROFILE accounts for the time
 * (trace/ui.h). Without it they are those calls and nothing more. On the gui thread.
 */
#ifndef GUI_MEASURE_H
#define GUI_MEASURE_H

#include "lvgl.h"
#include "trace/ui.h"

/**
 * @brief Lay an object's screen out now, as lv_obj_update_layout() does, to read sizes and places.
 *
 * @param obj Any object of the screen.
 */
static inline void gui_layout(lv_obj_t *obj)
{
	uint32_t start = ui_trace_begin();

	lv_obj_update_layout(obj);
	ui_trace_end(UI_LAYOUT, start, 1);
}

/**
 * @brief Draw an object and its children into a new image, as lv_snapshot_take() does.
 *
 * @param obj    The object.
 * @param format The image's color format, LV_COLOR_FORMAT_RGB565 for an opaque one.
 * @return The image, in LVGL's memory and the caller's to release with lv_draw_buf_destroy(), or
 *         NULL out of memory.
 */
static inline lv_draw_buf_t *gui_snapshot(lv_obj_t *obj, lv_color_format_t format)
{
	uint32_t start = ui_trace_begin();
	lv_draw_buf_t *buf = lv_snapshot_take(obj, format);

	ui_trace_end(UI_SNAPSHOT, start, buf ? buf->data_size : 0);
	return buf;
}
#endif
