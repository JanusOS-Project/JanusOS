// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The panels that somebody outside the watch brings up: a phone that wants to be paired with, or a
 * web page or an app that wants to use the watch, all in the same words; and a phone that looks for
 * the watch. What is wanted follows from two topics and from what the user has already answered.
 * Everything else here moves the one panel there can be towards that: light the screen, wait for it
 * and for the modal slot, stage the page, build it, and take it away.
 */

#include "phone.h"

#include "battery.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/system.h"
#include "gui/crown.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "gui/text.h"
#include "notice.h"
#include "osal/log.h"
#include "osal/time.h"
#include "wm/display.h"
#include "wm/launcher.h"
#include "wm/layer.h"

#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long a command may take to reply */
#define REPLY_MS 2000
/* A wave and a pulse of the motor, this often while the watch is looked for */
#define WAVE_MS 1400
/* How far a wave has gone when it is not seen any more, in percent of where it began */
#define WAVE_GROWS 90
/* The ring of the time left for an answer: how wide, whole with this many seconds, and in another
 * colour with so few */
#define LEFT_WIDTH 5
#define LEFT_WHOLE 30
#define LEFT_FEW   10
/* What the ring's round ends add to it, in degrees: less by that, a whole one still has its gap */
#define LEFT_ENDS  14
#define LEFT_TRACK lv_color_hex(0x2c2c2e)
#define LEFT_COLOR lv_color_hex(0xd1d1d6)
#define LEFT_LOW   lv_color_hex(0xff9f0a)

enum panel {
	NONE,
	PAIR,
	LOCATE,
};

static const struct {
	const char *name, *xml;
} pages[] = {
	[PAIR] = { "pairing", "S:system/pairing.xml" },
	[LOCATE] = { "locate", "S:system/locate.xml" },
};

/* The panel being prepared or shown, its view once it is shown */
static enum panel panel;
static lv_obj_t *view;
/* The topics as they were last seen */
static struct dc_phone_pairing pairing;
static struct dc_phone_locate locate;
/* The user has answered or closed what these ask for, or it cannot be shown */
static bool answered, found;
static dc_call_t request;
/* The wave of the locate panel, its first width, and what starts the next one */
static struct gui_motion wave;
static int32_t wave_from;
static lv_timer_t *waves;
/* The ring of the time left on the pairing panel, and what counts it down */
static lv_obj_t *left_ring;
static lv_timer_t *left_timer;

static bool interactive(void)
{
	struct dc_system_screen screen;

	return dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
	       screen.state == DC_SCREEN_ON;
}

static bool occupied(void)
{
	const struct layer *top = layer_top();

	return !top || top->keep_visible || layer_modal() || launcher_animating() ||
	       gui_frame_busy() || gui_pressed();
}

/* The panel there should be. A pairing is before a search, which goes on after it */
static enum panel wanted(void)
{
	bool asks = pairing.state == DC_PAIRING_ASKING || pairing.state == DC_PAIRING_WAITING;

	if ((asks && !answered) || (pairing.state == DC_PAIRING_DONE && panel == PAIR && view))
		return PAIR;
	return locate.on && !found ? LOCATE : NONE;
}

static bool input(const struct layer *layer, const struct wm_input *ev);
static void close_panel(void);

/* Lit for as long as it is asked for: the link and the companion each end it by themselves */
static const struct layer layer = {
	.name = "phone", .input = input, .keep_visible = true, .dark = close_panel
};

static void close_panel(void)
{
	if (panel == NONE)
		return;
	if (request)
		dc_call_cancel(request);
	request = NULL;
	if (waves)
		lv_timer_delete(waves);
	waves = NULL;
	if (left_timer)
		lv_timer_delete(left_timer);
	left_timer = NULL;
	left_ring = NULL;
	gui_motion_stop(&wave);
	gui_cancel(&view);
	gui_preload_release(&view);
	layer_remove(&layer);
	if (view) {
		/* The time to blank starts when there is nothing more to see here */
		wm_display_used();
		lv_obj_delete(view);
		LOG_INF("phone panel %s closed", pages[panel].name);
	}
	view = NULL;
	gui_component_release(pages[panel].name);
	panel = NONE;
}

