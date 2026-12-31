// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Alerts, one line of the table for each kind. An event waits in its line until it can be shown,
 * the first to come first. The rest moves one alert at a time to the screen: light it, wait for
 * the modal slot, stage the page, build it, and take it away.
 */

#include "alert.h"

#include "battery.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "gui/text.h"
#include "osal/log.h"
#include "osal/time.h"
#include "panel.h"
#include "phone.h"
#include "wm/display.h"
#include "wm/layer.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* An alert that could not be shown for so long is none any more */
#define WAIT_MS 60000U
/* One that nobody answers goes by itself */
#define SHOW_MS 10000U
/* The symbol grows from half its size past the whole and back, in thousandths of it */
#define POP_FROM    500
#define POP_OVER    1060
#define POP_UP_MS   300
#define POP_BACK_MS 250

/* The longest text of an alert, in bytes with its NUL */
#define LINE_SIZE 96

static void sat_line(const void *event, char *buf, size_t size)
{
	uint16_t minutes = ((const struct dc_health_sat *)event)->minutes;

	if (minutes % 60 == 0)
		gui_text_render("{n|plural:alert.sat_hours}", minutes / 60, buf, size);
	else
		gui_text_render("{n|plural:alert.sat_minutes}", minutes, buf, size);
}

static void goal_line(const void *event, char *buf, size_t size)
{
	gui_text_render("{n|plural:alert.goal_steps}",
			((const struct dc_health_goal *)event)->steps, buf, size);
}

/*
 * A kind of alert: the event, its page in /sys/system/, and what makes the text of the page's
 * label "line" from the event. A page has a button "ok" besides, and may have a symbol "mark"
 */
static const struct kind {
	const struct dc_topic *topic;
	const char *name, *xml;
	void (*line)(const void *event, char *buf, size_t size);
} kinds[] = {
	{ &dc_health_sat, "alert_sat", "S:system/alert_sat.xml", sat_line },
	{ &dc_health_goal, "alert_goal", "S:system/alert_goal.xml", goal_line },
};

/* The last event of each kind */
static struct {
	union {
		struct dc_health_sat sat;
		struct dc_health_goal goal;
	} event;
	/* When it came, by the uptime */
	uint32_t at;
	/* It is still to be shown, and the screen has been on since it came */
	bool waiting, lit;
} last[DC_ARRAY_SIZE(kinds)];

/* The alert that is prepared or shown, its place in the two above, or NONE; and its view once it is
 * shown */
#define NONE DC_ARRAY_SIZE(kinds)
static size_t current = NONE;
static lv_obj_t *view;
/* Ends the alert that is shown, and the motion of its symbol */
static lv_timer_t *timer;
static struct gui_motion pop;

static bool input(const struct layer *l, const struct wm_input *ev);
static struct tr_run *swiped(const struct gesture *g, void *user);
static void close_alert(void);

static const struct layer_rule rules[] = {
	{ .dir = GESTURE_DOWN, .edge = LAYER_ANY_EDGE, .begin = swiped, .what = "close" },
};

/* It does not keep the screen on: the time-out ends it as any darkness does */
static const struct layer layer = {
	.name = "alert",
	.rules = rules,
	.nrules = DC_ARRAY_SIZE(rules),
	.input = input,
	.dark = close_alert,
};

/* Take away what there is of the alert on its way. One that was not shown yet still waits */
static void close_alert(void)
{
	if (current == NONE)
		return;
	gui_motion_stop(&pop);
	if (timer)
		lv_timer_delete(timer);
	timer = NULL;
	gui_cancel(&view);
	gui_preload_release(&view);
	layer_remove(&layer);
	if (view) {
		lv_obj_delete(view);
		LOG_INF("%s closed", kinds[current].name);
	}
	view = NULL;
	gui_component_release(kinds[current].name);
	current = NONE;
}

static bool input(const struct layer *l, const struct wm_input *ev)
{
	(void)l;
	if (!wm_input_press(ev))
		return false;
	close_alert();
	return true;
}

static struct tr_run *swiped(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	close_alert();
	return GESTURE_TAKEN;
}

static void ok_clicked(lv_event_t *event)
{
	(void)event;
	close_alert();
}

static void expired(lv_timer_t *t)
{
	(void)t;
	close_alert();
}

/* The text of the event, in the language in use */
static int write_line(void)
{
	lv_obj_t *label = lv_obj_find_by_name(view, "line");
	char text[LINE_SIZE];

	if (!label || !lv_obj_has_class(label, &lv_label_class))
		return -1;
	kinds[current].line(&last[current].event, text, sizeof(text));
	return gui_text_set(label, text);
}

static void on_language(lv_observer_t *observer, lv_subject_t *subject)
{
	(void)observer;
	(void)subject;
	(void)write_line();
}

/* The event in the view that is there for it, from now on for the whole time */
static int tell(void)
{
	if (write_line())
		return -1;
	last[current].waiting = false;
	lv_timer_reset(timer);
	wm_display_used();
	panel_vibrate("alert");
	LOG_INF("%s shown", kinds[current].name);
	return 0;
}

static void pop_frame(void *mark, int32_t value, bool final)
{
	lv_obj_set_style_transform_scale(mark, LV_SCALE_NONE * value / 1000, 0);
	if (final && value != 1000)
		gui_motion_to(&pop, 1000, POP_BACK_MS, pop_frame, mark);
}

