// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The buttons of the control center. Each shows what a service has published. A tap that asks a
 * service for something shows on its button at once, until the service has answered: then the
 * button shows what is so, and a notice says when that is not what was asked for.
 */
#include "control.h"
#include "../text/moment.h"

#include "../overlay/notice.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "gui/text.h"
#include "osal/log.h"
#include "osal/time.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long a service may take to answer, and the phone, which is asked over the air */
#define REPLY_MS      2000
#define RING_REPLY_MS 5000
/* How long the phone rings */
#define RING_S 10
/* One breath of an icon */
#define BREATH_MS 1200

/* How a button looks. LATER is Do Not Disturb's that turns on by itself, DIM one that can do
 * nothing now */
enum look {
	UNKNOWN,
	OFF,
	LATER,
	ON,
	DIM,
};

enum name {
	QUIET,
	VIBRATION,
	SAVER,
	LIGHT,
	FIND,
	BRIGHTNESS,
	SETTINGS,
	BUTTONS,
};

#define INK 0x1c1c1e

static struct button {
	const char *id;
	/* The button's while it is on, and that of its icon on it */
	uint32_t color, ink;
	/* What it asks a service for, one thing at a time: the answer that is waited for, what was
	 * asked, and what is wanted by now, or -1 */
	dc_call_t call;
	int sent, wanted;
	lv_obj_t *obj;
	enum look look;
} buttons[BUTTONS] = {
	[QUIET] = { "quiet", 0x5e5ce6, 0xffffff },
	[VIBRATION] = { "vibration", 0xff375f, 0xffffff },
	[SAVER] = { "saver", 0xffd60a, INK },
	[LIGHT] = { "light", 0xfff3c4, INK },
	[FIND] = { "find", 0x30d158, 0xffffff },
	[BRIGHTNESS] = { "brightness", 0xffffff, INK },
	[SETTINGS] = { "settings", 0xffffff, INK },
};

static lv_obj_t *view, *icon, *small_icon, *when, *cell, *level;
/* Between show() and hide() */
static bool visible;
/* Until when the phone rings, by osal_time_ms(), while it does, and what tells that it is over */
static uint32_t rings_until;
static bool rings;
static lv_timer_t *silence;
/* Settings is on its way, and since when that shows */
static bool opens;
static struct gui_motion breath;
static uint32_t breathes_from;

static void refresh(void);

/* ---------------------------------------------------------------- what they show */

static void paint(struct button *b, enum look look)
{
	uint32_t color = 0xffffff, ink = 0xffffff;
	lv_opa_t opa = LV_OPA_COVER * 15 / 100;

	if (b->look == look)
		return;
	b->look = look;
	if (look == ON) {
		color = b->color;
		ink = b->ink;
		opa = LV_OPA_COVER;
	} else if (look == LATER) {
		color = 0xebebf5;
		ink = INK;
		opa = LV_OPA_COVER * 72 / 100;
	}
	gui_still_changed(b->obj);
	lv_obj_set_style_bg_color(b->obj, lv_color_hex(color), 0);
	lv_obj_set_style_bg_opa(b->obj, opa, 0);
	lv_obj_set_style_text_color(b->obj, lv_color_hex(ink), 0);
	lv_obj_set_style_text_opa(b->obj, look == DIM ? LV_OPA_COVER * 35 / 100 : LV_OPA_COVER, 0);
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
	if (lv_obj_is_hidden(obj) == hidden)
		return;
	gui_still_changed(obj);
	lv_obj_set_hidden(obj, hidden);
}

/* The time below the icon, or none */
static void caption(const char *text)
{
	set_hidden(icon, text != NULL);
	set_hidden(small_icon, text == NULL);
	set_hidden(when, text == NULL);
	if (text && strcmp(lv_label_get_text(when), text))
		(void)gui_text_set(when, text);
}