/* Nobody waits for the reply: an answer that comes too late has nothing to answer any more, and
 * the topic says so */
static void send(const struct dc_topic *command, const void *args, size_t size)
{
	int rc = dc_call(command, args, size, NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);

	if (rc != DC_OK)
		LOG_WRN("phone panel: %s not sent: %d", command->name, rc);
}

static void refuse(void)
{
	static const struct dc_phone_pair_reply no = { .accept = 0 };

	answered = true;
	send(&dc_phone_pair_reply, &no, sizeof(no));
}

static void stop_searching(void)
{
	found = true;
	send(&dc_phone_locate_stop, NULL, 0);
}

/* The button for it, or a press of the crown. After the user's yes the phone has the last word */
static void dismiss(void)
{
	if (panel == LOCATE) {
		stop_searching();
	} else if (pairing.state == DC_PAIRING_ASKING) {
		refuse();
	} else if (pairing.state == DC_PAIRING_WAITING) {
		return;
	}
	close_panel();
}

static bool input(const struct layer *l, const struct wm_input *ev)
{
	(void)l;
	if (ev->kind == WM_INPUT_CROWN_PRESS) {
		dismiss();
		return true;
	}
	if (ev->kind == WM_INPUT_CROWN_TURN)
		return gui_crown_turn(view, ev->steps, ev->phases);
	return false;
}

static void dismiss_clicked(lv_event_t *event)
{
	(void)event;
	dismiss();
}

static void replied(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	request = NULL;
	/* The question may have gone just before the answer. The topic ends the panel then */
	if (status != DC_OK)
		LOG_WRN("phone panel: the answer was not taken: %d", status);
}

static void allow_clicked(lv_event_t *event)
{
	static const struct dc_phone_pair_reply yes = { .accept = 1 };
	int rc;

	(void)event;
	if (request || pairing.state != DC_PAIRING_ASKING)
		return;
	rc = dc_call(&dc_phone_pair_reply, &yes, sizeof(yes), gui_dc_exec(), replied, NULL,
		     REPLY_MS, &request);
	if (rc != DC_OK)
		replied(rc, NULL, NULL);
}

/* The label named name, or NULL if the page has another idea of it */
static lv_obj_t *label(const char *name)
{
	lv_obj_t *obj = lv_obj_find_by_name(view, name);

	return obj && lv_obj_has_class(obj, &lv_label_class) ? obj : NULL;
}

static void alert(void)
{
	struct dc_haptics_play play = { .pattern = "alert", .at_ms = osal_time_ms() };

	/* Nobody waits for the reply: without a motor there is the screen */
	(void)dc_call(&dc_haptics_play, &play, sizeof(play), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);
}

/*
 * The seconds left for an answer, in the ring and as much of it; then again as they change. At 0
 * the link takes it for a no, and the topic says so
 */
static void count_left(lv_timer_t *timer)
{
	int32_t ms = (int32_t)(pairing.until_ms - osal_time_ms());
	int32_t s = ms > 0 ? LV_MIN((ms + 999) / 1000, 99) : 0;
	int32_t angle = LV_MIN(s, LEFT_WHOLE) * 360 / LEFT_WHOLE - LEFT_ENDS;
	bool few = s <= LEFT_FEW;
	lv_obj_t *seconds = label("seconds");
	char digits[sizeof("99")];

	snprintf(digits, sizeof(digits), "%u", (unsigned)s % 100);
	(void)gui_text_set(seconds, digits);
	lv_obj_set_style_text_color(seconds, few ? LEFT_LOW : lv_color_white(), 0);
	lv_obj_set_style_arc_color(left_ring, few ? LEFT_LOW : LEFT_COLOR, LV_PART_INDICATOR);
	lv_obj_set_style_arc_opa(left_ring, s ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_INDICATOR);
	lv_arc_set_angles(left_ring, 0, LV_MAX(angle, 1));
	lv_timer_set_period(timer, s ? (uint32_t)(ms - (s - 1) * 1000) : 1000);
}

