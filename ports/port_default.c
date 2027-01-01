// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The default port, see ports/port.h. A board whose screen and touch panel have Zephyr drivers
 * only describes them in its devicetree; screen/ brings them up (screen/screen.h). A port,
 * ports/<board>/, overrides only the functions that differ.
 */
#include "port.h"
#include "cpu_freq.h"

#include "screen/screen.h"
#include "trace/power.h"
#include "trace/record.h"
#include "trace/usage.h"

#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>

LOG_MODULE_REGISTER(port, CONFIG_JANUS_PORT_LOG_LEVEL);

#if CONFIG_JANUS_SCREEN_IDLE_MS > 0
#include <zephyr/sys/poweroff.h>
#include "gui/gesture.h"
#include "gui/gui.h"
#ifdef CONFIG_JANUS_CPU_GOVERNOR
#include "gui/motion.h"
#include "gui/transition.h"
#endif
#include "wm/power.h"
#include "wm/input.h"
#include "../main/profile.h"
#include "../main/screen_state.h"
#include "power.h"
#include "power/panel.h"
#include "wake_buttons.h"
#include "services/services.h"

BUILD_ASSERT((int)PMON_CROWN == (int)RECORD_WHY_CROWN && (int)PMON_LOWER == (int)RECORD_WHY_LOWER &&
		     (int)PMON_TOUCH == (int)RECORD_WHY_TOUCH,
	     "what wakes the panel has the same numbers in both");

#define POWER_HOLD_MS	 3000U
#define POWER_PREPARE_MS 1500U

#include "wm/display.h"
#include "datacenter/topics/power.h"

static bool buttons_ready;
/* port_input_stay_lit() */
static bool stay_lit;
static atomic_t dark;
static atomic_t wake;
static atomic_t activity;
/* As the touch panel last told; the finger's use of the watch is for gesture_busy() to say */
static atomic_t touching;
static atomic_t crown, clicks, turns, phases;
/* The crown's key went down since the GUI last looked, for a press shorter than that takes */
static atomic_t crown_pressed;
static atomic_t down;
/* Presses of the lower key that ended before the hold did: the side key's */
static atomic_t sides;
/* One expiration per press, consumed by the GUI while the button is still down. */
static K_TIMER_DEFINE(power_hold, NULL, NULL);

#ifdef CONFIG_JANUS_TIMER_IDLE
static struct wake_edges edges;
static struct k_spinlock edges_lock;

bool port_dark_idle(void)
{
	return atomic_get(&dark) && !atomic_get(&wake) && !atomic_get(&crown) && !atomic_get(&down);
}

void port_wake_keys(uint8_t keys)
{
	k_spinlock_key_t lock;
	enum pmon_key key = keys & PORT_CROWN ? PMON_CROWN : PMON_LOWER;

	if (!keys || !atomic_get(&dark))
		return;
	lock = k_spin_lock(&edges_lock);
	edges.at = k_uptime_get_32();
	edges.pending = keys;
	k_spin_unlock(&edges_lock, lock);
#ifdef CONFIG_JANUS_POWER_MONITOR
	pmon_press(key);
#endif
	if (keys & PORT_CROWN)
		atomic_set(&crown_pressed, 1);
	atomic_cas(&wake, 0, key);
	gui_wake();
}
#endif

#ifdef CONFIG_JANUS_TOUCH_WAKE
static void wake_touch(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
	if (evt->type == INPUT_EV_KEY && evt->code == INPUT_KEY_WAKEUP && evt->value &&
	    atomic_get(&dark) && atomic_cas(&wake, 0, PMON_TOUCH)) {
#ifdef CONFIG_JANUS_POWER_MONITOR
		pmon_press(PMON_TOUCH);
#endif
		gui_wake();
	}
}
#if DT_HAS_CHOSEN(zephyr_touch)
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_CHOSEN(zephyr_touch)), wake_touch, NULL);
#else
/* The port of a simulated screen reports its touches, of no device */
INPUT_CALLBACK_DEFINE(NULL, wake_touch, NULL);
#endif
#endif