static void show_quiet(void)
{
	struct button *b = &buttons[QUIET];
	struct dc_quiet_now now = { .look = DC_QUIET_OFF };
	char text[MOMENT_TEXT_MAX];
	const char *family;

	if (dc_read(&dc_quiet_now, &now, sizeof(now)) != DC_OK)
		now = (struct dc_quiet_now){ .look = DC_QUIET_OFF };
	/* What was asked for has no time before the service has worked it out */
	if (b->wanted >= 0 && (b->wanted != DC_QUIET_SET_OFF) != (now.look == DC_QUIET_ON)) {
		paint(b, b->wanted != DC_QUIET_SET_OFF ? ON : OFF);
		caption(NULL);
		return;
	}
	if (now.look == DC_QUIET_OFF) {
		paint(b, OFF);
		caption(NULL);
		return;
	}
	if (now.look == DC_QUIET_LATER && now.day == DC_QUIET_NEVER) {
		paint(b, LATER);
		caption(NULL);
		return;
	}
	family = now.look == DC_QUIET_ON ? "control.on" : "control.later";
	moment_text(family, now.day == DC_QUIET_NEVER ? DC_QUIET_NEVER : DC_QUIET_TODAY, now.minute,
		    text, sizeof(text));
	paint(b, now.look == DC_QUIET_ON ? ON : LATER);
	caption(text);
}

/* A switch that a service has: what is asked for is shown until it has answered */
static bool on_of(const struct button *b, bool is)
{
	return b->wanted >= 0 ? b->wanted : is;
}

static bool vibrates(void)
{
	struct dc_settings_haptics haptics = { 0 };

	(void)dc_read(&dc_settings_haptics, &haptics, sizeof(haptics));
	return haptics.on;
}

static struct dc_power_saver saver_now(void)
{
	struct dc_power_saver saver = { 0 };

	(void)dc_read(&dc_power_saver, &saver, sizeof(saver));
	return saver;
}

/* What the phone at hand can do of what this needs (docs/architecture/phone-features.md) */
static enum dc_phone_feature ring_now(void)
{
	struct dc_phone_features features = { 0 };

	(void)dc_read(&dc_phone_features, &features, sizeof(features));
	return (enum dc_phone_feature)features.ring;
}

static bool can_ring(void)
{
	return ring_now() == DC_FEATURE_READY;
}

/* Why it cannot, for a tap on a faint button */
static const char *no_ring(void)
{
	switch (ring_now()) {
	case DC_FEATURE_MISSING:
		return "@control.old_app";
	case DC_FEATURE_NEVER:
		return "@control.no_ring";
	default:
		return "@control.no_phone";
	}
}

static void silent(lv_timer_t *timer)
{
	(void)timer;
	silence = NULL;
	refresh();
}

/* The phone rings for as long as it was asked to, and nobody says so. A timer only while that can
 * be seen */
static bool ringing(void)
{
	int32_t left = (int32_t)(rings_until - osal_time_ms());

	if (rings && (left <= 0 || !can_ring()))
		rings = false;
	if (rings && !silence && visible) {
		silence = lv_timer_create(silent, (uint32_t)left + 1, NULL);
		if (silence)
			lv_timer_set_repeat_count(silence, 1);
	} else if (!rings && silence) {
		lv_timer_delete(silence);
		silence = NULL;
	}
	return rings;
}

static void set_state(lv_obj_t *obj, lv_state_t state, bool on)
{
	if (lv_obj_has_state(obj, state) == on)
		return;
	gui_still_changed(obj);
	lv_obj_set_state(obj, state, on);
}

static void show_battery(bool saves)
{
	struct dc_power_battery battery;
	bool known = dc_read(&dc_power_battery, &battery, sizeof(battery)) == DC_OK;

	set_hidden(cell, !known);
	set_hidden(level, !known);
	set_state(cell, LV_STATE_CHECKED, saves);
	set_state(level, LV_STATE_CHECKED, saves);
}

