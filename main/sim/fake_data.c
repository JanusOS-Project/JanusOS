// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Fake data for the simulator.
 *
 * Until the real services exist, this file plays them: it publishes plausible values, answers
 * the notification queries from two canned notifications, and handles commands the way a
 * service would, on a work queue of its own and with realistic delays. Time, settings, power
 * and health are real services already (services/): only notifications, and the phone with its
 * music where there is no companion (CONFIG_JANUS_COMPANION), are played here.
 */
#include "fake_data.h"

#include "fake_cover.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/notify.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/system.h"
#include "osal/osal.h"
#include "sim_cmd.h"
#ifndef CONFIG_JANUS_COMPANION
#include "storage/storage.h"
#endif

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define FAKE_STACK_SIZE (8 * 1024)
#define FAKE_PRIO	20

static osal_workq_t s_q;
static dc_exec_t s_ex;

/* ---------------------------------------------------------------- notifications */

struct fake_notify {
	uint32_t id;
	uint32_t time;
	uint8_t app;
	const char *title;
	const char *body;
};

static const struct fake_notify s_notifies[] = {
	{ 2, 1793671620, 1, "Alex",
	  "Dinner tonight? I'm at the noodle place downstairs, there by 7:30." },
	{ 1, 1793670000, 2, "Product weekly", "In 20 minutes, room B" },
};

static bool s_dismissed[DC_ARRAY_SIZE(s_notifies)];

static void publish_summary(void)
{
	struct dc_notify_summary sum = { 0 };

	for (size_t i = 0; i < DC_ARRAY_SIZE(s_notifies); i++) {
		if (!s_dismissed[i])
			sum.count++;
	}
	/* Nothing here marks a notification as seen, so any left count as unread */
	sum.unread = sum.count > 0;
	dc_publish(&dc_notify_summary, &sum, sizeof(sum));
}

/* Ids of the notifications left, newest first as s_notifies is, as many as fit */
static int notify_ids(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	size_t n = 0;

	(void)key;
	(void)user;
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_notifies); i++) {
		if (s_dismissed[i] || (n + 1) * sizeof(uint32_t) > size)
			continue;
		memcpy((uint8_t *)buf + n * sizeof(uint32_t), &s_notifies[i].id, sizeof(uint32_t));
		n++;
	}
	*len = n * sizeof(uint32_t);
	return DC_OK;
}

/* As notify.h lays it out: struct dc_notify_item, then the body text right after it */
static int notify_item(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_notify_item item = { 0 };
	char *body = (char *)buf + sizeof(item);
	uint32_t id;

	(void)user;
	memcpy(&id, key, sizeof(id));
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_notifies); i++) {
		const struct fake_notify *fn = &s_notifies[i];

		if (fn->id != id || s_dismissed[i])
			continue;
		if (size <= sizeof(item))
			return DC_EINVAL;
		item.id = fn->id;
		item.time = fn->time;
		item.app = fn->app;
		snprintf(item.title, sizeof(item.title), "%s", fn->title);
		memcpy(buf, &item, sizeof(item));
		snprintf(body, size - sizeof(item), "%s", fn->body);
		*len = sizeof(item) + strlen(body) + 1;
		return DC_OK;
	}
	return DC_ENODATA;
}

static void notify_dismiss(dc_call_t call, const void *args, void *user)
{
	uint32_t id;

	(void)user;
	memcpy(&id, args, sizeof(id));
	/* Id 0 dismisses them all */
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_notifies); i++) {
		if (id == 0 || s_notifies[i].id == id)
			s_dismissed[i] = true;
	}
	publish_summary();
	dc_reply(call, DC_OK, NULL);
}

/* ---------------------------------------------------------------- the phone */

#ifndef CONFIG_JANUS_COMPANION
/* What the phone can play */
static const struct fake_track {
	uint32_t duration_ms;
	const char *title;
	const char *artist;
	/* The line that is sung, all the time */
	const char *line;
	/* One in two halves, of which the second is lost, is no picture */
	enum {
		COVER_WHOLE,
		COVER_NONE,
		COVER_BROKEN
	} cover;
} s_tracks[] = {
	{ 238000, "Wind by the Sea", "Sam Lee", "And the tide knows the way back home",
	  COVER_WHOLE },
	{ 201000, "The Long Way Round the Harbour, Slowly, in the Rain", "Paper Boats", "",
	  COVER_WHOLE },
	{ 0, "Night Radio", "Harbour FM", "", COVER_WHOLE },
	{ 4210000, "Demo", "Sam Lee", "", COVER_NONE },
	{ 95000, "Old Tape", "", "", COVER_BROKEN },
};

