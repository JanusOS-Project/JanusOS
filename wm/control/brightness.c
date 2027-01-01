// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The brightness of the screen, by a bar. The bar tells of values as fast as it moves: one of them
 * is on its way to the settings at a time, and then the newest. What the settings say is what the
 * number shows, and the bar once it has been let go.
 */
#include "control.h"

#include "../overlay/notice.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/settings.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

#define REPLY_MS 2000
/* The bar is behind the light at its foot from here on */
#define BEHIND 24

static lv_obj_t *light;
static dc_sub_t display_sub;
/* What is on its way, what was asked for with it, and what is wanted by now */
static dc_call_t call;
static int sent, wanted;

static void ask(void);

/* The light on the bar or over the ground, whichever is seen behind it */
static void paint(int32_t value)
{
	bool behind = value > BEHIND;

	if (!light || lv_obj_has_state(light, LV_STATE_CHECKED) == behind)
		return;
	gui_still_changed(light);
	lv_obj_set_state(light, LV_STATE_CHECKED, behind);
}

static void replied(int status, const void *result, void *user)
{
	struct dc_settings_display now;

	(void)result;
	(void)user;
	call = NULL;
	if (wanted != sent) {
		ask();
		return;
	}
	if (status == DC_OK)
		return;
	LOG_WRN("control: brightness not changed: %d", status);
	if (!display_sub)
		return;
	/* The bar goes back by itself */
	if (dc_read(&dc_settings_display, &now, sizeof(now)) == DC_OK)
		paint(now.brightness);
	notice_show("@control.failed");
}

static void ask(void)
{
	const struct dc_settings_display_set set = {
		.mask = 1u << DC_DISPLAY_BRIGHTNESS,
		.v.brightness = (uint8_t)wanted,
	};
	int rc;

	sent = wanted;
	rc = dc_call(&dc_settings_display_set, &set, sizeof(set), gui_dc_exec(), replied, NULL,
		     REPLY_MS, &call);
	if (rc != DC_OK)
		replied(rc, NULL, NULL);
}

static void moved(lv_event_t *e)
{
	int32_t value;

	if (!gui_component_value(lv_event_get_current_target(e), &value))
		return;
	paint(value);
	wanted = value;
	if (!call)
		ask();
}

static void changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_settings_display *now = payload;

	(void)topic;
	(void)user;
	/* While the bar is moved it is ahead of this */
	if (!call)
		paint(now->brightness);
}

/* Its page is built again. The bar may have a value to tell yet */
static void gone(lv_event_t *e)
{
	(void)e;
	light = NULL;
}

static void back(lv_event_t *e)
{
	(void)e;
	if (control_takes())
		control_back();
}

static int built(lv_obj_t *view)
{
	lv_obj_t *title = lv_obj_find_by_name(view, "back");
	lv_obj_t *level = lv_obj_find_by_name(view, "level");

	light = lv_obj_find_by_name(view, "light");
	if (!title || !level || !light ||
	    !lv_obj_add_event_cb(light, gone, LV_EVENT_DELETE, NULL) ||
	    !lv_obj_add_event_cb(title, back, LV_EVENT_CLICKED, NULL) ||
	    !lv_obj_add_event_cb(level, moved, LV_EVENT_VALUE_CHANGED, NULL))
		return -1;
	return 0;
}

static void hide(void)
{
	dc_unsubscribe(display_sub);
	display_sub = NULL;
}

static int show(void)
{
	struct dc_settings_display now;

	/* Nothing to set before the settings are there */
	if (dc_read(&dc_settings_display, &now, sizeof(now)) != DC_OK)
		return -1;
	paint(now.brightness);
	display_sub = dc_subscribe(&dc_settings_display, gui_dc_exec(), changed, NULL);
	return display_sub ? 0 : -1;
}

const struct control_page control_brightness = {
	.name = "control_brightness",
	.xml = "S:system/control/brightness.xml",
	.built = built,
	.show = show,
	.hide = hide,
};
