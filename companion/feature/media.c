// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the phone plays (docs/architecture/now-playing.md): phone/music as the phone has it, its
 * cover, and the commands to it. It all belongs to one session, the first whose phone has something
 * to do with it, and goes with that.
 *
 * A cover is fetched only while the phone knows that somebody looks, one piece at a time, into the
 * buffer that phone/cover_read does not read from. Each piece has to bring something and all of
 * them together no more than DC_COVER_MAX, so a cover comes to an end whatever the phone says. One
 * that went wrong is left alone until the phone names another, or somebody looks anew.
 */
#include "companion/feature/media.h"

#include "feature/text.h"
#include "host/host.h"

#include "datacenter/topics/phone.h"
#include "osal/log.h"

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

/* phone/music_ctl calls that may wait for the phone at a time, beside the volume's */
#define COMMANDS_MAX 4

/* The session it all belongs to, NULL without one */
static struct companion_session *s_phone;
static struct dc_phone_music s_music;

/* phone/music_follow, kept for the next phone too */
static bool s_wanted;
/* What the phone was told last; whether its answer is still to come; and that it was a yes */
static bool s_told, s_telling, s_follows;

/* The calls that wait, NULL if the place is free */
static dc_call_t s_commands[COMMANDS_MAX];
/* The volume that the phone is to set, and the one to be asked for after it */
static struct {
	dc_call_t asked, next;
	uint8_t next_value;
} s_volume;

static uint8_t *s_buffers[2];
/* What phone/cover_read goes by, on any thread: the cover there is, and its buffer */
static osal_mutex_t s_lock;
static struct dc_phone_cover s_cover;
static unsigned int s_at;
/* The one that comes, into the other buffer: its number, its size as the first piece had it */
static struct {
	uint32_t id, total, got;
	bool asked;
	uint32_t failed;
} s_load;

/* Whether there is a phone that can be asked for any of it */
static bool can_ask(void)
{
	return s_phone != NULL && (s_phone->features & 1U << COMPANION_FEATURE_MEDIA) != 0;
}

/* ---------------------------------------------------------------- the cover */

static void set_cover(uint32_t id, uint32_t size, unsigned int at)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_cover.id = id;
	s_cover.size = size;
	s_at = at;
	osal_mutex_unlock(s_lock);
	dc_publish(&dc_phone_cover, &s_cover, sizeof(s_cover));
}

/* On the thread of whoever asks */
static int on_cover_read(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_phone_cover_at want;
	int rc = DC_OK;

	(void)user;
	memcpy(&want, key, sizeof(want));
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (want.id == 0 || want.id != s_cover.id) {
		rc = DC_ENODATA;
	} else if (want.offset > s_cover.size) {
		rc = DC_EINVAL;
	} else {
		*len = s_cover.size - want.offset;
		if (*len > size)
			*len = size;
		memcpy(buf, s_buffers[s_at] + want.offset, *len);
	}
	osal_mutex_unlock(s_lock);
	return rc;
}

/* The piece asked for is in its place: whether the cover can still be good */
static bool take_piece(const struct companion_answer *a)
{
	if (a->rc != 0 || a->len == 0 || a->total == 0 || a->total > DC_COVER_MAX ||
	    (s_load.got != 0 && a->total != s_load.total) || a->len > a->total - s_load.got)
		return false;
	s_load.total = a->total;
	s_load.got += a->len;
	if (s_load.got == s_load.total)
		set_cover(s_load.id, s_load.total, s_at ^ 1);
	return true;
}

static void on_piece(const struct companion_answer *a, void *user);

/* Ask for the next piece of the track's cover, if the watch has not all of it */
static void load(void)
{
	struct companion_request piece = { .ask = COMPANION_COVER };
	uint32_t id = s_music.cover;

	/*
	 * The buffer is the piece's until it is there. Another cover waits for that, so that an old
	 * piece cannot come into a new one
	 */
	if (s_load.asked || !s_follows || !s_wanted || id == 0 || id == s_cover.id ||
	    id == s_load.failed)
		return;
	/* What came of this one before somebody looked away is still there */
	if (s_load.id != id) {
		s_load.id = id;
		s_load.got = 0;
		s_load.total = 0;
	}
	piece.cover.cover = id;
	piece.cover.offset = s_load.got;
	piece.cover.into = s_buffers[s_at ^ 1] + s_load.got;
	piece.cover.size = (s_load.got == 0 ? DC_COVER_MAX : s_load.total) - s_load.got;
	s_load.asked = true;
	if (host_ask(s_phone, &piece, on_piece, NULL) != 0)
		s_load.asked = false;
}

