// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The controller of Now Playing (docs/architecture/now-playing.md). The page shows the texts of
 * phone/music by itself. What it needs besides is music/player: the position now, and what the user
 * has asked for and the phone has not confirmed yet. It is the phone's word with that on top,
 * worked out anew at each change of either, at each whole second while a track plays, and never
 * while nobody can see it.
 */
#include "music.h"

#include "../overlay/notice.h"
#include "cover.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "osal/osal.h"
#include "position.h"
#include "runtime/app.h"

#include <stdlib.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* The whole of the bar, and the size of the cover of a track that is paused, in percent */
#define BAR    1000
#define PAUSED 84
/* One volume goes to the phone no sooner after another, and the crown rests after so long */
#define VOLUME_GAP_MS  100
#define VOLUME_REST_MS 1000
/* A phone that has played or paused says so within this, or its word counts */
#define SETTLE_MS 2000

struct player {
	/* 1 for a pause button */
	int32_t playing;
	/* The size of the cover in percent */
	int32_t size;
	/* How much of the track has passed, of BAR */
	int32_t bar;
	/* The volume, and whether the crown turns it */
	int32_t volume, turning;
	/* What has passed and what is left. The second is empty without an end */
	char passed[12], left[12];
};

static const struct dc_field player_fields[] = {
	DC_FIELD(struct player, playing, DC_S32), DC_FIELD(struct player, size, DC_S32),
	DC_FIELD(struct player, bar, DC_S32),	  DC_FIELD(struct player, volume, DC_S32),
	DC_FIELD(struct player, turning, DC_S32), DC_FIELD(struct player, passed, DC_STR),
	DC_FIELD(struct player, left, DC_STR),
};

DC_STATE_DEFINE(music_player, "music/player", struct player, player_fields);
RTM_APP_EVENTS_DEFINE(music_ui, "music");

static dc_sub_t s_events, s_phone, s_screen;
static bool s_entered, s_lit;
/* The phone's word, and what is shown */
static struct dc_phone_music s_music;
static struct player s_player;
/* The second that is shown, while the track plays */
static uint32_t s_second;

/* Play or pause, as the user has it and the phone does not say yet: since when, and where in the
 * track that was */
static struct {
	bool open, playing;
	uint32_t at_ms, position_ms;
	/* The time the phone has to say so, once it has answered */
	lv_timer_t *settle;
} s_wish;

static struct {
	uint8_t value;
	/* What the phone was asked for last, and when; whether a later one waits for its turn */
	uint8_t told;
	uint32_t told_ms;
	lv_timer_t *next;
	/* While the crown turns, and until it has rested */
	lv_timer_t *rest;
} s_volume;

/* To the next whole second */
static lv_timer_t *s_tick;
/* The last call of each kind that waits for the phone: play or pause, next, previous */
static dc_call_t s_calls[DC_MUSIC_VOLUME];

/* ---------------------------------------------------------------- timers, one shot each */

static void stop(lv_timer_t **timer)
{
	if (*timer != NULL)
		lv_timer_delete(*timer);
	*timer = NULL;
}

static void start(lv_timer_t **timer, lv_timer_cb_t cb, uint32_t ms)
{
	stop(timer);
	*timer = lv_timer_create(cb, ms, NULL);
	if (*timer != NULL)
		lv_timer_set_repeat_count(*timer, 1);
}

/* ---------------------------------------------------------------- what is shown */

static void ticked(lv_timer_t *timer);

/* The phone's word with the user's on top: where the button was pressed, the track stands or goes
 * on */
static struct dc_phone_music music_as_shown(void)
{
	struct dc_phone_music m = s_music;

	if (!s_wish.open || m.playing == s_wish.playing)
		return m;
	m.position_ms = s_wish.position_ms;
	m.at_ms = s_wish.at_ms;
	m.playing = s_wish.playing;
	return m;
}

static void show(const struct dc_phone_music *m, uint32_t now)
{
	uint32_t second = position_at(m, now) / 1000, all = m->duration_ms / 1000;
	struct player p = { .playing = m->playing, .size = m->playing ? 100 : PAUSED };

	/* The phone's word comes a little later one time than another. A clock does not go back by
	 * a second for that */
	if (m->playing && s_player.playing && second + 1 == s_second)
		second = s_second;
	s_second = second;
	position_text(p.passed, sizeof(p.passed), second);
	if (m->duration_ms != 0) {
		uint32_t left = all > second ? all - second : 0;

		p.left[0] = '-';
		position_text(p.left + 1, sizeof(p.left) - 1, left);
		p.bar = all != 0 ? (int32_t)((uint64_t)(all - left) * BAR / all) : BAR;
	}
	p.turning = s_volume.rest != NULL;
	p.volume = p.turning ? s_volume.value : m->volume;
	if (memcmp(&p, &s_player, sizeof(p))) {
		s_player = p;
		dc_publish(&music_player, &p, sizeof(p));
	}
}

