// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Measure GUI stages and frame cadence on one monotonic timebase.
 */
#include "trace/ui.h"
#include "profile.h"

#include "osal/mem.h"
#include <zephyr/kernel.h>
#include <stdlib.h>
#include <string.h>

#ifdef CONFIG_JANUS_GUI_PROFILE
#define WINDOW	 128
#define FRAME_US 16667U

/* Only the GUI thread updates or reads a window. Ranks describe the most
 * recent WINDOW samples. Counters and maxima cover the complete interval
 * since reset. A scene measurement must explicitly bracket its animation. */
struct window {
	uint32_t samples[WINDOW];
	uint32_t count;
};

static struct window costs, intervals, inputs;
static uint32_t ordered[WINDOW];
static uint32_t refresh, render, flush, wait_start, first, last;
static bool rendering;
static struct frame_stats stats;

#if defined(CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE) && \
	defined(CONFIG_TIMER_HAS_64BIT_CYCLE_COUNTER)
/* The timer rescales its entire epoch on a rate change. Convert each
 * endpoint at its own rate before subtracting. A 32-bit microsecond
 * interval wraps after about 71 minutes, well beyond a frame window. */
static uint32_t timestamp(void)
{
	unsigned int key = irq_lock();
	uint32_t us = k_cyc_to_us_floor64(k_cycle_get_64());

	irq_unlock(key);
	return us;
}

static uint32_t elapsed(uint32_t now, uint32_t then)
{
	return now - then;
}
#else
static uint32_t elapsed(uint32_t now, uint32_t then)
{
	return (uint32_t)k_cyc_to_us_floor64((uint32_t)(now - then));
}

static uint32_t timestamp(void)
{
	return k_cycle_get_32();
}
#endif

static uint32_t duration(uint32_t ticks)
{
	return elapsed(ticks, 0);
}

static void push(struct window *w, uint32_t sample)
{
	w->samples[w->count++ % WINDOW] = sample;
}

static int compare(const void *p, const void *q)
{
	uint32_t a = *(const uint32_t *)p, b = *(const uint32_t *)q;

	return (a > b) - (a < b);
}

static void ranks(const struct window *w, uint32_t *p50, uint32_t *p95, uint32_t *p99)
{
	unsigned n = MIN(w->count, WINDOW);

	if (!n)
		return;
	memcpy(ordered, w->samples, n * sizeof(*ordered));
	qsort(ordered, n, sizeof(*ordered), compare);
	if (p50)
		*p50 = ordered[(n * 50 - 1) / 100];
	*p95 = ordered[(n * 95 - 1) / 100];
	if (p99)
		*p99 = ordered[(n * 99 - 1) / 100];
}

static void finish(uint32_t now)
{
	uint32_t us = elapsed(now, render);

	rendering = false;
	ui_trace_record(UI_RENDER, us, 1);
	push(&costs, us);
	stats.worst = MAX(us, stats.worst);
	stats.over_budget += us > FRAME_US;
	if (stats.frames) {
		uint32_t gap = elapsed(now, last);
		uint32_t periods = (gap + FRAME_US / 2) / FRAME_US;

		push(&intervals, gap);
		stats.interval_max = MAX(gap, stats.interval_max);
		if (periods > 1)
			stats.missed += periods - 1;
	} else {
		first = lv_tick_get();
	}
	stats.frames++;
	last = now;
	stats.span = lv_tick_elaps(first);
	if (ui_trace_consume(&us)) {
		ui_trace_record(UI_INPUT, us, 1);
		push(&inputs, us);
		stats.input_count++;
		stats.input = MAX(stats.input, us);
	}
}

static void observe(lv_event_t *event)
{
	uint32_t now = timestamp();

	switch (lv_event_get_code(event)) {
	case LV_EVENT_REFR_START:
		refresh = now;
		break;
	case LV_EVENT_RENDER_START:
		ui_trace_record(UI_LAYOUT, elapsed(now, refresh), 0);
		render = now;
		rendering = true;
		break;
	case LV_EVENT_FLUSH_START:
		flush = now;
		break;
	case LV_EVENT_FLUSH_FINISH:
		ui_trace_record(UI_FLUSH, elapsed(now, flush), 1);
		stats.flush = MAX(stats.flush, elapsed(now, flush));
		break;
	case LV_EVENT_FLUSH_WAIT_START:
		wait_start = now;
		break;
	case LV_EVENT_FLUSH_WAIT_FINISH:
		ui_trace_record(UI_WAIT, elapsed(now, wait_start), 1);
		stats.flush_wait = MAX(stats.flush_wait, elapsed(now, wait_start));
		break;
	case LV_EVENT_REFR_READY:
		if (rendering)
			finish(now);
		break;
	default:
		break;
	}
}

static void memory(struct frame_stats *out)
{
	struct osal_heap_stats heap;
	lv_mem_monitor_t lv;

	lv_mem_monitor(&lv);
	out->lv_used = lv.total_size - lv.free_size;
	out->lv_peak = lv.max_used;
	if (!osal_heap_stats(&heap)) {
		out->heap_used = heap.used;
		out->heap_peak = heap.max_used;
	}
	if (!osal_kernel_heap_stats(&heap)) {
		out->kernel_used = heap.used;
		out->kernel_peak = heap.max_used;
	}
}
#endif

void profile_input(void)
{
#ifdef CONFIG_JANUS_GUI_PROFILE
	ui_trace_input(0);
	ui_trace_ask(0);
#endif
}

void profile_start(lv_display_t *display)
{
#ifdef CONFIG_JANUS_GUI_PROFILE
	ui_trace_init(timestamp, duration);
	lv_display_add_event_cb(display, observe, LV_EVENT_ALL, NULL);
#else
	(void)display;
#endif
}

struct frame_stats profile_read(bool reset)
{
#ifdef CONFIG_JANUS_GUI_PROFILE
	struct frame_stats out = stats;

	memory(&out);
	ranks(&costs, &out.p50, &out.p95, &out.p99);
	ranks(&intervals, &out.interval50, &out.interval95, &out.interval99);
	ranks(&inputs, NULL, &out.input95, NULL);
	if (reset) {
		costs.count = intervals.count = inputs.count = 0;
		stats = (struct frame_stats){ 0 };
		ui_trace_reset();
	}
	return out;
#else
	(void)reset;
	return (struct frame_stats){ 0 };
#endif
}
