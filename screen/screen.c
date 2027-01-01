// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The screen and the touch panel under LVGL, see screen/screen.h.
 */
#include "trace/ui.h"
#include "trace/power.h"
#include "trace/usage.h"
#include "screen/screen.h"

#include "screen/pointer.h"
#include "light.h"
#include "osal/mem.h"
#include "osal/thread.h"
#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
#include "osal/wdog.h"
#include "display_pm.h"
#endif

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/iterable_sections.h>

#include <errno.h>

LOG_MODULE_REGISTER(screen, CONFIG_JANUS_SCREEN_LOG_LEVEL);

/* A tenth of the screen per flush, as LVGL suggests for partial rendering */
#define DRAW_BUF_LINES_DIV 10

#if DT_HAS_CHOSEN(zephyr_display) || \
	(DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH))
static atomic_t blanked;
#endif

#if DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH)

/* Where the panel's points go; NULL until the gui thread makes it, and points are dropped */
static struct gui_pointer *s_touch_ptr;
/* The point the panel is reporting, one event at a time; its input thread's alone */
static struct {
	int32_t x, y;
	bool pressed;
	bool ignore;
} s_touch;

/*
 * On the panel's input thread. A point is whole with the event marked sync, its last: it goes
 * to LVGL then, every point in order, so that none is lost between two of LVGL's reads.
 */
static void touch_event(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
	switch (evt->code) {
	case INPUT_ABS_X:
		s_touch.x = evt->value;
		break;
	case INPUT_ABS_Y:
		s_touch.y = evt->value;
		break;
	case INPUT_BTN_TOUCH:
		s_touch.pressed = evt->value != 0;
		break;
	default:
		return;
	}
	if (!evt->sync)
		return;
	if (atomic_get(&blanked) || s_touch.ignore) {
		s_touch.ignore = s_touch.pressed;
		return;
	}
	gui_pointer_report(s_touch_ptr, s_touch.x, s_touch.y, s_touch.pressed);
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_CHOSEN(zephyr_touch)), touch_event, NULL);

void screen_touch(lv_display_t *disp)
{
	s_touch_ptr = gui_pointer_create(disp);
	if (s_touch_ptr == NULL)
		LOG_ERR("no memory for the touch panel");
}

#else

void screen_touch(lv_display_t *disp)
{
	ARG_UNUSED(disp);
}

#endif /* DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH) */

#if DT_HAS_CHOSEN(zephyr_display)
#define DISPLAY_ALIGN DT_PROP_OR(DT_CHOSEN(zephyr_display), pixel_align, 1)
#endif

#ifdef DISPLAY_ALIGN

/* Whether dev comes up, brought up if it was deferred */
static bool display_up(const struct device *dev)
{
	int rc = device_init(dev);

	if ((rc == 0 || rc == -EALREADY) && device_is_ready(dev))
		return true;
	LOG_ERR("display %s does not start (%d)", dev->name, rc);
	return false;
}

/*
 * The display: the chosen one, or the first other display that comes up; NULL if none. Looked
 * for once: a display that did not come up is not tried again.
 */
const struct device *screen_display(void)
{
	static const struct device *const chosen = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	static const struct device *found;
	static bool looked;

	if (looked)
		return found;
	looked = true;
	if (display_up(chosen)) {
		found = chosen;
		return found;
	}
	STRUCT_SECTION_FOREACH(device, dev) {
		if (dev != chosen && DEVICE_API_IS(display, dev) && display_up(dev)) {
			found = dev;
			break;
		}
	}
	return found;
}

#define FIRST_DISPLAY DT_CHOSEN(zephyr_display)
/* The screen's size to draw at without one, 0 if the devicetree does not say */
#define NO_DISPLAY_WIDTH  DT_PROP_OR(FIRST_DISPLAY, width, 0)
#define NO_DISPLAY_HEIGHT DT_PROP_OR(FIRST_DISPLAY, height, 0)

#if DISPLAY_ALIGN > 1
/* An area LVGL is to redraw, grown to the panel's alignment; the screen's sizes are multiples */
static void display_round(lv_event_t *e)
{
	lv_area_t *a = lv_event_get_param(e);

	a->x1 -= a->x1 % DISPLAY_ALIGN;
	a->y1 -= a->y1 % DISPLAY_ALIGN;
	a->x2 += DISPLAY_ALIGN - 1 - a->x2 % DISPLAY_ALIGN;
	a->y2 += DISPLAY_ALIGN - 1 - a->y2 % DISPLAY_ALIGN;
}
#endif

static uint8_t requested_level;

void screen_brightness(lv_display_t *disp, uint8_t percent)
{
	uint8_t level = screen_level(percent);

	if (requested_level == level)
		return;
	requested_level = level;
	if (!atomic_get(&blanked))
		lv_obj_invalidate(lv_display_get_screen_active(disp));
}