static void update(void)
{
	const struct dc_phone_music m = music_as_shown();
	uint32_t now = osal_time_ms(), next;

	stop(&s_tick);
	if (!s_entered || !s_lit)
		return;
	show(&m, now);
	next = position_next(&m, now);
	if (next != 0)
		start(&s_tick, ticked, next);
}

static void ticked(lv_timer_t *timer)
{
	(void)timer;
	s_tick = NULL;
	update();
}

/* ---------------------------------------------------------------- the phone */

static void send(uint8_t action, uint8_t value, dc_done_fn done, dc_call_t *call)
{
	const struct dc_phone_music_ctl ctl = { .action = action, .value = value };
	int rc = dc_call(&dc_phone_music_ctl, &ctl, sizeof(ctl), done ? gui_dc_exec() : NULL, done,
			 call, DC_NO_TIMEOUT, call);

	if (rc != DC_OK && done)
		done(rc, NULL, call);
}

static void forget_wish(void)
{
	stop(&s_wish.settle);
	s_wish.open = false;
}

static void settled(lv_timer_t *timer)
{
	(void)timer;
	s_wish.settle = NULL;
	s_wish.open = false;
	update();
}

static void on_done(int status, const void *result, void *user)
{
	dc_call_t *call = user;

	(void)result;
	*call = NULL;
	if (call == &s_calls[DC_MUSIC_PLAY]) {
		if (status != DC_OK)
			forget_wish();
		else if (s_wish.open)
			start(&s_wish.settle, settled, SETTLE_MS);
		update();
	}
	if (status != DC_OK) {
		LOG_WRN("music: the phone does not do it: %d", status);
		(void)notice_show("@music.failed");
	}
}

/* Of each kind only the last call is waited for. The phone does what the ones before it say too */
static void ask(uint8_t action, unsigned int kind)
{
	if (s_calls[kind] != NULL)
		dc_call_cancel(s_calls[kind]);
	s_calls[kind] = NULL;
	send(action, 0, on_done, &s_calls[kind]);
}

static void toggle(void)
{
	const struct dc_phone_music m = music_as_shown();
	bool playing = !m.playing;

	stop(&s_wish.settle);
	s_wish.at_ms = osal_time_ms();
	s_wish.position_ms = position_at(&m, s_wish.at_ms);
	s_wish.playing = playing;
	s_wish.open = true;
	update();
	ask(playing ? DC_MUSIC_PLAY : DC_MUSIC_PAUSE, DC_MUSIC_PLAY);
}

/* ---------------------------------------------------------------- the volume */

static void tell_volume(void)
{
	stop(&s_volume.next);
	if (s_volume.value == s_volume.told)
		return;
	s_volume.told = s_volume.value;
	s_volume.told_ms = osal_time_ms();
	send(DC_MUSIC_VOLUME, s_volume.value, NULL, NULL);
}

static void next_volume(lv_timer_t *timer)
{
	(void)timer;
	s_volume.next = NULL;
	tell_volume();
}

/* From here on the bar is gone and the volume is what the phone says */
static void rested(lv_timer_t *timer)
{
	(void)timer;
	s_volume.rest = NULL;
	update();
}

static void turned(int volume)
{
	uint32_t gone = osal_time_ms() - s_volume.told_ms;

	if (!s_music.can_volume)
		return;
	s_volume.value = (uint8_t)LV_CLAMP(0, volume, 100);
	/* The first of a turn is told even if it was the last one's end: the phone may have
	 * another by now */
	if (s_volume.rest == NULL)
		s_volume.told = UINT8_MAX;
	/* The end of a turn that the dark has cut off */
	if (!s_lit) {
		tell_volume();
		return;
	}
	start(&s_volume.rest, rested, VOLUME_REST_MS);
	update();
	if (gone >= VOLUME_GAP_MS)
		tell_volume();
	else if (s_volume.next == NULL)
		start(&s_volume.next, next_volume, VOLUME_GAP_MS - gone);
}

/* The crown is let go of as the page goes away: the phone gets the last volume */
static void end_turn(void)
{
	if (s_volume.next != NULL)
		tell_volume();
	stop(&s_volume.rest);
}

/* ---------------------------------------------------------------- events */

