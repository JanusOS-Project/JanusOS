// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Breathe, a system surface (docs/architecture/breathing.md): a session of slow breaths. It is one
 * page with three parts, before, during and after a session, and breathe/session says which of them
 * is there and what it shows. Where a session is, gui/breath.h works out from its start: the
 * element Breath for the flower, and this file for the words, for the minutes left and for the
 * rhythm, which goes to the haptics service as a whole.
 *
 * The topic is brought up to date by one timer at a time, for the next change there is, and only
 * while the screen is on. In the dark the haptics service has everything it needs but the long
 * pulse at the end, which is another score: it is sent while the last breath goes out.
 */

#include "breathe.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/system.h"
#include "gui/breath.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "osal/time.h"
#include "osal/timer.h"
#include "runtime/app.h"
#include "wm/display.h"

#include <stdlib.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

#define MOST_MINUTES 5
/* How long the button that ends a session stays after the last touch */
#define OFFER_MS  3000
#define BREATH_MS (60000 / BREATHS_A_MINUTE)
/* A session given up before this is none: there is nothing to tell of it */
#define LEAST_MS (BREATH_MS * 9 / 10)
/* A tap of the rhythm: longer than the detent of the crown, which is only just felt */
#define TAP_MS 30
/* The pulse at the end, as long as an alert's */
#define END_MS 300

enum state {
	READY,
	RUNNING,
	DONE,
};

/* What a finished session is told by: its minutes, its seconds, or both */
enum sum {
	SUM_MINUTES,
	SUM_SECONDS,
	SUM_BOTH,
};

struct session {
	/* When it began, by osal_time_ms(), and how many minutes it has, 0 while none runs */
	uint32_t start;
	uint8_t length;
	/* What the wearer has chosen for the next one, 1 to MOST_MINUTES */
	uint8_t minutes;
	/* An enum state */
	uint8_t state;
	/* Which of the page's two flowers there is: the one before a session, 0, or after it, 1.
	 * The session runs with the one it was started from */
	uint8_t flower;
	/* An enum breath_phase, for the word */
	uint8_t phase;
	/* The minutes it still has, those begun as whole ones */
	uint8_t left;
	/* The button that ends it is there */
	uint8_t offer;
	/* Of the last one: an enum sum, and how long it was, and its breaths */
	uint8_t sum;
	uint8_t done_minutes, done_seconds;
	uint8_t breaths;
};

static const struct dc_field session_fields[] = {
	DC_FIELD(struct session, start, DC_U32),
	DC_FIELD(struct session, length, DC_U8),
	DC_FIELD(struct session, minutes, DC_U8),
	DC_FIELD(struct session, state, DC_U8),
	DC_FIELD(struct session, flower, DC_U8),
	DC_FIELD(struct session, phase, DC_U8),
	DC_FIELD(struct session, left, DC_U8),
	DC_FIELD(struct session, offer, DC_U8),
	DC_FIELD(struct session, sum, DC_U8),
	DC_FIELD(struct session, done_minutes, DC_U8),
	DC_FIELD(struct session, done_seconds, DC_U8),
	DC_FIELD(struct session, breaths, DC_U8),
};

DC_STATE_DEFINE(breathe_session, "breathe/session", struct session, session_fields);
RTM_APP_EVENTS_DEFINE(breathe_ui, "breathe");

/* The minutes are kept until a restart */
static struct session now = { .minutes = 1 };
static dc_sub_t events, screen_sub;
/* Runs at the next change of what the topic says, while the screen is on */
static lv_timer_t *change;
/* When the button that ends the session goes away again, by osal_time_ms() */
static uint32_t offer_ends;
/* Runs once, as the last breath goes out */
static osal_timer_t last_breath;
/* The long pulse, which that sends */
static struct dc_haptics_score end;

/* When the taps of breathing in begin, in ms, 1000 * (1.1^i - 1): 0.1 s apart at first, and each
 * gap a tenth longer than the one before it */
static const uint16_t taps[] = { 0,    100,  210,  331,	 464,  611,  772,  949, 1144,
				 1358, 1594, 1853, 2138, 2452, 2797, 3177, 3595 };

