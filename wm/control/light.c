// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The flashlight: a white page as bright as the panel can be. Both end together, with the first
 * press or tap, as the screen goes dark, and by themselves before a forgotten one has emptied the
 * battery.
 */
#include "control.h"

#include "gui/motion.h"
#include "gui/still.h"
#include "wm/display.h"

/* The screen stays lit for so long, then it goes dark in its usual time */
#define LONGEST_MS 180000
/* The hint is there for a moment, and goes */
#define HINT_MS 2000
#define FADE_MS 500

static lv_obj_t *hint;
static lv_timer_t *fades, *ends;
static struct gui_motion fade;

static void fade_step(void *owner, int32_t value, bool final)
{
	(void) final;
	gui_still_changed(owner);
	lv_obj_set_style_opa(owner, (lv_opa_t)value, 0);
}

static void hint_over(lv_timer_t *timer)
{
	(void)timer;
	fades = NULL;
	gui_motion_set(&fade, LV_OPA_COVER, 0);
	gui_motion_to(&fade, LV_OPA_TRANSP, FADE_MS, fade_step, hint);
}

static void forgotten(lv_timer_t *timer)
{
	(void)timer;
	ends = NULL;
	control_back();
}

static void tapped(lv_event_t *e)
{
	(void)e;
	if (control_takes())
		control_back();
}

static int built(lv_obj_t *view)
{
	hint = lv_obj_find_by_name(view, "hint");
	return hint && lv_obj_add_event_cb(view, tapped, LV_EVENT_CLICKED, NULL) ? 0 : -1;
}

static lv_timer_t *once(lv_timer_cb_t cb, uint32_t ms)
{
	lv_timer_t *timer = lv_timer_create(cb, ms, NULL);

	if (timer)
		lv_timer_set_repeat_count(timer, 1);
	return timer;
}

static void hide(void)
{
	wm_display_override(0);
	gui_motion_stop(&fade);
	if (fades)
		lv_timer_delete(fades);
	if (ends)
		lv_timer_delete(ends);
	fades = ends = NULL;
}

static int show(void)
{
	ends = once(forgotten, LONGEST_MS);
	/* None that nothing would end */
	if (!ends)
		return -1;
	fades = once(hint_over, HINT_MS);
	fade_step(hint, LV_OPA_COVER, true);
	wm_display_override(100);
	return 0;
}

const struct control_page control_light = {
	.name = "control_light",
	.xml = "S:system/control/light.xml",
	.built = built,
	.show = show,
	.hide = hide,
	.lit = true,
};
