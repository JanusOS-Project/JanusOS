// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Queue battery warnings while dark and confirm power saving on the GUI executor.
 */

#include "battery.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/crown.h"
#include "gui/text.h"
#include "osal/log.h"
#include "phone.h"
#include "wm/display.h"
#include "wm/layer.h"
#include "wm/launcher.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

#define BATTERY_XML "S:system/battery.xml"

enum panel {
	CLOSED,
	MANUAL,
	OFFER,
	URGENT,
};

static lv_obj_t *view;
static enum panel panel;

/*
 * A crown press closes the warning; a turn is its view's, through the view's crown targets.
 * gui_crown_turn() leaves a view it is not given alone, as before the warning is shown.
 */
static bool input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS) {
		battery_close();
		return true;
	}
	if (ev->kind == WM_INPUT_CROWN_TURN)
		return gui_crown_turn(view, ev->steps, ev->phases);
	return false;
}

static const struct layer layer = { .name = "battery", .input = input, .dark = battery_close };
static dc_call_t request;
static bool saving, plugged;
static uint8_t shown, pending;

bool battery_active(void)
{
	return panel != CLOSED;
}

void battery_close(void)
{
	if (!battery_active())
		return;
	if (request) {
		dc_call_cancel(request);
		request = NULL;
	}
	gui_cancel(&view);
	gui_preload_release(&view);
	layer_remove(&layer);
	if (view)
		lv_obj_delete(view);
	view = NULL;
	gui_component_release("battery");
	panel = CLOSED;
}

static void close_clicked(lv_event_t *event)
{
	(void)event;
	battery_close();
}

static int label(const char *name, const char *text)
{
	lv_obj_t *object = lv_obj_find_by_name(view, name);

	if (!object || !lv_obj_has_class(object, &lv_label_class))
		return -1;
	return gui_text_bind(object, text);
}

static void done(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	request = NULL;
	if (status == DC_OK)
		battery_close();
	else if (label("note", "@battery.error"))
		battery_close();
}

static void apply(lv_event_t *event)
{
	struct dc_power_saver_set change = {
		.mask = 1u << DC_SAVER_ON,
		.v.on = !saving,
	};
	int rc;

	(void)event;
	if (request)
		return;
	if (panel == URGENT || plugged) {
		battery_close();
		return;
	}
	rc = dc_call(&dc_power_saver_set, &change, sizeof(change), gui_dc_exec(), done, NULL, 2000,
		     &request);
	if (rc != DC_OK)
		done(rc, NULL, NULL);
}

/* Automatic offers never change settings until the user confirms. */
static int present(void)
{
	struct dc_power_saver saver;
	struct dc_power_battery sample;
	lv_obj_t *button, *cancel, *level;
	const char *title, *note, *action;

	if (dc_read(&dc_power_saver, &saver, sizeof(saver)) ||
	    dc_read(&dc_power_battery, &sample, sizeof(sample)))
		return -1;
	saving = saver.on;
	plugged = !saver.available || sample.supply == DC_SUPPLY_EXTERNAL;
	if (layer_push_modal(&layer))
		return -1;
	view = gui_component_take(lv_layer_top(), "battery", BATTERY_XML);
	if (!view)
		return -1;

	level = lv_obj_find_by_name(view, "level");
	button = lv_obj_find_by_name(view, "apply");
	cancel = lv_obj_find_by_name(view, "cancel");
	if (!level || !button || !cancel)
		return -1;

	if (panel == URGENT) {
		title = "@battery.critical";
		note = "@battery.charge";
		action = "@battery.ok";
		lv_obj_add_state(level, LV_STATE_CHECKED);
	} else if (plugged) {
		title = "@battery.plug";
		note = "@battery.connected";
		action = "@battery.ok";
		if (sample.charging == DC_CHARGE_CHARGING || sample.charging == DC_CHARGE_FULL)
			lv_obj_add_state(level, LV_STATE_DISABLED);
	} else {
		title = panel == OFFER ? "@battery.low" : "@battery.title";
		note = saving ? "@battery.restore" : "@battery.saving";
		action = saving ? "@battery.disable" : "@battery.enable";
	}
	if (label("title", title) || label("note", note) || label("action", action))
		return -1;
	if (panel == URGENT)
		lv_obj_set_hidden(cancel, true);
	if (!lv_obj_add_event_cb(button, apply, LV_EVENT_CLICKED, NULL) ||
	    !lv_obj_add_event_cb(cancel, close_clicked, LV_EVENT_CLICKED, NULL))
		return -1;
	wm_display_used();
	LOG_INF("battery panel %u at %u%%", (unsigned)panel, sample.percent);
	return 0;
}