static struct dc_phone_music s_music;
static size_t s_track;
static bool s_follows;
/* Drawn at the start and never changed, as cover_read() reads them on any thread */
static uint8_t *s_covers[DC_ARRAY_SIZE(s_tracks)];
static size_t s_cover_sizes[DC_ARRAY_SIZE(s_tracks)];

/* A cover's number is its track's place, from 1 on */
static int cover_read(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_phone_cover_at at;
	size_t left;

	(void)user;
	memcpy(&at, key, sizeof(at));
	if (at.id == 0 || at.id > DC_ARRAY_SIZE(s_tracks))
		return DC_ENODATA;
	if (at.offset > s_cover_sizes[at.id - 1])
		return DC_EINVAL;
	left = s_cover_sizes[at.id - 1] - at.offset;
	*len = left < size ? left : size;
	memcpy(buf, s_covers[at.id - 1] + at.offset, *len);
	return DC_OK;
}

/* As the companion does it: the line and the cover only while somebody looks */
static void music_publish(void)
{
	const bool there = s_music.state == DC_MUSIC_TRACK;
	const struct dc_phone_cover cover = {
		.id = s_music.cover,
		.size = there ? s_cover_sizes[s_track] : 0,
	};

	snprintf(s_music.line, sizeof(s_music.line), "%s",
		 there && s_follows ? s_tracks[s_track].line : "");
	dc_publish(&dc_phone_music, &s_music, sizeof(s_music));
	if (s_follows || !there)
		dc_publish(&dc_phone_cover, &cover, sizeof(cover));
}

/* The position goes on from now */
static void music_at(uint32_t position_ms)
{
	s_music.position_ms = position_ms;
	s_music.at_ms = (uint32_t)osal_time_ms();
}

static uint32_t music_position(void)
{
	uint32_t at = s_music.position_ms;

	if (s_music.playing)
		at += (uint32_t)osal_time_ms() - s_music.at_ms;
	return s_music.duration_ms != 0 && at > s_music.duration_ms ? s_music.duration_ms : at;
}

static void music_track(size_t track, uint32_t position_ms)
{
	const struct fake_track *t = &s_tracks[track];

	s_track = track;
	s_music.duration_ms = t->duration_ms;
	s_music.cover = t->cover != COVER_NONE ? track + 1 : 0;
	snprintf(s_music.title, sizeof(s_music.title), "%s", t->title);
	snprintf(s_music.artist, sizeof(s_music.artist), "%s", t->artist);
	music_at(position_ms);
}