_Static_assert(DC_ARRAY_SIZE(taps) <= DC_HAPTICS_PULSES, "too many taps for a score");
#ifdef CONFIG_JANUS_HAPTICS_ALERT_MS
_Static_assert(END_MS <= CONFIG_JANUS_HAPTICS_ALERT_MS, "the haptics service refuses it");
#endif

static void publish(void)
{
	dc_publish(&breathe_session, &now, sizeof(now));
}

/* Nobody waits for the reply: without a motor there is the flower */
static void send(const struct dc_haptics_score *score)
{
	int rc = dc_call(&dc_haptics_score, score, sizeof(*score), NULL, NULL, NULL, DC_NO_TIMEOUT,
			 NULL);

	if (rc != DC_OK)
		LOG_WRN("breathe: %s not sent: %d", dc_haptics_score.name, rc);
}

/* On the timers' thread, above the GUI's: it has run or never will once the GUI has deleted the
 * timer, so that what the GUI sends after that is the last word */
static void last_out(void *arg)
{
	(void)arg;
	send(&end);
}

static void play(void)
{
	uint32_t breaths = now.length * BREATHS_A_MINUTE;
	struct dc_haptics_score score = {
		.start_ms = now.start + BREATH_LEAD_MS,
		/* Rounded down, which over all breaths is 15 ms */
		.round_ms = BREATH_MS,
		.rounds = (uint8_t)breaths,
		.count = DC_ARRAY_SIZE(taps),
	};

	for (unsigned i = 0; i < DC_ARRAY_SIZE(taps); i++) {
		score.pulse[i].at_ms = taps[i];
		score.pulse[i].on_ms = TAP_MS;
	}
	send(&score);
	end = (struct dc_haptics_score){
		.start_ms = now.start + breath_begins(breaths),
		.round_ms = DC_HAPTICS_ROUND_LEAST_MS,
		.rounds = 1,
		.count = 1,
		.pulse = { { .on_ms = END_MS } },
	};
	last_breath =
		osal_timer_create(last_out, NULL, breath_begins(breaths - 1) + BREATH_IN_MS, false);
	if (osal_timer_start(last_breath) != OSAL_OK)
		LOG_WRN("breathe: no pulse at the end");
}

/* Take the running session away. The rhythm of one that is given up ends with it; that of one that
 * is over has had its last pulse, or is in the middle of it */
static void stop(bool given_up)
{
	static const struct dc_haptics_score none;

	osal_timer_delete(last_breath);
	last_breath = NULL;
	if (given_up)
		send(&none);
	if (change)
		lv_timer_delete(change);
	change = NULL;
	wm_display_watch(false);
	now.length = now.phase = now.left = now.offer = 0;
}

static void ready(void)
{
	now.state = READY;
	now.flower = 0;
}

/* The session is over, or was given up so many ms after its start */
static void finish(uint32_t gone_ms)
{
	uint32_t most = now.length * 60000u, seconds;
	uint32_t done = gone_ms > BREATH_LEAD_MS ? gone_ms - BREATH_LEAD_MS : 0;

	stop(done < most);
	done = LV_MIN(done, most);
	if (done < LEAST_MS) {
		ready();
	} else {
		seconds = (done + 500) / 1000;
		now.state = DONE;
		now.flower = 1;
		now.done_minutes = (uint8_t)(seconds / 60);
		now.done_seconds = (uint8_t)(seconds % 60);
		now.sum = !now.done_seconds ? SUM_MINUTES :
			  now.done_minutes  ? SUM_BOTH :
					      SUM_SECONDS;
		now.breaths = (uint8_t)((done * BREATHS_A_MINUTE + 30000) / 60000);
	}
	LOG_INF("breathe: over after %u ms", (unsigned)done);
	publish();
}

