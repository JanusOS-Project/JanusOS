// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Gather the UI inputs to the portable display policy.
 */

#include "wm/display.h"
#include "wm/layer.h"
#include "wm/launcher.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "osal/time.h"
#include "osal/timer.h"
#include "datacenter/topics/power.h"
#include "wrist.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

static struct display_gesture pending;
static struct wrist_turn turn;
/* wm_display_light() was called since the last decision */
static bool asked;
/* What the screen is lit with whatever the setting, 0 for the setting */
static uint8_t override;
/* When the watch was last used, and when its screen was lit, which counts as use */
static uint32_t used, lit;
/* What is shown is being looked at without a touch */
static bool watched;

/* The last of the battery is not for looking on: then the time-out is as ever */
static bool watching(void)
{
	struct dc_power_battery battery;

	return watched && (dc_read(&dc_power_battery, &battery, sizeof(battery)) != DC_OK ||
			   battery.level != DC_BATTERY_CRITICAL);
}

#ifdef CONFIG_JANUS_MOTION
static void gesture_received(const struct dc_topic *topic, const void *payload, void *user)
{
	(void)user;
	/* The executor runs after the port poll. Ensure another turn even
	 * when the display is dark and there is no periodic GUI timer. */
	if (wrist_post(&pending, topic, payload))
		gui_wake();
	turn.on = false;
}

/* Nothing else gives the GUI of a dark screen a turn, in which it ends one that nothing followed */
static void turn_expired(void *arg)
{
	(void)arg;
	gui_wake();
}

static void turn_received(const struct dc_topic *topic, const void *payload, void *user)
{
	static osal_timer_t limit;
	const struct dc_health_turn *event = payload;

	(void)topic;
	(void)user;
	/* Later than the limit, or the one decision that follows could still find time left */
	if (!limit)
		limit = osal_timer_create(turn_expired, NULL, WRIST_TURN_LIMIT_MS + 100, false);
	turn.since_ms = osal_time_ms();
	turn.on = !event->over && limit && osal_timer_start(limit) == OSAL_OK;
	if (event->over)
		osal_timer_stop(limit);
	gui_wake();
}
#endif

void wm_display_start(void)
{
#ifdef CONFIG_JANUS_MOTION
	if (!dc_subscribe(&dc_health_turn, gui_dc_exec(), turn_received, NULL))
		LOG_WRN("no early power for the screen");
	if (!dc_subscribe(&dc_health_raise, gui_dc_exec(), gesture_received, NULL))
		LOG_WRN("wrist wake unavailable");
	if (!dc_subscribe(&dc_health_lower, gui_dc_exec(), gesture_received, NULL))
		LOG_WRN("wrist blank unavailable");
#endif
}

void wm_display_light(void)
{
	asked = true;
	/* Another turn of the GUI, which a dark screen gives no reason for */
	gui_wake();
}

void wm_display_override(uint8_t percent)
{
	if (override == percent)
		return;
	override = LV_MIN(percent, 100);
	/* The port asks for it in its next turn */
	gui_wake();
}

uint8_t wm_display_brightness(uint8_t wanted)
{
	return override ? override : wanted;
}

void wm_display_used(void)
{
	used = osal_time_ms();
}

void wm_display_watch(bool on)
{
	if (watched && !on) {
		bool untouched = used == lit;

		/* The time starts again, and for the wrist nobody has used the watch */
		used = osal_time_ms();
		if (untouched)
			lit = used;
	}
	watched = on;
}

void wm_display_lit(void)
{
	used = lit = osal_time_ms();
}

uint32_t wm_display_idle(void)
{
	return osal_time_ms() - used;
}

enum display_action wm_display_next(bool dark, bool interacting, uint32_t inactive_ms,
				    uint32_t timeout_ms)
{
	const struct layer *top = layer_top();
	struct display_activity activity = {
		.now_ms = osal_time_ms(),
		.inactive_ms = inactive_ms,
		.timeout_ms = timeout_ms,
		.used = used != lit,
		.dark = dark,
		.interacting = interacting,
		.asked = asked,
		.keep_visible = top && top->keep_visible,
		.watched = watching(),
	};

	asked = false;
	activity.turning = wrist_turning(&turn, dark, activity.now_ms);
	if (pending.action || activity.turning) {
		struct dc_power_profile profile;

		activity.protected_view = layer_modal() || launcher_animating();
		activity.wrist = dc_read(&dc_power_profile, &profile, sizeof(profile)) == DC_OK &&
				 profile.wrist;
	}
	return display_decide(&pending, &activity);
}