static void music_ctl(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_music_ctl *ctl = args;
	const size_t n = DC_ARRAY_SIZE(s_tracks);

	(void)user;
	if (s_music.state != DC_MUSIC_TRACK) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	switch (ctl->action) {
	case DC_MUSIC_PLAY:
	case DC_MUSIC_PAUSE:
		music_at(music_position());
		s_music.playing = ctl->action == DC_MUSIC_PLAY;
		break;
	case DC_MUSIC_NEXT:
		music_track((s_track + 1) % n, 0);
		break;
	case DC_MUSIC_PREV:
		music_track((s_track + n - 1) % n, 0);
		break;
	case DC_MUSIC_VOLUME:
		if (ctl->value <= 100) {
			s_music.volume = ctl->value;
			break;
		}
		/* fall through */
	default:
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	music_publish();
	dc_reply(call, DC_OK, NULL);
}

static void music_follow(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_music_follow *follow = args;

	(void)user;
	if (s_follows != (follow->on != 0)) {
		s_follows = follow->on != 0;
		music_publish();
	}
	dc_reply(call, DC_OK, NULL);
}

/* The music comes with a phone that can tell of it, and goes with that */
static void music_phone(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_phone_features *features = data;
	const bool there = features->media == DC_FEATURE_READY;

	(void)t;
	(void)user;
	if (there == (s_music.state == DC_MUSIC_TRACK))
		return;
	memset(&s_music, 0, sizeof(s_music));
	if (there) {
		s_music.state = DC_MUSIC_TRACK;
		s_music.playing = 1;
		s_music.can_next = s_music.can_prev = s_music.can_volume = 1;
		s_music.volume = 60;
		s_music.rate_percent = 100;
		snprintf(s_music.player, sizeof(s_music.player), "Music");
		music_track(0, 84000);
	}
	music_publish();
}

static int fake_music_start(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_tracks); i++) {
		if (s_tracks[i].cover == COVER_NONE)
			continue;
		s_covers[i] = osal_malloc(FAKE_COVER_MAX);
		if (s_covers[i] == NULL)
			return -1;
		s_cover_sizes[i] = fake_cover_draw(i, s_covers[i], FAKE_COVER_MAX);
		if (s_cover_sizes[i] == 0)
			return -1;
		if (s_tracks[i].cover == COVER_BROKEN)
			s_cover_sizes[i] /= 2;
	}
	if (dc_query_provide(&dc_phone_cover_read, cover_read, NULL) ||
	    dc_command_handle(&dc_phone_music_ctl, s_ex, music_ctl, NULL) ||
	    dc_command_handle(&dc_phone_music_follow, s_ex, music_follow, NULL))
		return -1;
	music_publish();
	return dc_subscribe(&dc_phone_features, s_ex, music_phone, NULL) != NULL ? 0 : -1;
}

/* The phone rings, or stops, a second after being asked, if it can */
static osal_work_t s_find_work;
static dc_call_t s_find_call;

static void find_answer(void *arg)
{
	(void)arg;
	dc_reply(s_find_call, DC_OK, NULL);
	s_find_call = NULL;
}

static void phone_find(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_find *find = args;
	struct dc_phone_features features;

	(void)user;
	if (find->seconds > 60) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	if (dc_read(&dc_phone_features, &features, sizeof(features)) != DC_OK ||
	    features.ring != DC_FEATURE_READY) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	/* One request at a time; find_answer() replies to it and clears s_find_call */
	if (s_find_call != NULL) {
		dc_reply(call, DC_EBUSY, NULL);
		return;
	}
	s_find_call = call;
	osal_work_schedule(s_find_work, 1000);
}

/* How the phone stands is kept under this key: an enum dc_phone_feature */
#define KEPT_KEY     "sim/phone"
#define KEPT_WAIT_MS 1000
static osal_sem_t s_kept;
static bool s_keep;

/* How the phone stands, by what the watch can have it do: phone/link follows from that. An app has
 * all of it or, if it is old, nothing */
static void phone_stands(enum dc_phone_feature ring)
{
	const uint8_t kept = (uint8_t)ring;
	const struct dc_phone_features features = {
		.ring = kept,
		.media = kept,
		.update = ring == DC_FEATURE_MISSING,
	};
	struct dc_phone_link link = { .state = DC_PHONE_NONE };

	if (s_keep && sto_kv_post(KEPT_KEY, &kept, sizeof(kept)) != STO_OK)
		sim_echo_error("phone: cannot keep how it stands\n");

	if (ring != DC_FEATURE_UNPAIRED) {
		link.state = ring == DC_FEATURE_AWAY ? DC_PHONE_AWAY : DC_PHONE_CONNECTED;
		link.platform = DC_PHONE_ANDROID;
		snprintf(link.name, sizeof(link.name), "%s", "Pixel");
	}
	dc_publish(&dc_phone_link, &link, sizeof(link));
	dc_publish(&dc_phone_features, &features, sizeof(features));
}

#ifndef CONFIG_JANUS_WEBLINK
/* The question whether the phone may connect, as the link asks it: how long for an answer, and how
 * long DONE and FAILED stay (services/phone/ask.c) */
#define PAIRING_ASK_S	29
#define PAIRING_SHOW_MS 3000

static osal_work_t s_pairing_work;

static enum dc_pairing_state phone_pairing_state(void)
{
	struct dc_phone_pairing p;

	if (dc_read(&dc_phone_pairing, &p, sizeof(p)) != DC_OK)
		return DC_PAIRING_IDLE;
	return (enum dc_pairing_state)p.state;
}