static void on_event(const struct dc_topic *topic, const void *data, void *user)
{
	const struct rtm_event *event = data;

	(void)topic;
	(void)user;
	if (s_music.state != DC_MUSIC_TRACK)
		return;
	if (!strcmp(event->callback, "toggle"))
		toggle();
	else if (!strcmp(event->callback, "next") && s_music.can_next)
		ask(DC_MUSIC_NEXT, DC_MUSIC_NEXT);
	else if (!strcmp(event->callback, "previous") && s_music.can_prev)
		ask(DC_MUSIC_PREV, DC_MUSIC_PREV);
	else if (!strcmp(event->callback, "volume"))
		turned(atoi(event->user_data));
}

static void on_music(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)user;
	memcpy(&s_music, data, sizeof(s_music));
	/* It does what it was asked for, or there is nothing left to do it with. Until it has
	 * answered it may say what was before */
	if (s_wish.open && (s_music.state != DC_MUSIC_TRACK || s_music.playing == s_wish.playing))
		forget_wish();
	cover_track(s_music.state == DC_MUSIC_TRACK, s_music.cover);
	update();
}

static void follow(bool on)
{
	const struct dc_phone_music_follow look = { .on = on };
	int rc = dc_call(&dc_phone_music_follow, &look, sizeof(look), NULL, NULL, NULL,
			 DC_NO_TIMEOUT, NULL);

	if (rc != DC_OK)
		LOG_WRN("music: %s not sent: %d", dc_phone_music_follow.name, rc);
}

static void on_screen(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_system_screen *screen = data;
	bool lit = screen->state == DC_SCREEN_ON;

	(void)topic;
	(void)user;
	if (lit == s_lit)
		return;
	if (!lit) {
		/* Without the bar of the volume, for when it is lit again */
		end_turn();
		update();
	}
	s_lit = lit;
	follow(lit);
	cover_lit(lit);
	update();
}

/* ---------------------------------------------------------------- the surface */

static void leave(void)
{
	s_entered = false;
	end_turn();
	if (s_lit)
		follow(false);
	s_lit = false;
	forget_wish();
	stop(&s_tick);
	stop(&s_volume.next);
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_calls); i++) {
		if (s_calls[i] != NULL)
			dc_call_cancel(s_calls[i]);
		s_calls[i] = NULL;
	}
	dc_unsubscribe(s_screen);
	dc_unsubscribe(s_phone);
	dc_unsubscribe(s_events);
	s_screen = s_phone = s_events = NULL;
	cover_leave();
}

/* The page of a launch is seen before the player is entered. Without this it would have the last
 * visit's position and button in it */
static void prepare(void)
{
	struct dc_phone_music now = { 0 };

	memset(&s_player, 0, sizeof(s_player));
	(void)dc_read(&dc_phone_music, &now, sizeof(now));
	show(&now, osal_time_ms());
}

static int enter(void)
{
	struct dc_system_screen screen = { .state = DC_SCREEN_ON };

	if (cover_enter() != 0)
		return -1;
	s_entered = true;
	memset(&s_music, 0, sizeof(s_music));
	memset(&s_player, 0, sizeof(s_player));
	s_events = dc_subscribe(&music_ui, gui_dc_exec(), on_event, NULL);
	s_phone = dc_subscribe(&dc_phone_music, gui_dc_exec(), on_music, NULL);
	s_screen = dc_subscribe(&dc_system_screen, gui_dc_exec(), on_screen, NULL);
	if (s_events == NULL || s_phone == NULL || s_screen == NULL) {
		LOG_ERR("music: no memory for the topics");
		leave();
		return -1;
	}
	/* The page is built with what there is now, not with the last visit's */
	(void)dc_read(&dc_system_screen, &screen, sizeof(screen));
	on_screen(&dc_system_screen, &screen, NULL);
	if (dc_read(&dc_phone_music, &s_music, sizeof(s_music)) == DC_OK) {
		cover_track(s_music.state == DC_MUSIC_TRACK, s_music.cover);
		update();
	}
	return 0;
}

static const struct apps_system controller = {
	.prepare = prepare,
	.enter = enter,
	.leave = leave,
};

static const struct dc_topic *const topics[] = { &music_player, &music_art };

static const struct apps_page pages[] = {
	{ "root", "S:system/music/root.xml" },
};

const struct apps_desc music_desc = {
	.name = "music",
	.pages = pages,
	.npages = DC_ARRAY_SIZE(pages),
	.topics = topics,
	.ntopics = DC_ARRAY_SIZE(topics),
	.events = &music_ui,
	.home = "root",
	.icon = "note",
	.title = "@music.title",
	.needs = "media",
	.flags = APP_NO_ROOT,
	.system = &controller,
};