/* Only physical buttons count. The touch panel reports INPUT_BTN_TOUCH too. */
static void button_event(struct input_event *evt, void *user_data)
{
	bool pressed = evt->value != 0;
	bool consumed = false;

	ARG_UNUSED(user_data);
	if (evt->type != INPUT_EV_KEY || (evt->code != INPUT_KEY_ENTER && evt->code != INPUT_KEY_1))
		return;
#ifdef CONFIG_JANUS_TIMER_IDLE
	K_SPINLOCK(&edges_lock) {
		uint8_t mask = evt->code == INPUT_KEY_ENTER ? PORT_CROWN : PORT_LOWER;

		consumed = wake_duplicate(&edges, mask, k_uptime_get_32(),
					  2 * DT_PROP(DT_PARENT(DT_ALIAS(crown_key)),
						      debounce_interval_ms));
		consumed |= port_button_waking(mask);
	}
#endif
#ifdef CONFIG_JANUS_POWER_TRACE
	pmon_button(evt->code == INPUT_KEY_ENTER ? PMON_CROWN : PMON_LOWER, pressed);
#endif
#ifdef CONFIG_JANUS_POWER_MONITOR
	if (pressed && !consumed && atomic_get(&dark))
		pmon_press(evt->code == INPUT_KEY_ENTER ? PMON_CROWN : PMON_LOWER);
#endif
	record_key(evt->code == INPUT_KEY_ENTER ? RECORD_KEY_CROWN : RECORD_KEY_LOWER, pressed);
	if (evt->code == INPUT_KEY_ENTER) {
		if (pressed)
			atomic_set(&crown_pressed, 1);
		if (!atomic_set(&crown, pressed) && pressed && !consumed && !atomic_get(&dark))
			atomic_inc(&clicks);
	} else if (atomic_set(&down, pressed) != pressed) {
		/* A press that wakes the panel is consumed, even if held. */
		if (pressed && !consumed && !atomic_get(&dark)) {
			usage_input();
			k_timer_start(&power_hold, K_MSEC(POWER_HOLD_MS), K_NO_WAIT);
		} else if (!pressed) {
			/* It runs only for a press that counts, until that is the power menu's */
			if (k_timer_remaining_get(&power_hold)) {
				atomic_inc(&sides);
				gui_wake();
			}
			k_timer_stop(&power_hold);
		}
	}
	atomic_set(&activity, 1);
	if (pressed && !consumed) {
		atomic_cas(&wake, 0, evt->code == INPUT_KEY_ENTER ? PMON_CROWN : PMON_LOWER);
		gui_wake();
	}
}

INPUT_CALLBACK_DEFINE(PORT_BUTTONS, button_event, NULL);

static void power_poll(void)
{
	static bool preparing;
	uint32_t left = k_timer_remaining_get(&power_hold);

	if (k_timer_status_get(&power_hold)) {
		preparing = false;
		profile_input();
		if (wm_power_open())
			LOG_ERR("cannot open power menu");
	} else if (left && left <= POWER_HOLD_MS - POWER_PREPARE_MS && atomic_get(&down)) {
		preparing = true;
		wm_power_prepare(1);
	} else if (preparing) {
		preparing = false;
		wm_power_prepare(0);
	}
}

#ifdef CONFIG_JANUS_MOTION_STATS
static void raise_frame(void *user)
{
	ARG_UNUSED(user);
	LOG_INF("raise frame at=%u", k_uptime_get_32());
}
#endif

static uint32_t idle_timeout = CONFIG_JANUS_SCREEN_IDLE_MS;

/* What "power/profile" has, -1 before it has said so: the display starts with its own */
static int profile_brightness = -1;

/* Have the screen as bright as window management wants it now */
static void brightness_poll(lv_display_t *disp)
{
	static int told = -1;
	int now;

	if (profile_brightness < 0)
		return;
	now = wm_display_brightness(profile_brightness);
	if (now != told)
		screen_brightness(disp, told = now);
}