struct update {
	uint8_t level;
	struct display_buffer_descriptor desc;
	uint16_t x, y;
	const void *pixels;
#ifdef CONFIG_JANUS_GUI_PROFILE
	struct ui_input_stamp input;
#endif
};

#if defined(CONFIG_DCACHE_LINE_SIZE) && CONFIG_DCACHE_LINE_SIZE > 0
#define FRAME_ALIGN MAX(CONFIG_DCACHE_LINE_SIZE, LV_DRAW_BUF_ALIGN)
#else
#define FRAME_ALIGN MAX(sizeof(void *), LV_DRAW_BUF_ALIGN)
#endif
static bool reveal_frame;

static void send_update(const struct device *dev, const struct update *u)
{
	static struct screen_light light;
	uint32_t start = ui_trace_begin();
	int rc = display_write(dev, u->x, u->y, &u->desc, u->pixels);

	ui_trace_end(UI_LCD, start, rc ? 0 : u->desc.buf_size);
	if (!rc && !u->desc.frame_incomplete) {
		int status = screen_light_apply(&light, dev, u->level, reveal_frame);

		if (status)
			LOG_WRN("cannot set brightness (%d)", status);
		ui_trace_end(UI_PRESENT, start, 1);
#ifdef CONFIG_JANUS_GUI_PROFILE
		ui_trace_presented(u->input);
#endif
		usage_add(USAGE_FRAMES, 1);
	}

	if (!rc && reveal_frame && !u->desc.frame_incomplete) {
		rc = display_blanking_off(dev);
		reveal_frame = rc != 0;
#ifdef CONFIG_JANUS_POWER_MONITOR
		if (rc)
			pmon_blocked(PMON_REVEAL_FAILED);
		else
			pmon_visible();
#endif
	}
	if (!rc && !u->desc.frame_incomplete)
		usage_set(USAGE_PANEL, screen_light_percent(&light));
	if (rc)
		LOG_ERR("display update failed (%d)", rc);
}

#if defined(CONFIG_JANUS_SCREEN_FRAME_BUFFER) || defined(CONFIG_JANUS_SCREEN_DEVICE_PM)
/*
 * LVGL waits before handing off another buffer. Only one update can be
 * outstanding, and the GUI can draw into the other buffer meanwhile.
 * No LVGL calls on the display thread.
 */
static struct update pending;
enum operation {
	FRAME,
	SUSPEND,
	RESUME
};
/* One frame at a time, or a suspend immediately followed by a press. */
K_MSGQ_DEFINE(screen_jobs, sizeof(enum operation), 2, 4);
static K_SEM_DEFINE(completed, 0, 1);
static bool async_flush;
#ifdef CONFIG_JANUS_SCREEN_FRAME_BUFFER
static bool in_flight;
#endif

#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
static void (*notify)(void);
static bool worker_started, resuming;
static atomic_t result;
#define SCREEN_INPUT(node, prop, i) DEVICE_DT_GET(DT_PHANDLE_BY_IDX(node, prop, i)),
#define SCREEN_USER		    DT_PATH(zephyr_user)
static const struct device *const sequence[] = {
#if DT_NODE_HAS_PROP(SCREEN_USER, screen_inputs)
	DT_FOREACH_PROP_ELEM(SCREEN_USER, screen_inputs, SCREEN_INPUT)
#endif
#ifdef CONFIG_JANUS_SCREEN_POWER_DOWN
		DEVICE_DT_GET(DT_CHOSEN(zephyr_display)),
	DEVICE_DT_GET(DT_BUS(DT_CHOSEN(zephyr_display))),
#endif
};
#define SCREEN_INPUTS DT_PROP_LEN_OR(SCREEN_USER, screen_inputs, 0)
static struct display_pm power = {
	.devices = sequence,
	.count = ARRAY_SIZE(sequence),
	/* Acquire inputs after the panel has brought up any shared rails. */
	.suspended = SCREEN_INPUTS,
};

void screen_suspend(void (*wake)(void))
{
	enum operation op = SUSPEND;

	if (!worker_started || !atomic_get(&blanked))
		return;
	notify = wake;
	if (k_msgq_put(&screen_jobs, &op, K_NO_WAIT))
		LOG_WRN("suspend queue busy");
}

int screen_resume(void)
{
	enum operation op = RESUME;
	int rc;

	if (!worker_started || !notify)
		return 0;
	if (!resuming) {
		atomic_set(&result, -EINPROGRESS);
		if (k_msgq_put(&screen_jobs, &op, K_NO_WAIT))
			return -EBUSY;
		resuming = true;
	}
	rc = atomic_get(&result);
	if (rc != -EINPROGRESS) {
		resuming = false;
		if (!rc)
			notify = NULL;
	}
	return rc;
}