/* The next state comes in ms, 0 for not by itself */
static void phone_pairing(enum dc_pairing_state state, uint32_t number, uint32_t ms)
{
	const struct dc_phone_pairing p = {
		.state = (uint8_t)state,
		.number = number,
		.until_ms = state == DC_PAIRING_ASKING ? osal_time_ms() + ms : 0,
	};

	dc_publish(&dc_phone_pairing, &p, sizeof(p));
	if (ms != 0)
		osal_work_schedule(s_pairing_work, ms);
	else
		osal_work_cancel(s_pairing_work);
}

static void pairing_over(void *arg)
{
	(void)arg;
	if (phone_pairing_state() == DC_PAIRING_ASKING)
		phone_pairing(DC_PAIRING_FAILED, 0, PAIRING_SHOW_MS);
	else
		phone_pairing(DC_PAIRING_IDLE, 0, 0);
}

static void phone_pair_reply(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_pair_reply *a = args;

	(void)user;
	if (phone_pairing_state() != DC_PAIRING_ASKING) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	if (a->accept)
		phone_stands(DC_FEATURE_READY);
	phone_pairing(a->accept ? DC_PAIRING_DONE : DC_PAIRING_FAILED, 0, PAIRING_SHOW_MS);
	dc_reply(call, DC_OK, NULL);
}

/* "ask [NUMBER [SECONDS]]", with so many left for the answer, and "unask" */
static int phone_asks(const char *args)
{
	/* Any six figures, and not the same ones each time */
	unsigned int number = osal_time_ms() * 7919u % 1000000u, seconds = PAIRING_ASK_S;
	struct dc_phone_link link = { 0 };

	if (!strcmp(args, "unask")) {
		if (phone_pairing_state() == DC_PAIRING_ASKING)
			phone_pairing(DC_PAIRING_FAILED, 0, PAIRING_SHOW_MS);
		return 0;
	}
	(void)dc_read(&dc_phone_link, &link, sizeof(link));
	if (link.state != DC_PHONE_NONE) {
		sim_echo_error("phone: cannot ask, one is paired already\n");
		return -1;
	}
	(void)sscanf(args, "ask %u %u", &number, &seconds);
	phone_pairing(DC_PAIRING_ASKING, number % 1000000u, (seconds < 1 ? 1 : seconds) * 1000u);
	return 0;
}

static int fake_pairing_start(void)
{
	s_pairing_work = osal_work_create(s_q, pairing_over, NULL);
	if (s_pairing_work == NULL ||
	    dc_command_handle(&dc_phone_pair_reply, s_ex, phone_pair_reply, NULL))
		return -1;
	phone_pairing(DC_PAIRING_IDLE, 0, 0);
	return 0;
}
#else
/* The link asks, and phone/pairing is the service's */
static int phone_asks(const char *args)
{
	(void)args;
	sim_echo_error("phone: cannot ask, this build has a link for one that is real\n");
	return -1;
}

static int fake_pairing_start(void)
{
	return 0;
}
#endif

static osal_work_t s_locate_work;

/* The phone looks for the watch for a minute, unless it is found or the phone gives up */
#define LOCATE_MS 60000

static void phone_locate(bool on)
{
	const struct dc_phone_locate l = {
		.on = on,
		.until_ms = on ? osal_time_ms() + LOCATE_MS : 0,
	};

	if (on)
		osal_work_schedule(s_locate_work, LOCATE_MS);
	else
		osal_work_cancel(s_locate_work);
	dc_publish(&dc_phone_locate, &l, sizeof(l));
}

static void locate_over(void *arg)
{
	(void)arg;
	phone_locate(false);
}

static void phone_locate_stop(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	phone_locate(false);
	dc_reply(call, DC_OK, NULL);
}

static void phone_forget(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	phone_locate(false);
	phone_stands(DC_FEATURE_UNPAIRED);
	dc_reply(call, DC_OK, NULL);
}