static void profile_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_power_profile *profile = payload;

	ARG_UNUSED(topic);
	idle_timeout = profile->timeout_s ? profile->timeout_s * 1000U :
					    CONFIG_JANUS_SCREEN_IDLE_MS;
	profile_brightness = profile->brightness;
	brightness_poll(user);
}

/* Tell WM whether the crown's key is down, as that changes: a finger on it turns the crown too,
 * whether its press is an event or only woke the screen. A press that has come and gone since the
 * last poll is told as both */
static void crown_key_poll(void)
{
	static bool told;
	bool now, pressed;

	pressed = atomic_clear(&crown_pressed);
	now = atomic_get(&crown);
	if (pressed && !told)
		wm_crown_key(told = true);
	if (now != told)
		wm_crown_key(told = now);
}

/* Tell WM that the side key went down for a press, and after that has been delivered that it is
 * up: what the press opens is made ready meanwhile. A key that is held for the power menu is up for
 * WM once the hold is over */
static void side_key_poll(void)
{
	static bool told;
	bool now = atomic_get(&down) && k_timer_remaining_get(&power_hold);

	if (now != told)
		wm_side_key(told = now);
}

/* The devices of the dark screen (power/panel.h) */
static void panel_hold(bool on)
{
#ifdef CONFIG_JANUS_TIMER_IDLE
	port_power_prepare(on);
#else
	ARG_UNUSED(on);
#endif
}

static void panel_wake(bool on)
{
#ifdef CONFIG_JANUS_TIMER_IDLE
	port_power_screen(on);
#else
	ARG_UNUSED(on);
#endif
}

static int panel_resume(void)
{
#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
	return screen_resume();
#else
	return 0;
#endif
}

static void panel_suspend(void)
{
#ifdef CONFIG_JANUS_SCREEN_DEVICE_PM
	screen_suspend(gui_wake);
#endif
}

static const struct panel_ops panel = {
	.hold = panel_hold,
	.wake = panel_wake,
	.resume = panel_resume,
	.suspend = panel_suspend,
};