/* What the pairing panel says where the question is */
static int show_pairing(void)
{
	lv_obj_t *ask = lv_obj_find_by_name(view, "ask"), *done = lv_obj_find_by_name(view, "done"),
		 *yes = lv_obj_find_by_name(view, "allow"),
		 *no = lv_obj_find_by_name(view, "refuse"),
		 *left = lv_obj_find_by_name(view, "left"), *number = label("number"),
		 *action = label("action");
	bool asking = pairing.state == DC_PAIRING_ASKING;
	char digits[sizeof("000 000")];

	if (!ask || !done || !yes || !no || !left || !number || !action)
		return -1;
	snprintf(digits, sizeof(digits), "%03u %03u", (unsigned)(pairing.number / 1000 % 1000),
		 (unsigned)(pairing.number % 1000));
	lv_obj_set_hidden(ask, pairing.state == DC_PAIRING_DONE);
	lv_obj_set_hidden(done, pairing.state != DC_PAIRING_DONE);
	/* While a phone is still to say yes everything stays in its place, and there is nothing to
	 * tap and no time to see: allow_clicked() and dismiss() take none then */
	lv_obj_set_hidden(left, !asking);
	lv_obj_set_hidden(no, !asking);
	lv_obj_set_style_bg_opa(yes, asking ? LV_OPA_COVER : LV_OPA_50, 0);
	if (asking)
		count_left(left_timer);
	if (gui_text_set(number, digits) ||
	    gui_text_bind(action, asking ? "@phone.allow" : "@phone.connecting"))
		return -1;
	return 0;
}

/* One frame of a wave: it grows out of the symbol and fades */
static void wave_step(void *owner, int32_t value, bool final)
{
	int32_t size = wave_from + wave_from * WAVE_GROWS * value / 100000;

	(void) final;
	lv_obj_set_size(owner, size, size);
	lv_obj_set_style_opa(owner, (lv_opa_t)(LV_OPA_50 - LV_OPA_50 * value / 1000), 0);
}

static void next_wave(lv_timer_t *timer)
{
	lv_obj_t *ring = lv_timer_get_user_data(timer);

	alert();
	gui_motion_set(&wave, 0, 0);
	gui_motion_to(&wave, 1000, WAVE_MS - 200, wave_step, ring);
}

/* The ring in the place that the page has for it, around the page's own digits */
static int build_left(void)
{
	lv_obj_t *place = lv_obj_find_by_name(view, "left");

	if (!place || !label("seconds"))
		return -1;
	left_ring = lv_arc_create(place);
	left_timer = lv_timer_create(count_left, 1000, NULL);
	if (!left_ring || !left_timer)
		return -1;
	lv_obj_remove_style_all(left_ring);
	lv_obj_set_clickable(left_ring, false);
	lv_obj_set_size(left_ring, lv_pct(100), lv_pct(100));
	lv_obj_move_to_index(left_ring, 0);
	lv_arc_set_rotation(left_ring, 270);
	lv_arc_set_bg_angles(left_ring, 0, 360);
	lv_obj_set_style_arc_width(left_ring, LEFT_WIDTH, LV_PART_MAIN);
	lv_obj_set_style_arc_color(left_ring, LEFT_TRACK, LV_PART_MAIN);
	lv_obj_set_style_arc_width(left_ring, LEFT_WIDTH, LV_PART_INDICATOR);
	lv_obj_set_style_arc_rounded(left_ring, true, LV_PART_INDICATOR);
	return 0;
}

static int build_pairing(void)
{
	lv_obj_t *yes = lv_obj_find_by_name(view, "allow"),
		 *no = lv_obj_find_by_name(view, "refuse");

	if (!yes || !no || build_left() || show_pairing() ||
	    !lv_obj_add_event_cb(yes, allow_clicked, LV_EVENT_CLICKED, NULL) ||
	    !lv_obj_add_event_cb(no, dismiss_clicked, LV_EVENT_CLICKED, NULL))
		return -1;
	alert();
	return 0;
}