static void on_piece(const struct companion_answer *a, void *user)
{
	(void)user;
	s_load.asked = false;
	if (a->rc == -ENOTCONN)
		return;
	if (s_load.id == s_music.cover && !take_piece(a)) {
		LOG_WRN("no cover %u (%d, %u of %u bytes at %u)", (unsigned int)s_load.id, a->rc,
			(unsigned int)a->len, (unsigned int)a->total, (unsigned int)s_load.got);
		s_load.failed = s_load.id;
	}
	/* One that is whole, or no good, or another one's by now, does not go on */
	if (s_load.id != s_music.cover || s_load.failed == s_load.id || s_cover.id == s_load.id)
		s_load.id = 0;
	load();
}

/* ---------------------------------------------------------------- whether somebody looks */

static void on_told(const struct companion_answer *a, void *user);

/* Have the phone know, one change at a time */
static void tell(void)
{
	const struct companion_request request = {
		.ask = COMPANION_FOLLOW,
		.follow = { .on = s_wanted,
			    .cover_edge = DC_COVER_EDGE,
			    .cover_bytes = DC_COVER_MAX },
	};

	if (!can_ask() || s_telling || s_told == s_wanted)
		return;
	s_told = s_wanted;
	s_follows = false;
	s_telling = host_ask(s_phone, &request, on_told, NULL) == 0;
}

static void on_told(const struct companion_answer *a, void *user)
{
	(void)user;
	s_telling = false;
	if (a->rc == -ENOTCONN)
		return;
	/* A phone that refuses is not asked again until this changes */
	if (a->rc != 0)
		LOG_WRN("the phone does not take that somebody looks (%d)", a->rc);
	s_follows = s_told && a->rc == 0;
	s_load.failed = 0;
	tell();
	load();
}

static void on_follow(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_music_follow *follow = args;

	(void)user;
	s_wanted = follow->on != 0;
	/* No phone says any more when the line is over */
	if (!s_wanted && s_music.line[0] != '\0') {
		memset(s_music.line, 0, sizeof(s_music.line));
		dc_publish(&dc_phone_music, &s_music, sizeof(s_music));
	}
	tell();
	load();
	dc_reply(call, DC_OK, NULL);
}

/* ---------------------------------------------------------------- commands */

static const enum companion_media_action s_actions[] = {
	[DC_MUSIC_PLAY] = COMPANION_MEDIA_PLAY,	    [DC_MUSIC_PAUSE] = COMPANION_MEDIA_PAUSE,
	[DC_MUSIC_NEXT] = COMPANION_MEDIA_NEXT,	    [DC_MUSIC_PREV] = COMPANION_MEDIA_PREVIOUS,
	[DC_MUSIC_VOLUME] = COMPANION_MEDIA_VOLUME,
};

static void answer_call(dc_call_t *place, int rc)
{
	dc_call_t call = *place;

	*place = NULL;
	if (call != NULL)
		dc_reply(call, host_status(rc), NULL);
}

static void on_done(const struct companion_answer *a, void *user)
{
	answer_call(user, a->rc);
}

static void on_volume(const struct companion_answer *a, void *user);

static void ask_volume(dc_call_t call, uint8_t value)
{
	const struct companion_request request = {
		.ask = COMPANION_MEDIA,
		.media = { .action = COMPANION_MEDIA_VOLUME, .volume = value },
	};
	int rc;

	s_volume.asked = call;
	rc = host_ask(s_phone, &request, on_volume, NULL);
	if (rc != 0)
		answer_call(&s_volume.asked, rc);
}

static void on_volume(const struct companion_answer *a, void *user)
{
	dc_call_t next = s_volume.next;

	(void)user;
	answer_call(&s_volume.asked, a->rc);
	s_volume.next = NULL;
	if (next != NULL)
		ask_volume(next, s_volume.next_value);
}

/* One at a time is with the phone. Of those that come meanwhile only the last one counts */
static void set_volume(dc_call_t call, uint8_t value)
{
	if (s_volume.asked == NULL) {
		ask_volume(call, value);
		return;
	}
	answer_call(&s_volume.next, 0);
	s_volume.next = call;
	s_volume.next_value = value;
}