void port_input_poll(void)
{
	lv_display_t *disp = lv_display_get_default();
	atomic_val_t press = atomic_clear(&wake);
	bool held = atomic_get(&crown) || atomic_get(&down);
	int n = atomic_clear(&clicks);
	int side = atomic_clear(&sides);
	int steps = atomic_clear(&turns);
	int motion = atomic_clear(&phases);
	bool blank = atomic_get(&dark);
	bool input = held || press || n || side || steps || motion || gesture_busy();
	enum display_action action;
	bool wrist, asked;

	/* On a dark screen, too: it is lit again as the setting has it */
	brightness_poll(disp);
	crown_key_poll();
	if (!blank && (atomic_clear(&activity) || input)) {
		input = true;
		wm_display_used();
	}
#ifdef CONFIG_JANUS_CPU_GOVERNOR
	/* A single late watchface update is load, not a new interaction.
	 * Boost ongoing transitions even between input events. */
	if (!blank && (input || gui_motion_busy() || tr_busy()))
		port_cpu_interact();
#endif
	action = wm_display_next(blank, !blank && input, blank ? 0 : wm_display_idle(),
				 idle_timeout);
	wrist = action == DISPLAY_RAISE;
	asked = action == DISPLAY_LIGHT;

	if (atomic_get(&dark)) {
		static struct panel_power power;
#ifdef CONFIG_JANUS_MOTION_STATS
		static bool from_wrist;
#endif
		/* Without devices to power there is nothing to get ready */
		bool prepare = IS_ENABLED(CONFIG_JANUS_SCREEN_DEVICE_PM) &&
			       action == DISPLAY_PREPARE;
		bool light = press || wrist || asked;
		int rc;

		if (light)
			record_why(press ? (enum record_why)press :
				   wrist ? RECORD_WHY_WRIST :
					   RECORD_WHY_ASKED);
#ifdef CONFIG_JANUS_MOTION_STATS
		if (light && (!power.lighting || press))
			from_wrist = wrist && !press;
#endif
#ifdef CONFIG_JANUS_POWER_MONITOR
		/* Also cover a press delivered while the tail frame drained. A wake that was
		 * asked for is of no source the monitor names, and counts among the others. */
		if (press || wrist)
			pmon_press(press ? press : PMON_WRIST);
#endif
		if (!panel_dark(&power, &panel, light, prepare, &rc)) {
			if (rc)
				LOG_ERR("cannot wake display (%d)", rc);
			return;
		}
		screen_blank(disp, false);
		atomic_clear(&dark);
#ifdef CONFIG_JANUS_STANDBY_AUDIT
		gui_after_frame(port_power_frame, NULL);
#endif
		wm_display_lit();
#ifdef CONFIG_JANUS_MOTION_STATS
		if (from_wrist) {
			LOG_INF("wrist wake at=%u", k_uptime_get_32());
			gui_after_frame(raise_frame, NULL);
		}
#endif
		main_screen_state(DC_SCREEN_ON);
		LOG_INF("panel wake");
		return;
	}

	if (n || side || steps || motion)
		profile_input();
	while (n-- > 0) {
		const struct wm_input event = { .kind = WM_INPUT_CROWN_PRESS };

		wm_input(&event);
	}
	while (side-- > 0) {
		const struct wm_input event = { .kind = WM_INPUT_SIDE_PRESS };

		wm_input(&event);
	}
	side_key_poll();
	if (steps || motion) {
#if DT_NODE_HAS_PROP(DT_NODELABEL(crown), phase_axis)
		const int phases = motion;
#else
		/* As a crown with a phase axis counts them */
		const int phases = LV_CLAMP(-20, steps, 20) * WM_CROWN_DETENT;
#endif
		const struct wm_input event = { .kind = WM_INPUT_CROWN_TURN,
						.steps = steps,
						.phases = phases };

		wm_input(&event);
	}

	power_poll();
	if (!held && wm_power_confirmed()) {
#ifdef CONFIG_POWEROFF
		LOG_INF("powering off");
		screen_blank(disp, true);
		services_stopping();
		LOG_PANIC();
		sys_poweroff();
#elif defined(CONFIG_JANUS_RAM_TEST)
		LOG_WRN("power off refused: this RAM image only ever restarts");
#else
		LOG_INF("power off confirmed: a simulator stays on");
#endif
	}
	if (buttons_ready && !stay_lit && (action == DISPLAY_LOWER || action == DISPLAY_TIMEOUT)) {
		/* Close the input gate before draining the tail. A press before
		 * the gate cancels blanking. A later one wakes and is consumed. */
		atomic_set(&dark, 1);
		if (atomic_get(&activity) || gesture_busy() || atomic_get(&wake)) {
			atomic_clear(&dark);
			return;
		}
		usage_ended(action == DISPLAY_LOWER ? USAGE_END_LOWERED : USAGE_END_TIMEOUT);
		record_why(action == DISPLAY_LOWER ? RECORD_WHY_WRIST : RECORD_WHY_TIMEOUT);
		if (screen_blank(disp, true) == 0) {
#ifdef CONFIG_JANUS_POWER_MONITOR
			pmon_dark();
#endif
			panel_suspend();
			main_screen_state(DC_SCREEN_OFF);
			LOG_INF("panel off");
			panel_wake(false);
#ifdef CONFIG_JANUS_MOTION_STATS
			if (action == DISPLAY_LOWER)
				LOG_INF("wrist blank at=%u", k_uptime_get_32());
#endif
		} else {
#ifdef CONFIG_JANUS_POWER_MONITOR
			pmon_blocked(PMON_BLANK_FAILED);
#endif
			LOG_WRN("cannot blank display");
			atomic_clear(&dark);
			wm_display_used();
		}
	}
}

static void buttons_start(void)
{
	int rc = port_buttons_start();

#ifdef CONFIG_JANUS_TIMER_IDLE
	if (!rc)
		rc = port_buttons_listen();
#endif
	/* Leave touch and the recovery link accessible on a failed wake source. */
	buttons_ready = rc == 0;
	if (rc)
		LOG_ERR("wake buttons unavailable (%d), automatic blanking disabled", rc);
}