static int build_locate(void)
{
	lv_obj_t *ring = lv_obj_find_by_name(view, "wave"),
		 *stop = lv_obj_find_by_name(view, "found");

	if (!ring || !stop || !lv_obj_add_event_cb(stop, dismiss_clicked, LV_EVENT_CLICKED, NULL))
		return -1;
	lv_obj_update_layout(ring);
	wave_from = lv_obj_get_width(ring);
	waves = lv_timer_create(next_wave, WAVE_MS, ring);
	if (!waves)
		return -1;
	next_wave(waves);
	return 0;
}

static int present(void)
{
	if (layer_push_modal(&layer))
		return -1;
	view = gui_component_take(lv_layer_top(), pages[panel].name, pages[panel].xml);
	if (!view || (panel == PAIR ? build_pairing() : build_locate()))
		return -1;
	LOG_INF("phone panel %s", pages[panel].name);
	return 0;
}

/* A step of the GUI's while the page is staged; then the panel is shown, once there is room */
static void prepare(void *unused)
{
	int rc;

	(void)unused;
	if (!interactive() || power_preparing()) {
		/* phone_panel_poll() starts again */
		close_panel();
		return;
	}
	rc = gui_preload(&view, pages[panel].xml);
	if (rc == GUI_READY)
		rc = gui_component_prepare(pages[panel].name, pages[panel].xml);
	if (rc == 1 && !occupied()) {
		if (!present())
			return;
	} else if (rc >= 0 && !gui_schedule(prepare, &view, true)) {
		return;
	}
	/* A bad override must not cause an attempt on every frame. A number nobody can compare is
	 * refused, and the phone told that there is nothing to look for */
	LOG_WRN("phone panel %s unavailable", pages[panel].name);
	if (panel == PAIR)
		refuse();
	else
		stop_searching();
	close_panel();
}

static void update(void)
{
	enum panel want = wanted();

	if (panel != want)
		close_panel();
	if (want == NONE || panel == want)
		return;
	if (!interactive()) {
		/* "system/screen" brings the next update */
		wm_display_light();
		return;
	}
	if (power_preparing())
		return;
	battery_close();
	panel = want;
	if (gui_schedule(prepare, &view, true))
		close_panel();
}

void phone_panel_poll(void)
{
	if (panel == NONE && wanted() != NONE && !occupied())
		update();
}

bool phone_panel_active(void)
{
	return panel != NONE;
}

void phone_panel_yield(void)
{
	close_panel();
}

static void pairing_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_phone_pairing *now = payload;
	bool shown = panel == PAIR && view, allowed = pairing.state == DC_PAIRING_WAITING;

	(void)topic;
	(void)user;
	/* Another question than the one that was answered */
	if (now->state == DC_PAIRING_ASKING &&
	    (pairing.state != DC_PAIRING_ASKING || now->number != pairing.number))
		answered = false;
	pairing = *now;
	/* A yes that came to nothing. A no, one by silence too, needs no word */
	if (pairing.state == DC_PAIRING_FAILED && shown && allowed)
		notice_show("@phone.pair_failed");
	if (shown && wanted() == PAIR && show_pairing())
		dismiss();
	update();
}

static void locate_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_phone_locate *now = payload;

	(void)topic;
	(void)user;
	/* The phone asks again */
	if (now->on && (!locate.on || now->until_ms != locate.until_ms))
		found = false;
	locate = *now;
	update();
}

static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	(void)topic;
	(void)payload;
	(void)user;
	update();
}

void phone_panel_start(void)
{
	dc_exec_t exec = gui_dc_exec();

	if (!dc_subscribe(&dc_phone_pairing, exec, pairing_changed, NULL) ||
	    !dc_subscribe(&dc_phone_locate, exec, locate_changed, NULL) ||
	    !dc_subscribe(&dc_system_screen, exec, screen_changed, NULL))
		LOG_WRN("phone panels unavailable");
}