/* Tell the power diary whether the touch panel scans */
static void tell_touch(void)
{
#if DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH)
	bool scans = true;

	/* The first of the sequence are suspended; what is not in it always runs */
	for (size_t i = 0; i < power.suspended; i++)
		scans &= sequence[i] != DEVICE_DT_GET(DT_CHOSEN(zephyr_touch));
	usage_set(USAGE_TOUCH, scans);
#endif
}

static void display_power(const struct device *dev, enum operation op)
{
	size_t target = 0;
	int rc;

	if (op == SUSPEND) {
		target = SCREEN_INPUTS;
		/* Only a pipelined chosen panel has a reliable full-frame
		 * reveal after the panel and its controller lose power. */
		if (async_flush && dev == DEVICE_DT_GET(DT_CHOSEN(zephyr_display)))
			target = power.count;
	}
	rc = display_pm_to(&power, target);
	tell_touch();
	if (op == RESUME) {
		void (*wake)(void) = notify;

		atomic_set(&result, rc);
		wake();
	} else if (!rc && power.count > SCREEN_INPUTS && power.suspended == power.count) {
		LOG_INF("panel and controller suspended");
	}
	if (rc) {
#ifdef CONFIG_JANUS_POWER_MONITOR
		pmon_blocked(op == SUSPEND ? PMON_BLANK_FAILED : PMON_REVEAL_FAILED);
#endif
		LOG_WRN("display power transition %d failed (%d)", op, rc);
	}
}
#endif

static void display_thread(void *dev)
{
	enum operation op;

#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
	(void)osal_wdog_watch();
#endif
	for (;;) {
#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
		osal_wdog_idle();
#endif
		k_msgq_get(&screen_jobs, &op, K_FOREVER);
#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
		osal_wdog_feed();
		if (op != FRAME) {
			display_power(dev, op);
			continue;
		}
#endif
		send_update(dev, &pending);
		k_sem_give(&completed);
	}
}

#ifdef CONFIG_JANUS_SCREEN_FRAME_BUFFER
static void display_wait(lv_display_t *disp)
{
	ARG_UNUSED(disp);
	k_sem_take(&completed, K_FOREVER);
	in_flight = false;
}
#endif
#endif

int screen_blank(lv_display_t *disp, bool blank)
{
	const struct device *dev = lv_display_get_driver_data(disp);
	int rc;

	if (dev == NULL || blank == (bool)atomic_get(&blanked))
		return 0;
	if (!blank) {
		reveal_frame = true;
		atomic_clear(&blanked);
		lv_obj_invalidate(lv_display_get_screen_active(disp));
		lv_timer_ready(lv_display_get_refr_timer(disp));
		return 0;
	}
#ifdef CONFIG_JANUS_SCREEN_FRAME_BUFFER
	/* The last transfer can still be lighting the panel after LVGL returns. */
	if (in_flight) {
		display_wait(disp);
		lv_display_flush_ready(disp);
	}
#endif
	rc = display_blanking_on(dev);
	if (rc == 0)
		atomic_set(&blanked, 1);
	return rc;
}

static void display_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	const struct device *dev = lv_display_get_driver_data(disp);
	int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
	struct update u = {
		.level = requested_level,
		.x = (uint16_t)area->x1,
		.y = (uint16_t)area->y1,
		.pixels = px,
#ifdef CONFIG_JANUS_GUI_PROFILE
		.input = ui_trace_stamp(lv_display_flush_is_last(disp)),
#endif
		.desc = {
			.buf_size = (uint32_t)(w * h) * sizeof(uint16_t),
			.width = (uint16_t)w,
			.height = (uint16_t)h,
			.pitch = (uint16_t)w,
			.frame_incomplete = !lv_display_flush_is_last(disp),
		},
	};

	if (atomic_get(&blanked)) {
		lv_display_flush_ready(disp);
		return;
	}
#ifdef CONFIG_JANUS_SCREEN_FRAME_BUFFER
	if (async_flush) {
		enum operation op = FRAME;

		in_flight = true;
		pending = u;
		if (!k_msgq_put(&screen_jobs, &op, K_NO_WAIT))
			return;
		in_flight = false;
		LOG_ERR("display queue busy");
		lv_display_flush_ready(disp);
		return;
	}
#endif
	send_update(dev, &u);
	lv_display_flush_ready(disp);
}

/* Without a display: what LVGL drew goes nowhere */
static void no_display_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	ARG_UNUSED(area);
	ARG_UNUSED(px);
	lv_display_flush_ready(disp);
}