static bool interactive(void)
{
	struct dc_system_screen state;

	return dc_read(&dc_system_screen, &state, sizeof(state)) == DC_OK &&
	       state.state == DC_SCREEN_ON;
}

static bool occupied(void)
{
	const struct layer *top = layer_top();

	return !top || top->keep_visible || layer_modal() || launcher_animating() ||
	       gui_frame_busy() || gui_pressed();
}

static void prepare(void *unused)
{
	int rc;

	(void)unused;
	if (!interactive() || power_preparing()) {
		battery_close();
		return;
	}
	rc = gui_preload(&view, BATTERY_XML);
	if (rc == GUI_READY)
		rc = gui_component_prepare("battery", BATTERY_XML);
	if (rc == 1 && !occupied()) {
		if (!present()) {
			if (panel != MANUAL) {
				shown = pending;
				pending = DC_BATTERY_OK;
			}
			return;
		}
	} else if (rc >= 0 && !gui_schedule(prepare, &view, true)) {
		return;
	}
	/* A bad override must not cause a load attempt on every frame. */
	LOG_WRN("battery panel unavailable");
	shown = pending;
	pending = DC_BATTERY_OK;
	battery_close();
}

static void open_panel(enum panel which)
{
	panel = which;
	if (gui_schedule(prepare, &view, true))
		battery_close();
}

void battery_open(void)
{
	if (!battery_active() && interactive())
		open_panel(MANUAL);
}

void battery_poll(void)
{
	if (pending && !battery_active() && !phone_panel_active() && interactive() &&
	    !power_preparing() && !occupied())
		open_panel(pending == DC_BATTERY_CRITICAL ? URGENT : OFFER);
}

static void changed(const struct dc_topic *topic, const void *payload, void *user)
{
	struct dc_power_battery sample;
	struct dc_power_saver saver;
	bool external;

	(void)topic;
	(void)payload;
	(void)user;
	if (dc_read(&dc_power_battery, &sample, sizeof(sample)) ||
	    dc_read(&dc_power_saver, &saver, sizeof(saver)))
		return;
	external = !saver.available || sample.supply == DC_SUPPLY_EXTERNAL;
	if (external)
		shown = DC_BATTERY_OK;
	else if (shown > sample.level)
		shown = sample.level;
	if (saver.on && sample.level == DC_BATTERY_LOW)
		shown = sample.level;
	pending = !external && sample.supply == DC_SUPPLY_BATTERY && sample.level > shown ?
			  sample.level :
			  DC_BATTERY_OK;
	if (panel == MANUAL && view && (external != plugged || saving != saver.on))
		battery_close();
	else if (panel == OFFER || panel == URGENT) {
		uint8_t wanted = panel == URGENT ? DC_BATTERY_CRITICAL : DC_BATTERY_LOW;

		if (external || sample.supply != DC_SUPPLY_BATTERY || sample.level != wanted ||
		    (panel == OFFER && saver.on))
			battery_close();
	}
}

void battery_start(void)
{
	dc_exec_t exec = gui_dc_exec();

	if (!dc_subscribe(&dc_power_battery, exec, changed, NULL) ||
	    !dc_subscribe(&dc_power_saver, exec, changed, NULL) ||
	    !dc_subscribe(&dc_system_screen, exec, changed, NULL))
		LOG_WRN("battery alerts unavailable");
}