static void refresh(void)
{
	struct dc_power_saver saver = saver_now();
	bool saves = on_of(&buttons[SAVER], saver.on);
	/* A phone that has gone rings no more, also once it is back */
	bool calls = on_of(&buttons[FIND], ringing());

	if (!view)
		return;
	show_quiet();
	paint(&buttons[VIBRATION], on_of(&buttons[VIBRATION], vibrates()) ? ON : OFF);
	paint(&buttons[SAVER], saves ? ON : saver.available ? OFF : DIM);
	paint(&buttons[LIGHT], OFF);
	paint(&buttons[FIND], !can_ring() ? DIM : calls ? ON : OFF);
	paint(&buttons[BRIGHTNESS], OFF);
	paint(&buttons[SETTINGS], opens ? ON : OFF);
	show_battery(saves);
}

/* The icon fades to a third and comes back, for as long as there is something to wait for */
static void breathe(void *owner, int32_t now, bool final)
{
	int32_t at = (int32_t)((uint32_t)now - breathes_from) % BREATH_MS, half = BREATH_MS / 2;

	(void) final;
	if (at > half)
		at = BREATH_MS - at;
	lv_obj_set_style_text_opa(owner, (lv_opa_t)(LV_OPA_COVER - 170 * at / half), 0);
}

void control_lit(bool lit, bool waits)
{
	lv_obj_t *gear = view ? lv_obj_get_child(buttons[SETTINGS].obj, -1) : NULL;

	opens = lit;
	refresh();
	if (waits && gear) {
		breathes_from = lv_tick_get();
		/* It holds up nothing that waits for the gui to be at rest, as the page does */
		if (gui_motion_run(&breath, breathe, gear))
			gui_motion_calm(&breath, true);
	} else if (breath.active) {
		gui_motion_stop(&breath);
		gui_still_changed(gear);
		lv_obj_set_style_text_opa(gear, LV_OPA_COVER, 0);
	}
}

/* ---------------------------------------------------------------- what they ask for */

static void ask(struct button *b);

static void feel(void)
{
	struct dc_haptics_play play = { .pattern = "alert", .at_ms = osal_time_ms() };

	/* Nobody waits for the reply: without a motor the button has turned all the same */
	(void)dc_call(&dc_haptics_play, &play, sizeof(play), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);
}

/* What an answer means beyond the look of the button */
static void answered(struct button *b, int status)
{
	bool on = b->sent > 0;

	if (status != DC_OK) {
		LOG_WRN("control: %s not changed: %d", b->id, status);
		if (!control_shown())
			return;
		if (b == &buttons[FIND])
			notice_show("@phone.ring_failed");
		else if (b == &buttons[SAVER] && status == DC_EBUSY)
			notice_show("@control.charging");
		else
			notice_show("@control.failed");
		return;
	}
	if (b == &buttons[VIBRATION] && on)
		feel();
	if (b == &buttons[FIND]) {
		rings = on;
		rings_until = osal_time_ms() + RING_S * 1000;
	}
}

static void replied(int status, const void *result, void *user)
{
	struct button *b = user;
	int sent = b->sent;

	(void)result;
	b->call = NULL;
	/* Tapped again meanwhile: that is asked for next, whatever became of this */
	if (b->wanted != sent) {
		if (status == DC_OK)
			answered(b, status);
		ask(b);
		return;
	}
	b->wanted = -1;
	answered(b, status);
	refresh();
}

static int send(struct button *b)
{
	dc_exec_t gui = gui_dc_exec();

	switch (b - buttons) {
	case QUIET: {
		const struct dc_quiet_set set = { .choice = (uint8_t)b->sent };

		return dc_call(&dc_quiet_set, &set, sizeof(set), gui, replied, b, REPLY_MS,
			       &b->call);
	}
	case VIBRATION: {
		const struct dc_settings_haptics_set set = { .mask = 1u << DC_HAPTICS_ON,
							     .v.on = (uint8_t)b->sent };

		return dc_call(&dc_settings_haptics_set, &set, sizeof(set), gui, replied, b,
			       REPLY_MS, &b->call);
	}
	case SAVER: {
		const struct dc_power_saver_set set = { .mask = 1u << DC_SAVER_ON,
							.v.on = (uint8_t)b->sent };

		return dc_call(&dc_power_saver_set, &set, sizeof(set), gui, replied, b, REPLY_MS,
			       &b->call);
	}
	case FIND: {
		const struct dc_phone_find find = { .seconds = b->sent ? RING_S : 0 };

		return dc_call(&dc_phone_find, &find, sizeof(find), gui, replied, b, RING_REPLY_MS,
			       &b->call);
	}
	default:
		return DC_EINVAL;
	}
}