static int fake_phone_start(void)
{
	s_find_work = osal_work_create(s_q, find_answer, NULL);
	s_locate_work = osal_work_create(s_q, locate_over, NULL);
	if (s_find_work == NULL || s_locate_work == NULL || fake_pairing_start() != 0 ||
	    dc_command_handle(&dc_phone_find, s_ex, phone_find, NULL) ||
	    dc_command_handle(&dc_phone_locate_stop, s_ex, phone_locate_stop, NULL) ||
	    dc_command_handle(&dc_phone_forget, s_ex, phone_forget, NULL) ||
	    fake_music_start() != 0)
		return -1;
	phone_stands(DC_FEATURE_READY);
	phone_locate(false);
	return 0;
}

/* On the storage thread */
static void kept_item(const char *key, const void *val, size_t len, void *user)
{
	uint8_t *kept = user, ring;

	(void)key;
	if (len != sizeof(ring))
		return;
	memcpy(&ring, val, sizeof(ring));
	if (ring >= DC_FEATURE_UNPAIRED && ring <= DC_FEATURE_READY)
		*kept = ring;
}

static void kept_done(int status, void *user)
{
	(void)status;
	(void)user;
	osal_sem_post(s_kept);
}

void fake_phone_keep(void)
{
	static uint8_t kept = DC_FEATURE_UNPAIRED;

	/* The page is told how it stands at once: a flash that does not answer has nothing kept */
	s_kept = osal_sem_create(0, 1);
	if (s_kept != NULL && sto_kv_load("sim", kept_item, kept_done, &kept) == STO_OK)
		(void)osal_sem_wait(s_kept, KEPT_WAIT_MS);
	phone_stands((enum dc_phone_feature)kept);
	s_keep = true;
}

int fake_phone_cmd(const char *args)
{
	static const struct {
		const char *word;
		enum dc_phone_feature ring;
	} stands[] = {
		{ "none", DC_FEATURE_UNPAIRED },
		{ "away", DC_FEATURE_AWAY },
		{ "old", DC_FEATURE_MISSING },
		{ "ok", DC_FEATURE_READY },
	};
	struct dc_phone_link link = { 0 };

	(void)dc_read(&dc_phone_link, &link, sizeof(link));
	for (size_t i = 0; i < DC_ARRAY_SIZE(stands); i++) {
		if (strcmp(args, stands[i].word))
			continue;
		if (stands[i].ring == DC_FEATURE_UNPAIRED || stands[i].ring == DC_FEATURE_AWAY)
			phone_locate(false);
		phone_stands(stands[i].ring);
		return 0;
	}
	if (!strcmp(args, "ask") || !strncmp(args, "ask ", 4) || !strcmp(args, "unask")) {
		return phone_asks(args);
	} else if (!strcmp(args, "locate on")) {
		if (link.state != DC_PHONE_CONNECTED) {
			sim_echo_error("phone: cannot locate, none is connected\n");
			return -1;
		}
		phone_locate(true);
	} else if (!strcmp(args, "locate off")) {
		phone_locate(false);
	} else {
		sim_echo_error(
			"phone: expected none, away, old, ok, ask [N [S]], unask, locate on|off\n");
		return -1;
	}
	return 0;
}
#else
static int fake_phone_start(void)
{
	return 0;
}
#endif

/* ---------------------------------------------------------------- start */

static void publish_initial(void)
{
	static const struct dc_system_screen screen = { .state = DC_SCREEN_ON };

	dc_publish(&dc_system_screen, &screen, sizeof(screen));
	publish_summary();
}

int fake_data_start(void)
{
	s_q = osal_workq_create("fake", FAKE_STACK_SIZE, FAKE_PRIO);
	s_ex = dc_exec_create_workq(s_q);
	if (s_ex == NULL)
		return -1;

	if (dc_query_provide(&dc_notify_ids, notify_ids, NULL) ||
	    dc_query_provide(&dc_notify_item, notify_item, NULL) ||
	    dc_command_handle(&dc_notify_dismiss, s_ex, notify_dismiss, NULL) ||
	    fake_phone_start() != 0)
		return -1;

	publish_initial();
	return 0;
}

/* An item that blocks for good, as a work item that hangs */
static void stall(void *arg)
{
	(void)arg;
	osal_sleep_ms(OSAL_WAIT_FOREVER);
}

int fake_data_stall(void)
{
	osal_work_t w = osal_work_create(s_q, stall, NULL);

	return w != NULL ? osal_work_submit(w) : -1;
}

dc_exec_t fake_data_exec(void)
{
	return s_ex;
}