static void on_ctl(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_music_ctl *ctl = args;
	struct companion_request request = { .ask = COMPANION_MEDIA };
	size_t i = 0;
	int rc;

	(void)user;
	if (ctl->action >= DC_ARRAY_SIZE(s_actions) ||
	    (ctl->action == DC_MUSIC_VOLUME && ctl->value > 100)) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	if (!can_ask()) {
		dc_reply(call, DC_ENODATA, NULL);
		return;
	}
	if (ctl->action == DC_MUSIC_VOLUME) {
		set_volume(call, ctl->value);
		return;
	}
	while (i < COMMANDS_MAX && s_commands[i] != NULL)
		i++;
	if (i == COMMANDS_MAX) {
		dc_reply(call, DC_EBUSY, NULL);
		return;
	}
	request.media.action = s_actions[ctl->action];
	s_commands[i] = call;
	rc = host_ask(s_phone, &request, on_done, &s_commands[i]);
	if (rc != 0)
		answer_call(&s_commands[i], rc);
}

/* ---------------------------------------------------------------- what the phone says */

/* The session is the one now, and hears what it has to know */
static void adopt(struct companion_session *s)
{
	s_phone = s;
	/* Nobody looks after a Hello, says the protocol */
	s_told = false;
	tell();
}

void feature_media_introduced(struct companion_session *s)
{
	if (s_phone == NULL && (s->features & 1U << COMPANION_FEATURE_MEDIA) != 0)
		adopt(s);
}

static void set_track(struct dc_phone_music *m, const struct feature_media *in)
{
	/* A phone that cannot be asked leaves the watch nothing to press */
	bool can = can_ask();

	m->playing = in->playing;
	m->can_next = can && in->can_next;
	m->can_prev = can && in->can_previous;
	m->can_volume = can && in->has_volume;
	m->volume = in->has_volume ? (uint8_t)in->volume : 0;
	m->rate_percent = in->rate_percent == 0		? 100 :
			  in->rate_percent < UINT16_MAX ? (uint16_t)in->rate_percent :
							  UINT16_MAX;
	m->position_ms = in->position_ms;
	m->at_ms = osal_time_ms();
	m->duration_ms = in->duration_ms;
	m->cover = in->cover;
	text_clean(m->title, sizeof(m->title), in->title);
	text_clean(m->artist, sizeof(m->artist), in->artist);
	text_clean(m->player, sizeof(m->player), in->player);
	if (s_wanted)
		text_clean(m->line, sizeof(m->line), in->line);
}

int feature_media_set(struct companion_session *s, const struct feature_media *media)
{
	if (media->has_volume && media->volume > 100)
		return -EINVAL;
	if (s_phone != NULL && s_phone != s)
		return -EBUSY;
	if (s_phone == NULL)
		adopt(s);
	memset(&s_music, 0, sizeof(s_music));
	switch (media->status) {
	case FEATURE_MEDIA_TRACK:
		s_music.state = DC_MUSIC_TRACK;
		set_track(&s_music, media);
		break;
	case FEATURE_MEDIA_NOTHING:
		s_music.state = DC_MUSIC_NOTHING;
		break;
	case FEATURE_MEDIA_NOT_ALLOWED:
		s_music.state = DC_MUSIC_NOT_ALLOWED;
		break;
	}
	dc_publish(&dc_phone_music, &s_music, sizeof(s_music));
	/* A cover that went wrong has another chance once it is named again */
	if (s_music.cover != s_load.failed)
		s_load.failed = 0;
	load();
	return 0;
}

/* The track goes with the phone. So does its cover: the next phone's numbers are its own */
void feature_media_ended(struct companion_session *s)
{
	if (s_phone != s)
		return;
	s_phone = NULL;
	s_told = false;
	s_follows = false;
	memset(&s_load, 0, sizeof(s_load));
	memset(&s_music, 0, sizeof(s_music));
	s_music.state = DC_MUSIC_NO_PHONE;
	dc_publish(&dc_phone_music, &s_music, sizeof(s_music));
	if (s_cover.id != 0)
		set_cover(0, 0, s_at);
}

int feature_media_start(void)
{
	s_lock = osal_mutex_create();
	s_buffers[0] = osal_malloc(DC_COVER_MAX);
	s_buffers[1] = osal_malloc(DC_COVER_MAX);
	if (s_lock == NULL || s_buffers[0] == NULL || s_buffers[1] == NULL ||
	    dc_query_provide(&dc_phone_cover_read, on_cover_read, NULL) != DC_OK ||
	    dc_command_handle(&dc_phone_music_ctl, host_exec(), on_ctl, NULL) != DC_OK ||
	    dc_command_handle(&dc_phone_music_follow, host_exec(), on_follow, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_phone_music_ctl.name);
		return -ENOMEM;
	}
	dc_publish(&dc_phone_music, &s_music, sizeof(s_music));
	set_cover(0, 0, 0);
	return 0;
}