static void ask(struct button *b)
{
	int rc;

	b->sent = b->wanted;
	rc = send(b);
	if (rc != DC_OK)
		replied(rc, NULL, b);
}

static void want(struct button *b, int value)
{
	b->wanted = value;
	refresh();
	if (!b->call)
		ask(b);
}

void control_quiet_set(unsigned choice)
{
	want(&buttons[QUIET], (int)choice);
}

static void tapped(lv_event_t *e)
{
	struct button *b = lv_event_get_user_data(e);

	if (!control_takes())
		return;
	switch (b - buttons) {
	case QUIET:
		if (b->look == ON)
			want(b, DC_QUIET_SET_OFF);
		else
			control_go(&control_quiet);
		break;
	case SAVER:
		if (b->look == DIM)
			notice_show("@control.charging");
		else
			want(b, b->look != ON);
		break;
	case FIND:
		if (b->look == DIM)
			notice_show(no_ring());
		else
			want(b, b->look != ON);
		break;
	case VIBRATION:
		want(b, b->look != ON);
		break;
	case LIGHT:
		control_go(&control_light);
		break;
	case BRIGHTNESS:
		control_go(&control_brightness);
		break;
	case SETTINGS:
		control_launch("preferences");
		break;
	default:
		break;
	}
}

/* ---------------------------------------------------------------- the page */

static void changed(const struct dc_topic *topic, const void *payload, void *user)
{
	(void)topic;
	(void)payload;
	(void)user;
	refresh();
}

/* For good: what is published while the center is closed is right when it opens */
static void follow(void)
{
	static const struct dc_topic *const topics[] = {
		&dc_quiet_now,	    &dc_settings_haptics, &dc_power_saver,
		&dc_phone_features, &dc_power_battery,	  &dc_settings_locale,
	};
	static bool follows;

	for (size_t i = 0; !follows && i < DC_ARRAY_SIZE(topics); i++) {
		if (!dc_subscribe(topics[i], gui_dc_exec(), changed, NULL))
			LOG_WRN("control: cannot follow %s", topics[i]->name);
	}
	follows = true;
}

/* To be built again */
static void gone(lv_event_t *e)
{
	(void)e;
	gui_motion_stop(&breath);
	view = NULL;
}

static int built(lv_obj_t *root)
{
	view = NULL;
	icon = lv_obj_find_by_name(root, "quiet_icon");
	small_icon = lv_obj_find_by_name(root, "quiet_small");
	when = lv_obj_find_by_name(root, "quiet_when");
	cell = lv_obj_find_by_name(root, "cell");
	level = lv_obj_find_by_name(root, "level");
	if (!icon || !small_icon || !when || !cell || !level ||
	    !lv_obj_add_event_cb(root, gone, LV_EVENT_DELETE, NULL))
		return -1;
	for (int i = 0; i < BUTTONS; i++) {
		struct button *b = &buttons[i];

		b->obj = lv_obj_find_by_name(root, b->id);
		if (!b->obj || !lv_obj_add_event_cb(b->obj, tapped, LV_EVENT_CLICKED, b))
			return -1;
		if (!b->call)
			b->wanted = -1;
		b->look = UNKNOWN;
	}
	view = root;
	follow();
	refresh();
	return 0;
}

static int show(void)
{
	visible = view != NULL;
	refresh();
	return visible ? 0 : -1;
}

static void hide(void)
{
	visible = false;
	if (silence)
		lv_timer_delete(silence);
	silence = NULL;
}

const struct control_page control_home = {
	.name = "control",
	.xml = "S:system/control/home.xml",
	.built = built,
	.show = show,
	.hide = hide,
};