lv_display_t *screen_start(const struct device *dev)
{
	struct display_capabilities cap = {
		.x_resolution = NO_DISPLAY_WIDTH,
		.y_resolution = NO_DISPLAY_HEIGHT,
	};
	lv_display_t *disp;
	size_t buf_size;
	void *buf = NULL, *second = NULL;

	if (dev != NULL) {
		display_get_capabilities(dev, &cap);
		if (cap.current_pixel_format != PIXEL_FORMAT_RGB_565 &&
		    display_set_pixel_format(dev, PIXEL_FORMAT_RGB_565) != 0) {
			LOG_ERR("the display does not take RGB565");
			return NULL;
		}
	} else if (cap.x_resolution == 0 || cap.y_resolution == 0) {
		LOG_INF("no display starts");
		return NULL;
	} else {
		LOG_INF("no display starts, running without one at %ux%u",
			(unsigned int)cap.x_resolution, (unsigned int)cap.y_resolution);
	}

#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
	if (display_pm_to(&power, 0))
		LOG_WRN("screen inputs unavailable at startup");
	tell_touch();
#elif DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH)
	usage_set(USAGE_TOUCH, 1);
#endif
	buf_size = (size_t)cap.x_resolution * cap.y_resolution * sizeof(uint16_t);
	if (IS_ENABLED(CONFIG_JANUS_SCREEN_FRAME_BUFFER)) {
		/* No unrelated allocation may share the first or last DMA line. Without a display,
		 * too: the drawing is then the one with a display, and takes as long */
		buf_size = ROUND_UP(buf_size, FRAME_ALIGN);
		buf = osal_malloc_aligned(FRAME_ALIGN, buf_size);
	}
	reveal_frame = dev != NULL && buf != NULL;
	if (!buf) {
		buf_size = (size_t)cap.x_resolution * (cap.y_resolution / DRAW_BUF_LINES_DIV) *
			   sizeof(uint16_t);
		buf = osal_malloc(buf_size);
	}
	if (buf == NULL) {
		LOG_ERR("no memory for the draw buffer");
		return NULL;
	}
	disp = lv_display_create(cap.x_resolution, cap.y_resolution);
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);

#if defined(CONFIG_JANUS_SCREEN_FRAME_BUFFER) || defined(CONFIG_JANUS_SCREEN_DEVICE_PM)
	if (reveal_frame)
		second = osal_malloc_aligned(FRAME_ALIGN, buf_size);
	if (second || IS_ENABLED(CONFIG_JANUS_SCREEN_DEVICE_PM)) {
		bool started = osal_thread_create("display", display_thread, (void *)dev, 4096,
						  15) != NULL;

#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
		worker_started = started;
#endif
		if (!started) {
			osal_free(second);
			second = NULL;
			LOG_WRN("display worker unavailable");
		}
	}
	async_flush = second != NULL;
#ifdef CONFIG_JANUS_SCREEN_FRAME_BUFFER
	if (async_flush)
		lv_display_set_flush_wait_cb(disp, display_wait);
#endif
#endif
	lv_display_set_buffers(disp, buf, second, buf_size, LV_DISPLAY_RENDER_MODE_PARTIAL);
	if (dev != NULL) {
		lv_display_set_driver_data(disp, (void *)dev);
		lv_display_set_flush_cb(disp, display_flush);
#if DISPLAY_ALIGN > 1
		lv_display_add_event_cb(disp, display_round, LV_EVENT_INVALIDATE_AREA, NULL);
#endif
		if (!reveal_frame)
			display_blanking_off(dev);
	} else {
		lv_display_set_flush_cb(disp, no_display_flush);
	}

	screen_touch(disp);
	return disp;
}

#else /* !DISPLAY_ALIGN */

void screen_brightness(lv_display_t *disp, uint8_t percent)
{
	ARG_UNUSED(disp);
	ARG_UNUSED(percent);
}

static int (*s_port_blank)(lv_display_t *disp, bool blank);

void screen_port_blank(int (*blank)(lv_display_t *disp, bool blank))
{
	s_port_blank = blank;
}

int screen_blank(lv_display_t *disp, bool blank)
{
	int rc = s_port_blank ? s_port_blank(disp, blank) : -ENODEV;

#if DT_HAS_CHOSEN(zephyr_touch) && defined(CONFIG_JANUS_SCREEN_TOUCH)
	if (rc == 0)
		atomic_set(&blanked, blank);
#endif
	return rc;
}

const struct device *screen_display(void)
{
	return NULL;
}

lv_display_t *screen_start(const struct device *dev)
{
	ARG_UNUSED(dev);
	LOG_INF("no zephyr,display in the devicetree, and the port draws none itself");
	return NULL;
}

#endif /* DISPLAY_ALIGN */
