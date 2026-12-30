// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The second, for the faces that show one. The time service publishes time/clock once a minute,
 * with minute_uptime_ms, when the minute began, and no second; the engine works the second out from
 * it and publishes face/clock at the start of every second, while a face is built. Once the minute
 * is over, the second stays 59 until the next time/clock is out: a face never shows the minute
 * before with :00. All of it on the gui thread.
 */
#include "watchface/watchface.h"

#include "gui/gui.h"
#include "gui/face.h"

#include "datacenter/topics/face.h"
#include "datacenter/topics/time.h"
#include "osal/osal.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/*
 * How long to wait for the next minute's time/clock once this one is over, before looking
 * again: it comes through the subscription, and this is only in case it does not
 */
#define NEXT_MINUTE_WAIT_MS 1000

static lv_timer_t *s_tick;
static dc_sub_t s_sub;
/* The second published last, -1 if none since the clock started */
static int s_second = -1;

/* The second now, published if it changed; and when to look again */
static void tick(lv_timer_t *t)
{
	struct dc_time_clock c;
	struct dc_face_clock f;
	uint32_t ms, next = NEXT_MINUTE_WAIT_MS;

	LV_UNUSED(t);
	if (dc_read(&dc_time_clock, &c, sizeof(c)) != DC_OK)
		goto out;
	/* Unsigned, as time/clock says, so that it holds across the wrap of osal_time_ms() */
	ms = osal_time_ms() - c.minute_uptime_ms;
	if (ms < 60000) {
		f.second = (uint8_t)(ms / 1000);
		next = 1000 - ms % 1000;
	} else {
		f.second = 59;
	}
	if (f.second != s_second) {
		s_second = f.second;
		dc_publish(&dc_face_clock, &f, sizeof(f));
	}
out:
	/* From this run, which LVGL has noted the time of before calling here */
	lv_timer_set_period(s_tick, next);
}

/* A new minute, or the time set: the second goes back to where the clock says */
static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	LV_UNUSED(t);
	LV_UNUSED(data);
	LV_UNUSED(user);
	if (s_tick == NULL)
		return;
	lv_timer_reset(s_tick);
	tick(s_tick);
}

void gui_face_refresh_clock(void)
{
	on_clock(NULL, NULL, NULL);
}

void watchface_clock_run(bool run)
{
	if (run == (s_tick != NULL))
		return;
	if (!run) {
		dc_unsubscribe(s_sub);
		s_sub = NULL;
		lv_timer_delete(s_tick);
		s_tick = NULL;
		return;
	}
	s_second = -1;
	s_tick = lv_timer_create(tick, NEXT_MINUTE_WAIT_MS, NULL);
	if (s_tick == NULL) {
		LOG_INF("face: no timer for the second");
		return;
	}
	tick(s_tick);
	s_sub = dc_subscribe(&dc_time_clock, gui_dc_exec(), on_clock, NULL);
}
