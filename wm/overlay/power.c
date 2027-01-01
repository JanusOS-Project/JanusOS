// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A modal power slider. The port owns the actual shutdown.
 */
#include "gui/measure.h"
#include "gui/motion.h"
#include "wm/power.h"
#include "alert.h"
#include "battery.h"
#include "phone.h"
#include "wm/layer.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/crown.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/power.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

static lv_obj_t *menu, *thumb, *prompt;
static bool dragging, confirmed;

/*
 * A crown press closes the slider; a turn is the menu's own view's, through its crown targets.
 * gui_crown_turn() leaves a view it is not given alone, as before the menu is shown.
 */
static bool input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS) {
		wm_power_close();
		return true;
	}
	if (ev->kind == WM_INPUT_CROWN_TURN)
		return gui_crown_turn(menu, ev->steps, ev->phases);
	return false;
}

static const struct layer power_layer = { .name = "power", .input = input, .dark = wm_power_close };
static struct gui_motion spring;
static int32_t origin, home, travel;

#define POWER_XML "S:system/power.xml"

static bool requested, preparing;

bool power_preparing(void)
{
	return preparing || requested;
}

static int present(void);

static void preload(void *unused)
{
	int status = gui_preload(&menu, POWER_XML);
	(void)unused;
	if (status == GUI_READY)
		status = gui_component_prepare("power", POWER_XML);
	if (status == 0 && !gui_schedule(preload, &menu, requested))
		return;
	if (status == 1) {
		if (requested && present())
			LOG_ERR("power: failed to present menu");
		return;
	}
	LOG_ERR("power: resource preparation failed");
	wm_power_close();
}

void wm_power_prepare(int active)
{
	if (menu || requested || battery_active())
		return;
	if (active)
		preparing = !gui_defer(preload, &menu);
	else
		wm_power_close();
}

int wm_power_open(void)
{
	if (menu || requested)
		return 0;
	battery_close();
	phone_panel_yield();
	alert_yield();
	requested = true;
	if (!gui_schedule(preload, &menu, true))
		return 0;
	wm_power_close();
	return -1;
}

void wm_power_close(void)
{
	preparing = false;
	requested = false;
	gui_preload_release(&menu);
	gui_cancel(&menu);
	if (menu) {
		gui_motion_stop(&spring);
		layer_remove(&power_layer);
		lv_obj_delete(menu);
		menu = NULL;
	}
	gui_component_release("power");
	dragging = false;
	confirmed = false;
}

int wm_power_confirmed(void)
{
	if (!confirmed)
		return 0;
	wm_power_close();
	return 1;
}

static void cancel(lv_event_t *event)
{
	(void)event;
	wm_power_close();
}

static void controls(lv_event_t *event)
{
	(void)event;
	wm_power_close();
	battery_open();
}

static void slide(void *obj, int32_t dx)
{
	lv_obj_set_x(obj, home + dx);
	lv_obj_set_style_opa(prompt, LV_OPA_COVER - LV_MIN(LV_OPA_COVER, dx * 700 / travel), 0);
}

static void restore(void *owner, int32_t value, bool final)
{
	(void) final;
	slide(owner, value);
}

static void reset(void)
{
	gui_motion_set(&spring, lv_obj_get_x(thumb) - home, 0);
	gui_motion_to(&spring, 0, 190, restore, thumb);
}

static void drag(lv_event_t *event)
{
	lv_event_code_t code = lv_event_get_code(event);
	lv_indev_t *input = lv_indev_active();
	lv_point_t point;
	lv_area_t bounds;
	int32_t dx;

	if (!input || confirmed)
		return;
	if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED &&
	    code != LV_EVENT_PRESS_LOST)
		return;
	lv_indev_get_point(input, &point);
	if (code == LV_EVENT_PRESSED) {
		gui_motion_stop(&spring);
		origin = point.x - (lv_obj_get_x(thumb) - home);
		dragging = true;
		return;
	}
	if (!dragging)
		return;
	lv_obj_get_coords(lv_obj_get_parent(thumb), &bounds);
	if (code == LV_EVENT_PRESS_LOST || point.y < bounds.y1 || point.y > bounds.y2) {
		dragging = false;
		reset();
		return;
	}
	dx = LV_CLAMP(0, point.x - origin, travel);
	slide(thumb, dx);
	if (code == LV_EVENT_RELEASED) {
		dragging = false;
		if (dx * 100 >= travel * 93) {
			slide(thumb, travel);
			confirmed = true;
			LOG_INF("power: confirmed");
		} else {
			reset();
		}
	}
}

static void status(lv_obj_t *battery, lv_obj_t *bolt)
{
	struct dc_power_battery b = { 0 };

	if (dc_read(&dc_power_battery, &b, sizeof(b)) == DC_OK)
		lv_label_set_text_fmt(battery, "%u%%", (unsigned int)b.percent);
	else
		lv_label_set_text(battery, "--%");
	if (b.charging != DC_CHARGE_CHARGING) {
		lv_obj_set_hidden(bolt, true);
		if (b.charging == DC_CHARGE_NONE || b.charging == DC_CHARGE_UNKNOWN)
			lv_obj_add_state(battery, LV_STATE_CHECKED);
	} else {
		gui_layout(menu);
		lv_obj_align_to(bolt, battery, LV_ALIGN_OUT_LEFT_MID, -3, 0);
	}
}

static int present(void)
{
	lv_obj_t *back, *battery, *bolt;

	if (menu)
		return 0;
	if (layer_push_modal(&power_layer)) {
		wm_power_close();
		return -1;
	}
	gui_cancel(&menu);
	menu = gui_component_take(lv_layer_top(), "power", POWER_XML);
	if (!menu) {
		gui_motion_stop(&spring);
		layer_remove(&power_layer);
		goto fail;
	}
	back = lv_obj_find_by_name(menu, "cancel");
	thumb = lv_obj_find_by_name(menu, "thumb");
	battery = lv_obj_find_by_name(menu, "battery");
	bolt = lv_obj_find_by_name(menu, "charging");
	prompt = lv_obj_find_by_name(menu, "prompt");
	if (!back || !thumb || !battery || !bolt || !prompt)
		goto fail;
	status(battery, bolt);
	lv_obj_add_event_cb(battery, controls, LV_EVENT_CLICKED, NULL);
	gui_layout(menu);
	home = lv_obj_get_x(thumb);
	travel = lv_obj_get_width(lv_obj_get_parent(thumb)) - lv_obj_get_width(thumb) - 2 * home;
	if (travel <= 0)
		goto fail;
	lv_obj_set_press_lock(thumb, true);
	lv_obj_add_event_cb(thumb, drag, LV_EVENT_ALL, NULL);
	lv_obj_add_event_cb(back, cancel, LV_EVENT_CLICKED, NULL);
	LOG_INF("power: menu open");
	return 0;
fail:
	wm_power_close();
	return -1;
}
