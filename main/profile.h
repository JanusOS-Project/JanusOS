/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Frame statistics of the running system: how long frames take, how far apart they are and what
 * memory is in use, for the simulator's commands and the launcher's replay. All zero without
 * CONFIG_JANUS_GUI_PROFILE.
 */

#ifndef JANUS_PROFILE_H
#define JANUS_PROFILE_H

#include "lvgl.h"

/* Frame completion means LVGL is done submitting work. Hardware completion
 * is recorded independently by the display worker. All durations except
 * span (ms) are in microseconds. Peaks are allocator lifetime high waters. */
struct frame_stats {
	uint32_t frames, p50, p95, p99, worst, flush, input, span;
	uint32_t interval50, interval95, interval99, interval_max;
	uint32_t missed, over_budget, flush_wait, input95, input_count;
	size_t lv_used, lv_peak, heap_used, heap_peak, kernel_used, kernel_peak;
};

void profile_start(lv_display_t *display);
void profile_input(void);
struct frame_stats profile_read(bool reset);
#endif