/* Once the UI is up on disp */
static void display_start(lv_display_t *disp)
{
	wm_display_start();
	if (!dc_subscribe(&dc_power_profile, gui_dc_exec(), profile_changed, disp))
		LOG_WRN("using default display settings");
#ifdef CONFIG_JANUS_TIMER_IDLE
	port_power_screen(true);
#endif
	wm_display_lit();
}

void port_input_start(lv_display_t *disp)
{
	buttons_start();
	display_start(disp);
}

void port_input_stay_lit(bool on)
{
	stay_lit = on;
	/* The time until it goes dark starts now, not when it was last used */
	wm_display_used();
}
#endif

/* On the input thread: the keys' presses and releases, the crown's steps */
static void on_input(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);
#if CONFIG_JANUS_SCREEN_IDLE_MS > 0
#ifdef CONFIG_JANUS_CPU_GOVERNOR
	if (evt->type == INPUT_EV_KEY || evt->type == INPUT_EV_REL || evt->type == INPUT_EV_ABS)
		port_cpu_interact();
#endif
	/* Cover a contact before LVGL sees it, including a stationary hold. */
	if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_TOUCH) {
		bool changed = atomic_set(&touching, evt->value != 0) != (evt->value != 0);

		if (changed && !atomic_get(&dark))
			atomic_set(&activity, 1);
	}
#endif
	if (evt->type == INPUT_EV_KEY && (evt->code == INPUT_KEY_ENTER || evt->code == INPUT_KEY_1))
		LOG_INF("%s %s", evt->code == INPUT_KEY_ENTER ? "crown" : "down key",
			evt->value ? "pressed" : "released");
	else if (evt->type == INPUT_EV_KEY && evt->code == INPUT_KEY_2)
		LOG_INF("far key %s", evt->value ? "pressed" : "released");
	else if (evt->type == INPUT_EV_REL && evt->code == INPUT_REL_DIAL) {
		record_crown(0, evt->value);
#if CONFIG_JANUS_SCREEN_IDLE_MS > 0 && DT_NODE_HAS_PROP(DT_NODELABEL(crown), phase_axis)
		atomic_set(&activity, 1);
		if (!atomic_get(&dark))
			atomic_add(&phases, evt->value);
#endif
	} else if (evt->type == INPUT_EV_REL && evt->code == INPUT_REL_WHEEL) {
		record_crown(evt->value, 0);
#if CONFIG_JANUS_SCREEN_IDLE_MS > 0
		atomic_set(&activity, 1);
		if (!atomic_get(&dark))
			atomic_add(&turns, evt->value);
#endif
		LOG_DBG("crown turned %d", evt->value);
	}
}

INPUT_CALLBACK_DEFINE(NULL, on_input, NULL);

/* How long the gui loop sleeps at most; touch input comes in on its own */
#define GUI_MAX_SLEEP_MS 10

__weak int port_init(void)
{
	return 0;
}

__weak int port_gui(void)
{
	return port_default_gui();
}

__weak void port_exit(int status)
{
	port_default_exit(status);
}

void port_default_exit(int status)
{
	LOG_INF("JanusOS stopped, status %d", status);
	k_sleep(K_FOREVER);
}

__weak const struct device *port_display(void)
{
	return port_default_display();
}

const struct device *port_default_display(void)
{
	return screen_display();
}

int port_default_gui(void)
{
	lv_display_t *disp;

#if CONFIG_JANUS_SCREEN_IDLE_MS > 0
	buttons_start();
#endif
	disp = screen_start(port_display());
	if (disp == NULL)
		return 1;
	main_ui_start(disp);
#if CONFIG_JANUS_SCREEN_IDLE_MS > 0
	display_start(disp);
	main_gui_loop(port_input_poll, GUI_MAX_SLEEP_MS);
#else
	main_gui_loop(NULL, GUI_MAX_SLEEP_MS);
#endif
	return 0;
}