/* Bring the topic to where the session is, and wait for the next change of it */
static void look(void)
{
	uint32_t at = osal_time_ms(), gone = at - now.start;
	uint32_t all = breath_begins(now.length * BREATHS_A_MINUTE), wait;
	struct breath b;

	if (now.state != RUNNING)
		return;
	breath_at(&b, gone, now.length);
	if (b.phase == BREATH_OVER) {
		finish(gone);
		return;
	}
	/* The minutes left change with a breath, as there are whole ones in each */
	wait = b.left_ms;
	if (now.offer && (int32_t)(offer_ends - at) <= 0)
		now.offer = 0;
	if (now.offer)
		wait = LV_MIN(wait, offer_ends - at);
	now.phase = b.phase;
	/* Becoming still is before the first minute */
	now.left = (uint8_t)LV_MIN((all - gone + 59999) / 60000, now.length);
	publish();
	if (!change)
		return;
	/* The GUI's clock may be a fraction of a ms ahead */
	lv_timer_set_period(change, wait + 1);
	lv_timer_reset(change);
	lv_timer_resume(change);
}

static void on_change(lv_timer_t *timer)
{
	(void)timer;
	look();
}

static void start(void)
{
	now.start = osal_time_ms();
	now.length = now.minutes;
	now.state = RUNNING;
	now.offer = 0;
	play();
	wm_display_watch(true);
	change = lv_timer_create(on_change, BREATH_LEAD_MS, NULL);
	if (!change)
		LOG_WRN("breathe: no memory for the words");
	LOG_INF("breathe: %u min", (unsigned)now.length);
	look();
}

static void on_event(const struct dc_topic *topic, const void *data, void *user)
{
	const struct rtm_event *event = data;
	bool running = now.state == RUNNING;

	(void)topic;
	(void)user;
	if (!strcmp(event->callback, "minutes")) {
		int minutes = atoi(event->user_data);

		if (running || minutes < 1 || minutes > MOST_MINUTES)
			return;
		now.minutes = (uint8_t)minutes;
		publish();
	} else if (!strcmp(event->callback, "start")) {
		if (!running)
			start();
	} else if (!strcmp(event->callback, "offer")) {
		if (!running)
			return;
		now.offer = 1;
		offer_ends = osal_time_ms() + OFFER_MS;
		look();
	} else if (!strcmp(event->callback, "end")) {
		if (running)
			finish(osal_time_ms() - now.start);
	} else if (!strcmp(event->callback, "ready")) {
		if (running)
			return;
		ready();
		publish();
	}
}

/* Dark, nobody sees the words, and no timer of theirs wakes the watch */
static void on_screen(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_system_screen *screen = data;

	(void)topic;
	(void)user;
	if (screen->state == DC_SCREEN_ON) {
		look();
	} else {
		now.offer = 0;
		if (change)
			lv_timer_pause(change);
	}
}

static int enter(void)
{
	events = dc_subscribe(&breathe_ui, gui_dc_exec(), on_event, NULL);
	screen_sub = dc_subscribe(&dc_system_screen, gui_dc_exec(), on_screen, NULL);
	if (!events || !screen_sub) {
		LOG_ERR("breathe: no memory for %s", breathe_ui.name);
		dc_unsubscribe(events);
		dc_unsubscribe(screen_sub);
		events = screen_sub = NULL;
		return -1;
	}
	ready();
	publish();
	return 0;
}

static void leave(void)
{
	dc_unsubscribe(events);
	dc_unsubscribe(screen_sub);
	events = screen_sub = NULL;
	if (now.state == RUNNING) {
		stop(osal_time_ms() - now.start < breath_begins(now.length * BREATHS_A_MINUTE));
		LOG_INF("breathe: left");
	}
	ready();
	publish();
}

static const struct apps_system controller = {
	.enter = enter,
	.leave = leave,
};

static const struct dc_topic *const topics[] = { &breathe_session };

static const struct apps_page pages[] = {
	{ "root", "S:system/breathe/root.xml" },
};

/* A launcher destination only, never a place of the root's strip */
const struct apps_desc breathe_desc = {
	.name = "breathe",
	.pages = pages,
	.npages = DC_ARRAY_SIZE(pages),
	.topics = topics,
	.ntopics = DC_ARRAY_SIZE(topics),
	.events = &breathe_ui,
	.home = "root",
	.icon = "flower",
	.title = "@breathe.title",
	.flags = APP_NO_ROOT,
	.system = &controller,
};