static void pop_up(lv_obj_t *mark)
{
	lv_obj_set_style_transform_pivot_x(mark, lv_pct(50), 0);
	lv_obj_set_style_transform_pivot_y(mark, lv_pct(50), 0);
	pop_frame(mark, POP_FROM, false);
	gui_motion_set(&pop, POP_FROM, 0);
	gui_motion_to(&pop, POP_OVER, POP_UP_MS, pop_frame, mark);
}

static int present(void)
{
	lv_subject_t *changes = gui_language_changes();
	lv_obj_t *ok, *mark;

	if (layer_push_modal(&layer))
		return -1;
	view = gui_component_take(lv_layer_top(), kinds[current].name, kinds[current].xml);
	timer = lv_timer_create(expired, SHOW_MS, NULL);
	if (!view || !timer)
		return -1;
	ok = lv_obj_find_by_name(view, "ok");
	if (!ok || !lv_obj_add_event_cb(ok, ok_clicked, LV_EVENT_CLICKED, NULL) || tell())
		return -1;
	if (!changes || !lv_subject_add_observer_obj(changes, on_language, view, NULL))
		LOG_WRN("%s keeps its language", kinds[current].name);
	mark = lv_obj_find_by_name(view, "mark");
	if (mark)
		pop_up(mark);
	return 0;
}

/* Whether a panel is there or on its way. All of them go before an alert */
static bool another(void)
{
	return layer_modal() || power_preparing() || phone_panel_active() || battery_active();
}

/* Do Not Disturb. Without the service that tells of it there is none */
static bool quiet(void)
{
	struct dc_quiet_now now;

	return dc_read(&dc_quiet_now, &now, sizeof(now)) == DC_OK && now.on;
}

/* Give up what may not be shown any more. Returns the first that waits, or NONE */
static size_t sift(bool lit)
{
	uint32_t now = osal_time_ms();
	bool silent = quiet();
	size_t first = NONE;

	for (size_t i = 0; i < DC_ARRAY_SIZE(kinds); i++) {
		if (!last[i].waiting)
			continue;
		if (silent || now - last[i].at > WAIT_MS) {
			last[i].waiting = false;
			LOG_INF("%s given up", kinds[i].name);
			continue;
		}
		last[i].lit |= lit;
		if (first == NONE || now - last[i].at > now - last[first].at)
			first = i;
	}
	return first;
}

/* A step of the GUI's while the page is staged; then the alert is shown, once nothing moves */
static void prepare(void *unused)
{
	int rc;

	(void)unused;
	(void)sift(true);
	if (!panel_lit() || another() || !last[current].waiting) {
		/* alert_poll() starts again if it still waits */
		close_alert();
		return;
	}
	rc = gui_preload(&view, kinds[current].xml);
	if (rc == GUI_READY)
		rc = gui_component_prepare(kinds[current].name, kinds[current].xml);
	if (rc == 1 && !panel_occupied()) {
		if (!present())
			return;
	} else if (rc >= 0 && !gui_schedule(prepare, &view, true)) {
		return;
	}
	/* A bad override must not cause an attempt on every frame */
	LOG_WRN("%s unavailable", kinds[current].name);
	last[current].waiting = false;
	close_alert();
}

static void update(void)
{
	bool lit = panel_lit();
	size_t next = sift(lit);

	if (current != NONE || next == NONE)
		return;
	if (!lit) {
		/* "system/screen" brings the next update */
		wm_display_light();
		return;
	}
	/* alert_poll() brings it while something is in the way */
	if (another() || panel_occupied())
		return;
	current = next;
	if (gui_schedule(prepare, &view, true))
		close_alert();
}

void alert_poll(void)
{
	bool waiting = false;

	for (size_t i = 0; i < DC_ARRAY_SIZE(kinds); i++)
		waiting |= last[i].waiting;
	if (waiting && panel_lit())
		update();
}

bool alert_active(void)
{
	return current != NONE;
}

void alert_yield(void)
{
	close_alert();
}

static void came(const struct dc_topic *topic, const void *event, void *user)
{
	size_t i = (size_t)((const struct kind *)user - kinds);

	if (quiet()) {
		LOG_INF("%s not shown: Do Not Disturb", kinds[i].name);
		return;
	}
	memcpy(&last[i].event, event, topic->size);
	if (i == current && view) {
		if (tell())
			close_alert();
		return;
	}
	last[i].at = osal_time_ms();
	last[i].waiting = true;
	last[i].lit = false;
	update();
}

static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	(void)topic;
	(void)payload;
	(void)user;
	if (!panel_lit()) {
		/* Whoever darkens the screen while an alert waits does not want it lit again */
		for (size_t i = 0; i < DC_ARRAY_SIZE(kinds); i++)
			last[i].waiting = last[i].waiting && !last[i].lit;
		close_alert();
	}
	update();
}

void alert_start(void)
{
	dc_exec_t exec = gui_dc_exec();

	for (size_t i = 0; i < DC_ARRAY_SIZE(kinds); i++) {
		if (kinds[i].topic->size > sizeof(last[i].event) ||
		    !dc_subscribe(kinds[i].topic, exec, came, (void *)&kinds[i]))
			LOG_WRN("no %s", kinds[i].name);
	}
	if (!dc_subscribe(&dc_system_screen, exec, screen_changed, NULL))
		LOG_WRN("alerts do not follow the screen");
}
