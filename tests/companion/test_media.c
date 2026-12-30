// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the phone plays (docs/architecture/now-playing.md, "Verification"): each state and its
 * texts, the commands, whether somebody looks, a cover in pieces, whatever a phone makes of it, and
 * a session that ends at any point.
 */
#include "harness.h"
#include "phone.h"

#include "datacenter/topics/phone.h"
#include "janus/companion/v1/media.pb.h"

#include <pb_encode.h>

#include <string.h>

#define MEDIA 0x11
enum {
	SET_STATE = 1,
	COMMAND,
	FOLLOW,
	READ_COVER
};
enum {
	OK,
	UNKNOWN,
	INVALID,
	NOT_READY,
	BUSY,
	NO_ROOM,
	DENIED,
	FAILED,
	NOT_FOUND
};

/* ---------------------------------------------------------------- the watch */

/* As it is now, until the next call */
static const struct dc_phone_music *music_now(void)
{
	static struct dc_phone_music m;

	CHECK_EQ(dc_read(&dc_phone_music, &m, sizeof(m)), DC_OK);
	return &m;
}

static struct dc_phone_cover cover_now(void)
{
	struct dc_phone_cover c = { 0 };

	CHECK_EQ(dc_read(&dc_phone_cover, &c, sizeof(c)), DC_OK);
	return c;
}

static void follow(bool on)
{
	const struct dc_phone_music_follow f = { .on = on };

	CHECK_EQ(test_command(&dc_phone_music_follow, &f, sizeof(f)), DC_OK);
}

/* phone/music_ctl calls: their status by number, 1 while there is none */
#define CALLS 16
static int s_status[CALLS];
static int s_answers;

static void on_done(int status, const void *result, void *user)
{
	int *at = user;

	(void)result;
	*at = status;
	s_answers++;
}

static void ctl(int n, uint8_t action, uint8_t value)
{
	static dc_exec_t caller;
	const struct dc_phone_music_ctl c = { .action = action, .value = value };

	if (caller == NULL)
		caller = dc_exec_create_workq(osal_workq_create("user", 4096, 5));
	s_status[n] = 1;
	CHECK_EQ(dc_call(&dc_phone_music_ctl, &c, sizeof(c), caller, on_done, &s_status[n], 60000,
			 NULL),
		 DC_OK);
	osal_sleep_ms(1);
}

static int status_of(int n)
{
	phone_listen(5);
	return s_status[n];
}

/* ---------------------------------------------------------------- the phone */

static jcp_MediaState track(uint32_t cover)
{
	jcp_MediaState s = {
		.status = jcp_MEDIA_STATUS_TRACK,
		.playing = true,
		.title = "Wind by the Sea",
		.artist = "Sam Lee",
		.player = "Music",
		.position_ms = 84000,
		.duration_ms = 238000,
		.rate_percent = 150,
		.has_volume = true,
		.volume = 60,
		.can_next = true,
		.can_previous = true,
		.cover = cover,
		.line = "a line",
	};

	return s;
}

static int say(const jcp_MediaState *state)
{
	return phone_call(MEDIA, SET_STATE, jcp_MediaState_fields, state, NULL, NULL);
}

static void hello(void)
{
	phone.has_media = true;
	phone_hello();
}

/* The next request of the watch, which is this method: NULL and a failure if it is not */
static const struct phone_message *asked(uint16_t method)
{
	const struct phone_message *m = phone_request(100);

	CHECK(m != NULL);
	if (m == NULL)
		return NULL;
	CHECK_EQ(m->service, MEDIA);
	CHECK_EQ(m->method, method);
	CHECK_EQ(m->channel, method == READ_COVER ? 1 : 0);
	return m->service == MEDIA && m->method == method ? m : NULL;
}

static void none_asked(void)
{
	CHECK(phone_request(100) == NULL);
}

/* Nothing without a request, whose absence asked() has said */
static void answer(const struct phone_message *m, uint8_t status)
{
	struct vector_header h = { .kind = RESPONSE, .status = status };

	if (m == NULL)
		return;
	h.service = m->service;
	h.method = m->method;
	h.id = m->id;
	phone_send(m->channel, &h, NULL, 0);
}

/* The action of the command asked for next, with its value; and its answer */
static jcp_MediaCommand command(uint8_t status)
{
	const struct phone_message *m = asked(COMMAND);
	jcp_MediaCommand c = { 0 };

	if (m == NULL)
		return c;
	CHECK(phone_decode(m, jcp_MediaCommand_fields, &c));
	answer(m, status);
	return c;
}

static void followed(bool on, uint8_t status)
{
	const struct phone_message *m = asked(FOLLOW);
	jcp_FollowRequest f = { 0 };

	if (m == NULL)
		return;
	CHECK(phone_decode(m, jcp_FollowRequest_fields, &f));
	CHECK_EQ(f.on, on);
	CHECK_EQ(f.cover_edge, DC_COVER_EDGE);
	CHECK_EQ(f.cover_bytes, DC_COVER_MAX);
	answer(m, status);
	osal_sleep_ms(5);
}

/* A byte of a cover: another one in each place and in each cover */
static uint8_t byte_of(uint32_t cover, uint32_t at)
{
	return (uint8_t)(cover * 31 + at + (at >> 8) * 7);
}

/* The request for the next piece, which begins at offset */
static const struct phone_message *piece(uint32_t cover, uint32_t offset, uint32_t *size)
{
	const struct phone_message *m = asked(READ_COVER);
	jcp_ReadCoverRequest r = { 0 };

	if (m == NULL)
		return NULL;
	CHECK(phone_decode(m, jcp_ReadCoverRequest_fields, &r));
	CHECK_EQ(r.cover, cover);
	CHECK_EQ(r.offset, offset);
	CHECK(r.size > 0 && r.size <= 4000);
	*size = r.size;
	return m;
}

/* Answer the request of this number with len bytes of a cover from offset on, and say that all of
 * it is total */
static void give_as(uint16_t id, uint32_t cover, uint32_t total, uint32_t offset, uint32_t len)
{
	static uint8_t payload[PHONE_MESSAGE_MAX];
	const struct vector_header h = { RESPONSE, OK, MEDIA, READ_COVER, id };
	pb_ostream_t out = pb_ostream_from_buffer(payload, sizeof(payload));

	CHECK(pb_encode_tag(&out, PB_WT_VARINT, 1) && pb_encode_varint(&out, total));
	CHECK(pb_encode_tag(&out, PB_WT_STRING, 2) && pb_encode_varint(&out, len));
	for (uint32_t i = 0; i < len; i++) {
		uint8_t b = byte_of(cover, offset + i);

		CHECK(pb_write(&out, &b, 1));
	}
	phone_send(1, &h, payload, out.bytes_written);
}

/* The same, if there is a request */
static void give(const struct phone_message *m, uint32_t cover, uint32_t total, uint32_t offset,
		 uint32_t len)
{
	if (m != NULL)
		give_as(m->id, cover, total, offset, len);
}

/* Give a cover from offset on, in pieces of at most this: how many it took */
static int give_all(uint32_t cover, uint32_t total, uint32_t offset, uint32_t most)
{
	int pieces = 0;

	while (offset < total) {
		uint32_t size = 0;
		const struct phone_message *m = piece(cover, offset, &size);

		if (m == NULL)
			return pieces;
		size = size < most ? size : most;
		size = size < total - offset ? size : total - offset;
		give(m, cover, total, offset, size);
		offset += size;
		pieces++;
	}
	osal_sleep_ms(5);
	return pieces;
}

/* All of phone/cover is this one */
static void check_cover(uint32_t cover, uint32_t size)
{
	static uint8_t bytes[DC_COVER_MAX];
	struct dc_phone_cover_at at = { .id = cover };
	size_t len = 0, wrong = 0;

	CHECK_EQ(cover_now().id, cover);
	CHECK_EQ(cover_now().size, size);
	CHECK_EQ(dc_query(&dc_phone_cover_read, &at, sizeof(at), bytes, sizeof(bytes), &len),
		 DC_OK);
	CHECK_EQ(len, size);
	for (size_t i = 0; i < len; i++)
		wrong += bytes[i] != byte_of(cover, (uint32_t)i);
	CHECK_EQ(wrong, 0);
}

/* ---------------------------------------------------------------- the state */

void test_media_state(void)
{
	static const uint8_t cut[] = { 0x08, 0x03, 0x1a, 0x02, 0xe6, 0xb5 };
	const struct phone_message *a;
	jcp_MediaState s = track(0);
	const struct dc_phone_music *m;
	uint32_t before;

	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
	CHECK_EQ(cover_now().id, 0);

	/* A phone that comes with it before its Hello, and one that has said nothing of it yet */
	phone.has_media = true;
	phone_connect();
	CHECK_EQ(say(&s), NOT_READY);
	phone_leave();
	hello();
	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);

	follow(true);
	followed(true, OK);
	before = osal_time_ms();
	CHECK_EQ(say(&s), OK);
	m = music_now();
	CHECK_EQ(m->state, DC_MUSIC_TRACK);
	CHECK_EQ(m->playing, 1);
	CHECK_EQ(m->can_next, 1);
	CHECK_EQ(m->can_prev, 1);
	CHECK_EQ(m->can_volume, 1);
	CHECK_EQ(m->volume, 60);
	CHECK_EQ(m->rate_percent, 150);
	CHECK_EQ(m->position_ms, 84000);
	CHECK(m->at_ms - before < 50);
	CHECK_EQ(m->duration_ms, 238000);
	CHECK_EQ(m->cover, 0);
	CHECK_STR(m->title, "Wind by the Sea");
	CHECK_STR(m->artist, "Sam Lee");
	CHECK_STR(m->player, "Music");
	CHECK_STR(m->line, "a line");

	/* What is absent is what the protocol says of it, and nothing of the state before stays */
	s = (jcp_MediaState){ .status = jcp_MEDIA_STATUS_TRACK, .rate_percent = 4000000000u };
	CHECK_EQ(say(&s), OK);
	m = music_now();
	CHECK_EQ(m->state, DC_MUSIC_TRACK);
	CHECK(!m->playing && !m->can_next && !m->can_prev && !m->can_volume);
	CHECK_EQ(m->volume, 0);
	CHECK_EQ(m->rate_percent, UINT16_MAX);
	CHECK_EQ(m->duration_ms, 0);
	CHECK_STR(m->title, "");
	CHECK_STR(m->line, "");
	s.rate_percent = 0;
	s.has_volume = true;
	s.volume = 0;
	CHECK_EQ(say(&s), OK);
	CHECK_EQ(music_now()->rate_percent, 100);
	CHECK_EQ(music_now()->can_volume, 1);

	/* Texts as long as they may be, and what cannot be shown */
	s = track(0);
	memset(s.title, 'T', 95);
	memset(s.artist, 'A', 63);
	memset(s.player, 'P', 31);
	memset(s.line, 'L', 127);
	s.title[95] = '\0';
	s.artist[63] = '\0';
	s.player[31] = '\0';
	s.line[127] = '\0';
	CHECK_EQ(say(&s), OK);
	m = music_now();
	CHECK_STR(m->title, s.title);
	CHECK_STR(m->artist, s.artist);
	CHECK_STR(m->player, s.player);
	CHECK_STR(m->line, s.line);
	memcpy(s.title, "a\001b\n\xe6\xb5\xb7", 8);
	CHECK_EQ(say(&s), OK);
	CHECK_STR(music_now()->title, "a b \xe6\xb5\xb7");

	/* What is out of range changes nothing */
	s.title[0] = 'x';
	s.volume = 101;
	CHECK_EQ(say(&s), INVALID);
	s.volume = 100;
	s.status = jcp_MEDIA_STATUS_UNSPECIFIED;
	CHECK_EQ(say(&s), INVALID);
	s.status = (jcp_MediaStatus)9;
	CHECK_EQ(say(&s), INVALID);
	CHECK_EQ(phone_call(MEDIA, SET_STATE, NULL, NULL, NULL, NULL), INVALID);
	phone_send(0, &(struct vector_header){ REQUEST, 0, MEDIA, SET_STATE, 60000 }, cut,
		   sizeof(cut));
	a = phone_answer(60000, 1000);
	CHECK(a != NULL && a->status == INVALID);
	CHECK_STR(music_now()->title, "a b \xe6\xb5\xb7");
	/* The phone's own methods are not the watch's */
	CHECK_EQ(phone_call(MEDIA, COMMAND, NULL, NULL, NULL, NULL), UNKNOWN);

	/* Without a track there is nothing else, whatever comes with it */
	s = track(5);
	s.status = jcp_MEDIA_STATUS_NOTHING;
	CHECK_EQ(say(&s), OK);
	m = music_now();
	CHECK_EQ(m->state, DC_MUSIC_NOTHING);
	CHECK(!m->playing && !m->can_next && !m->can_volume && m->duration_ms == 0 &&
	      m->cover == 0);
	CHECK_STR(m->title, "");
	s.status = jcp_MEDIA_STATUS_NOT_ALLOWED;
	CHECK_EQ(say(&s), OK);
	CHECK_EQ(music_now()->state, DC_MUSIC_NOT_ALLOWED);
	none_asked();

	/* The track goes with the phone */
	s = track(0);
	CHECK_EQ(say(&s), OK);
	phone_leave();
	m = music_now();
	CHECK_EQ(m->state, DC_MUSIC_NO_PHONE);
	CHECK_EQ(m->playing, 0);
	CHECK_STR(m->title, "");

	/* A phone that tells and cannot be asked: there is nothing to press, and nobody asks */
	phone.has_media = false;
	phone_hello();
	s = track(3);
	CHECK_EQ(say(&s), OK);
	m = music_now();
	CHECK_EQ(m->state, DC_MUSIC_TRACK);
	CHECK(m->playing && !m->can_next && !m->can_prev && !m->can_volume);
	CHECK_EQ(m->volume, 60);
	ctl(0, DC_MUSIC_PAUSE, 0);
	CHECK_EQ(status_of(0), DC_ENODATA);
	none_asked();
	phone_leave();
	follow(false);
}

/* ---------------------------------------------------------------- commands */

void test_media_command(void)
{
	static const struct {
		uint8_t action;
		jcp_MediaAction wire;
	} actions[] = {
		{ DC_MUSIC_PLAY, jcp_MEDIA_ACTION_PLAY },
		{ DC_MUSIC_PAUSE, jcp_MEDIA_ACTION_PAUSE },
		{ DC_MUSIC_NEXT, jcp_MEDIA_ACTION_NEXT },
		{ DC_MUSIC_PREV, jcp_MEDIA_ACTION_PREVIOUS },
	};
	const struct phone_message *m;
	jcp_MediaCommand c;
	uint16_t ids[4] = { 0 };
	uint32_t start;

	ctl(0, DC_MUSIC_PLAY, 0);
	CHECK_EQ(status_of(0), DC_ENODATA);
	hello();
	ctl(0, 5, 0);
	CHECK_EQ(status_of(0), DC_EINVAL);
	ctl(0, DC_MUSIC_VOLUME, 101);
	CHECK_EQ(status_of(0), DC_EINVAL);
	none_asked();

	for (size_t i = 0; i < DC_ARRAY_SIZE(actions); i++) {
		ctl(0, actions[i].action, 0);
		c = command(OK);
		CHECK_EQ(c.action, actions[i].wire);
		CHECK_EQ(c.value, 0);
		CHECK_EQ(status_of(0), DC_OK);
	}
	ctl(0, DC_MUSIC_VOLUME, 0);
	CHECK_EQ(command(OK).action, jcp_MEDIA_ACTION_VOLUME);
	CHECK_EQ(status_of(0), DC_OK);

	/* A phone that will not */
	for (uint8_t status = UNKNOWN; status <= NOT_FOUND; status++) {
		ctl(0, DC_MUSIC_NEXT, 0);
		(void)command(status);
		CHECK_EQ(status_of(0), DC_EBUSY);
	}
	/* And one that says nothing for 10 s: what it says later is for nobody */
	start = osal_time_ms();
	ctl(0, DC_MUSIC_NEXT, 0);
	m = asked(COMMAND);
	while (s_status[0] == 1 && osal_time_ms() - start < 20000)
		phone_listen(10);
	CHECK_EQ(s_status[0], DC_ETIMEOUT);
	CHECK(osal_time_ms() - start >= 10000 && osal_time_ms() - start < 10100);
	answer(m, OK);

	/* As many as may wait, and one more. They are answered in any order */
	for (int i = 0; i < 5; i++)
		ctl(i, i % 2 ? DC_MUSIC_PREV : DC_MUSIC_NEXT, 0);
	CHECK_EQ(status_of(4), DC_EBUSY);
	for (int i = 0; i < 4; i++) {
		c = (jcp_MediaCommand){ 0 };
		m = asked(COMMAND);
		if (m == NULL)
			return;
		CHECK(phone_decode(m, jcp_MediaCommand_fields, &c));
		CHECK_EQ(c.action, i % 2 ? jcp_MEDIA_ACTION_PREVIOUS : jcp_MEDIA_ACTION_NEXT);
		ids[i] = m->id;
	}
	phone_send(0, &(struct vector_header){ RESPONSE, OK, MEDIA, COMMAND, ids[2] }, NULL, 0);
	CHECK_EQ(status_of(2), DC_OK);
	/* An answer to a ring is none to a command, whatever its number */
	phone_send(0, &(struct vector_header){ RESPONSE, OK, 5, 1, ids[0] }, NULL, 0);
	CHECK_EQ(status_of(0), 1);
	/* The phone goes: nobody answers them any more */
	phone_leave();
	for (int i = 0; i < 4; i++)
		CHECK_EQ(s_status[i], i == 2 ? DC_OK : DC_ENODATA);
	ctl(0, DC_MUSIC_PLAY, 0);
	CHECK_EQ(status_of(0), DC_ENODATA);
}

/* While one volume is with the phone only the last of those after it counts */
void test_media_volume(void)
{
	const struct phone_message *first;
	jcp_MediaCommand c = { 0 };

	hello();
	ctl(0, DC_MUSIC_VOLUME, 10);
	first = asked(COMMAND);
	CHECK(first != NULL && phone_decode(first, jcp_MediaCommand_fields, &c));
	CHECK_EQ(c.value, 10);
	s_answers = 0;
	for (int i = 1; i <= 8; i++)
		ctl(i, DC_MUSIC_VOLUME, (uint8_t)(10 + i));
	none_asked();
	/* The ones that do not count any more are done with */
	for (int i = 1; i <= 7; i++)
		CHECK_EQ(s_status[i], DC_OK);
	CHECK_EQ(s_status[0], 1);
	CHECK_EQ(s_status[8], 1);
	/* It holds up nobody else */
	ctl(9, DC_MUSIC_PAUSE, 0);
	CHECK_EQ(command(OK).action, jcp_MEDIA_ACTION_PAUSE);
	CHECK_EQ(status_of(9), DC_OK);
	answer(first, OK);
	c = command(DENIED);
	CHECK_EQ(c.action, jcp_MEDIA_ACTION_VOLUME);
	CHECK_EQ(c.value, 18);
	CHECK_EQ(status_of(0), DC_OK);
	CHECK_EQ(status_of(8), DC_EBUSY);
	none_asked();
	CHECK_EQ(s_answers, 10);

	/* Both go with the phone */
	ctl(0, DC_MUSIC_VOLUME, 1);
	ctl(1, DC_MUSIC_VOLUME, 2);
	CHECK(asked(COMMAND) != NULL);
	phone_leave();
	CHECK_EQ(s_status[0], DC_ENODATA);
	CHECK_EQ(s_status[1], DC_ENODATA);
	/* And the next one begins anew */
	hello();
	ctl(0, DC_MUSIC_VOLUME, 3);
	CHECK_EQ(command(OK).value, 3);
	CHECK_EQ(status_of(0), DC_OK);
	phone_leave();
}

/* ---------------------------------------------------------------- whether somebody looks */

void test_media_follow(void)
{
	const struct phone_message *m;
	jcp_MediaState s = track(0);

	/* Kept for a phone that comes later, and for the one after it */
	follow(true);
	hello();
	followed(true, OK);
	phone_leave();
	hello();
	followed(true, OK);
	/* Only a change is said */
	follow(true);
	none_asked();
	CHECK_EQ(say(&s), OK);
	CHECK_STR(music_now()->line, "a line");
	/* Without anybody who looks a line would never be over: there is none */
	follow(false);
	CHECK_STR(music_now()->line, "");
	CHECK_STR(music_now()->title, s.title);
	followed(false, OK);
	CHECK_EQ(say(&s), OK);
	CHECK_STR(music_now()->line, "");
	phone_leave();
	hello();
	none_asked();

	/* On and off while the first one waits: one at a time, and the last word counts */
	follow(true);
	m = asked(FOLLOW);
	follow(false);
	follow(true);
	follow(false);
	none_asked();
	answer(m, OK);
	followed(false, OK);
	none_asked();
	follow(true);
	m = asked(FOLLOW);
	follow(false);
	follow(true);
	answer(m, OK);
	none_asked();

	/* One that refuses is not asked again until it changes, and gives no cover */
	follow(false);
	followed(false, FAILED);
	follow(true);
	followed(true, DENIED);
	s.cover = 4;
	CHECK_EQ(say(&s), OK);
	none_asked();
	phone_leave();
	/* Nor is one asked that does not serve media */
	phone.has_media = false;
	phone_hello();
	none_asked();
	phone_leave();
	follow(false);
}

/* ---------------------------------------------------------------- the cover */

void test_media_cover(void)
{
	struct dc_phone_cover_at at = { .id = 7 };
	jcp_MediaState s = track(7);
	const struct phone_message *m;
	uint8_t bytes[16];
	uint32_t size = 0;
	size_t len = 0;

	/* Nobody looks: it stays with the phone */
	hello();
	CHECK_EQ(say(&s), OK);
	none_asked();
	follow(true);
	followed(true, OK);
	/* As much as fits a message: a cover of 9000 bytes takes five of them */
	CHECK_EQ(cover_now().id, 0);
	CHECK_EQ(give_all(7, 9000, 0, 4000), 5);
	check_cover(7, 9000);
	none_asked();
	CHECK_EQ(say(&s), OK);
	none_asked();

	/* Any part of it, and of no other */
	at.offset = 8990;
	CHECK_EQ(dc_query(&dc_phone_cover_read, &at, sizeof(at), bytes, sizeof(bytes), &len),
		 DC_OK);
	CHECK_EQ(len, 10);
	CHECK_EQ(bytes[9], byte_of(7, 8999));
	at.offset = 9000;
	CHECK_EQ(dc_query(&dc_phone_cover_read, &at, sizeof(at), bytes, sizeof(bytes), &len),
		 DC_OK);
	CHECK_EQ(len, 0);
	at.offset = 9001;
	CHECK_EQ(dc_query(&dc_phone_cover_read, &at, sizeof(at), bytes, sizeof(bytes), &len),
		 DC_EINVAL);
	at = (struct dc_phone_cover_at){ .id = 0 };
	CHECK_EQ(dc_query(&dc_phone_cover_read, &at, sizeof(at), bytes, sizeof(bytes), &len),
		 DC_ENODATA);

	/* The next track's, in the smallest pieces first. The old one is there until it is whole */
	s.cover = 8;
	CHECK_EQ(say(&s), OK);
	for (uint32_t i = 0; i < 3; i++) {
		m = piece(8, i, &size);
		give(m, 8, DC_COVER_MAX, i, 1);
	}
	check_cover(7, 9000);
	/* Somebody looks away for a moment: it goes on where it was */
	m = piece(8, 3, &size);
	follow(false);
	followed(false, OK);
	give(m, 8, DC_COVER_MAX, 3, 1);
	none_asked();
	follow(true);
	followed(true, OK);
	/* The largest there may be */
	(void)give_all(8, DC_COVER_MAX, 4, 4000);
	check_cover(8, DC_COVER_MAX);

	/* Another track in the middle: what is under way is let go, and does not get into the
	 * next */
	s.cover = 9;
	CHECK_EQ(say(&s), OK);
	m = piece(9, 0, &size);
	give(m, 9, 5000, 0, 1000);
	m = piece(9, 1000, &size);
	s.cover = 10;
	CHECK_EQ(say(&s), OK);
	none_asked();
	give(m, 9, 5000, 1000, 1000);
	CHECK_EQ(give_all(10, 3000, 0, 2000), 2);
	check_cover(10, 3000);
	/* The last piece of one that is not wanted any more does not put it in the other's place */
	s.cover = 13;
	CHECK_EQ(say(&s), OK);
	m = piece(13, 0, &size);
	s.cover = 14;
	CHECK_EQ(say(&s), OK);
	give(m, 13, 100, 0, 100);
	m = piece(14, 0, &size);
	check_cover(10, 3000);
	give(m, 14, 100, 0, 100);
	osal_sleep_ms(5);
	check_cover(14, 100);
	/* The phone has moved on already: the state that says so is on its way */
	s.cover = 11;
	CHECK_EQ(say(&s), OK);
	m = piece(11, 0, &size);
	s.cover = 12;
	CHECK_EQ(say(&s), OK);
	answer(m, NOT_FOUND);
	(void)give_all(12, 100, 0, 4000);
	check_cover(12, 100);

	/* A track without one keeps what there was, for one that has it again */
	s.cover = 0;
	CHECK_EQ(say(&s), OK);
	none_asked();
	CHECK_EQ(music_now()->cover, 0);
	s.cover = 12;
	CHECK_EQ(say(&s), OK);
	none_asked();

	/* The next phone has numbers of its own */
	phone_leave();
	CHECK_EQ(cover_now().id, 0);
	CHECK_EQ(cover_now().size, 0);
	at = (struct dc_phone_cover_at){ .id = 12 };
	CHECK_EQ(dc_query(&dc_phone_cover_read, &at, sizeof(at), bytes, sizeof(bytes), &len),
		 DC_ENODATA);
	hello();
	followed(true, OK);
	CHECK_EQ(say(&s), OK);
	(void)give_all(12, 200, 0, 4000);
	check_cover(12, 200);
	phone_leave();
	follow(false);
}

/* What a phone may make of the pieces of a cover */
enum wrong {
	TOO_LARGE,
	EMPTY,
	NOTHING_IN_IT,
	NOTHING_LATER,
	MORE_THAN_ALL,
	GROWS,
	SHRINKS,
	PAST_THE_END,
	MORE_THAN_ASKED,
	NO_SENSE,
	REFUSED,
	SILENT,
	WRONGS
};

static void go_wrong(int how, uint32_t cover)
{
	struct vector_header h = { RESPONSE, OK, MEDIA, READ_COVER, 0 };
	uint32_t size = 0;
	const struct phone_message *m = piece(cover, 0, &size);

	/* These go well at first */
	if (how == NOTHING_LATER || how == GROWS || how == SHRINKS || how == PAST_THE_END) {
		give(m, cover, 2000, 0, 1500);
		m = piece(cover, 1500, &size);
		CHECK_EQ(size, 500);
	}
	if (m == NULL)
		return;
	switch (how) {
	case TOO_LARGE:
		give(m, cover, DC_COVER_MAX + 1, 0, 1000);
		break;
	case EMPTY:
		give(m, cover, 0, 0, 10);
		break;
	case NOTHING_IN_IT:
		give(m, cover, 2000, 0, 0);
		break;
	case NOTHING_LATER:
		give(m, cover, 2000, 1500, 0);
		break;
	case MORE_THAN_ALL:
		give(m, cover, 1000, 0, 1500);
		break;
	case GROWS:
		give(m, cover, 2001, 1500, 500);
		break;
	case SHRINKS:
		give(m, cover, 1000, 1500, 500);
		break;
	case PAST_THE_END:
		give(m, cover, 2000, 1500, 501);
		break;
	case MORE_THAN_ASKED:
		give(m, cover, DC_COVER_MAX, 0, size + 1);
		break;
	case NO_SENSE:
		h.id = m->id;
		phone_send(1, &h, "\x12\x7f\x01", 3);
		break;
	case REFUSED:
		answer(m, BUSY);
		break;
	default:
		/* It says so too late */
		phone_listen(10100);
		give(m, cover, 1000, 0, 1000);
		break;
	}
	osal_sleep_ms(5);
}

void test_media_cover_bad(void)
{
	size_t heap;
	jcp_MediaState s = track(100);

	hello();
	follow(true);
	followed(true, OK);
	CHECK_EQ(say(&s), OK);
	(void)give_all(100, 5000, 0, 4000);
	heap = osal_heap_used();
	for (int how = 0; how < WRONGS; how++) {
		int before = test_failures;

		s.cover = (uint32_t)(how + 1);
		CHECK_EQ(say(&s), OK);
		go_wrong(how, s.cover);
		/* It is let go, and not asked for again */
		none_asked();
		CHECK_EQ(say(&s), OK);
		none_asked();
		/* The one before it is what it was */
		check_cover(100, 5000);
		if (test_failures != before)
			printf("  in %d\n", how);
	}
	/* Somebody who looks again may have it */
	follow(false);
	followed(false, OK);
	follow(true);
	followed(true, OK);
	(void)give_all(s.cover, 1000, 0, 4000);
	check_cover(s.cover, 1000);
	/* So may a phone that has named another one in between */
	s.cover = 200;
	CHECK_EQ(say(&s), OK);
	go_wrong(REFUSED, 200);
	none_asked();
	s.cover = 201;
	CHECK_EQ(say(&s), OK);
	(void)give_all(201, 1000, 0, 4000);
	s.cover = 200;
	CHECK_EQ(say(&s), OK);
	(void)give_all(200, 1000, 0, 4000);
	check_cover(200, 1000);
	CHECK_EQ(osal_heap_used(), heap);
	phone_leave();
	follow(false);
}

/* What a user asks for comes between two pieces, also with a phone that takes one at a time */
void test_media_passes(void)
{
	jcp_MediaState s = track(20);
	const struct phone_message *m;
	uint32_t size = 0;

	phone.max_requests = 1;
	hello();
	follow(true);
	followed(true, OK);
	CHECK_EQ(say(&s), OK);
	m = piece(20, 0, &size);
	ctl(0, DC_MUSIC_NEXT, 0);
	ctl(1, DC_MUSIC_VOLUME, 5);
	none_asked();
	give(m, 20, 20000, 0, size);
	CHECK_EQ(command(OK).action, jcp_MEDIA_ACTION_NEXT);
	CHECK_EQ(command(OK).action, jcp_MEDIA_ACTION_VOLUME);
	CHECK_EQ(status_of(0), DC_OK);
	CHECK_EQ(status_of(1), DC_OK);
	(void)give_all(20, 20000, size, 4000);
	check_cover(20, 20000);
	phone_leave();

	/* With one that takes more it does not even wait for the piece */
	phone.max_requests = 2;
	phone_hello();
	followed(true, OK);
	CHECK_EQ(say(&s), OK);
	m = piece(20, 0, &size);
	ctl(0, DC_MUSIC_NEXT, 0);
	CHECK_EQ(command(OK).action, jcp_MEDIA_ACTION_NEXT);
	CHECK_EQ(status_of(0), DC_OK);
	give(m, 20, 100, 0, 100);
	osal_sleep_ms(5);
	check_cover(20, 100);
	phone_leave();
	follow(false);
}

/* ---------------------------------------------------------------- the end, anywhere */

/* A phone that does all it is asked for, as far as the connection goes */
static void play(void)
{
	jcp_MediaState s = track(30);
	const struct phone_message *m;

	for (int i = 0; i < 40 && link_is_open(&link_janus); i++) {
		if (i % 8 == 1) {
			s.cover = 30 + (uint32_t)i / 16;
			(void)phone_ask(MEDIA, SET_STATE, jcp_MediaState_fields, &s);
		}
		if (i % 5 == 2 && s_status[0] != 1)
			ctl(0, DC_MUSIC_NEXT, 0);
		if (i % 7 == 3 && s_status[1] != 1)
			ctl(1, DC_MUSIC_VOLUME, (uint8_t)i);
		m = phone_request(10);
		if (m == NULL || !link_is_open(&link_janus))
			continue;
		if (m->method == READ_COVER) {
			jcp_ReadCoverRequest r = { 0 };

			CHECK(phone_decode(m, jcp_ReadCoverRequest_fields, &r));
			give(m, r.cover, 3000, r.offset,
			     3000 - r.offset < 700 ? 3000 - r.offset : 700);
		} else {
			answer(m, OK);
		}
	}
}

void test_media_ends(void)
{
	jcp_MediaState s = track(1);
	uint32_t size = 0;
	size_t heap;
	int whole = 0;

	follow(true);
	/* Once to its end, so that all there will ever be is there */
	phone.packet = 100;
	hello();
	play();
	phone_leave();
	heap = osal_heap_used();
	for (int after = 1; whole < 2 && after < 2000; after++) {
		jcp_HelloRequest request;
		jcp_HelloResponse response;

		phone.has_media = true;
		s_status[0] = 0;
		s_status[1] = 0;
		request = phone_hello_request();
		phone_connect();
		link_janus.cut_after = after;
		/* A Hello that the end came into has no answer */
		if (phone_say_hello(&request, &response) == 0)
			play();
		whole += link_is_open(&link_janus);
		link_janus.cut_after = 0;
		phone_leave();
		/* Nothing of it is left, and nobody waits for it */
		CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
		CHECK_EQ(cover_now().id, 0);
		CHECK(s_status[0] != 1 && s_status[1] != 1);
		CHECK_EQ(osal_heap_used(), heap);
	}
	/* At every point there is, up to one past the end */
	CHECK_EQ(whole, 2);

	/* By the watch itself, with everything under way */
	phone_defaults();
	hello();
	(void)asked(FOLLOW);
	ctl(0, DC_MUSIC_NEXT, 0);
	ctl(1, DC_MUSIC_VOLUME, 1);
	ctl(2, DC_MUSIC_VOLUME, 2);
	CHECK(link_leave(&link_janus, LINK_STOPPING));
	CHECK_EQ(phone_ended(100), 8);
	for (int i = 0; i < 3; i++)
		CHECK_EQ(s_status[i], DC_ENODATA);
	/* The next phone finds all of it as new */
	hello();
	followed(true, OK);
	CHECK_EQ(say(&s), OK);
	(void)give_all(1, 2500, 0, 4000);
	check_cover(1, 2500);

	/* It goes in the middle of a cover, and the next one has another by that number */
	s.cover = 2;
	CHECK_EQ(say(&s), OK);
	give(piece(2, 0, &size), 9, 5000, 0, 1000);
	CHECK(piece(2, 1000, &size) != NULL);
	phone_leave();
	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
	CHECK_EQ(cover_now().id, 0);
	hello();
	followed(true, OK);
	CHECK_EQ(say(&s), OK);
	(void)give_all(2, 3000, 0, 4000);
	check_cover(2, 3000);
	phone_leave();
	follow(false);
}

/* ---------------------------------------------------------------- nobody looks */

/*
 * What the service costs while nothing on the watch shows it: an answer to each change that the
 * phone tells of itself. The watch asks for nothing, and between two of them it says nothing
 */
void test_media_unseen(void)
{
	const uint32_t hour = 3600 * 1000;
	jcp_MediaState s = track(1);
	uint32_t sent;

	/* An older app serves none of it: the watch is as it was */
	phone.has_media = false;
	phone_hello();
	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
	ctl(0, DC_MUSIC_PLAY, 0);
	CHECK_EQ(status_of(0), DC_ENODATA);
	phone_leave();

	hello();
	/* Three hours of an album, with a cover for each track and lines nobody has asked for */
	for (uint32_t i = 0; i < 3 * hour / s.duration_ms; i++) {
		s.cover = 1 + i;
		CHECK_EQ(say(&s), OK);
		CHECK_EQ(music_now()->cover, 1 + i);
		CHECK_STR(music_now()->line, "");
		phone_listen(100);
		sent = link_janus.sent;
		osal_sleep_ms(s.duration_ms);
		CHECK_EQ(link_janus.sent, sent);
		none_asked();
	}
	CHECK_EQ(cover_now().id, 0);
	CHECK(phone_event(MEDIA, 0) == NULL);

	/* Somebody has looked, and does no longer: the same again */
	follow(true);
	followed(true, OK);
	(void)give_all(s.cover, 5000, 0, 4000);
	follow(false);
	followed(false, OK);
	s.cover++;
	CHECK_EQ(say(&s), OK);
	phone_listen(100);
	sent = link_janus.sent;
	osal_sleep_ms(hour);
	CHECK_EQ(link_janus.sent, sent);
	none_asked();
	phone_leave();
}

/* ---------------------------------------------------------------- a phone that does odd things */

/* A text of len bytes in a state of its own, which the schema's C types have no room for */
static int say_text(uint32_t field, size_t len)
{
	static uint8_t payload[1200];
	struct vector_header h = { REQUEST, 0, MEDIA, SET_STATE, 0 };
	static uint16_t id = 50000;
	pb_ostream_t out = pb_ostream_from_buffer(payload, sizeof(payload));
	const struct phone_message *m;

	h.id = ++id;
	CHECK(pb_encode_tag(&out, PB_WT_VARINT, 1) &&
	      pb_encode_varint(&out, jcp_MEDIA_STATUS_TRACK));
	CHECK(pb_encode_tag(&out, PB_WT_STRING, field) && pb_encode_varint(&out, len));
	for (size_t i = 0; i < len; i++)
		CHECK(pb_write(&out, (const uint8_t *)"x", 1));
	phone_send(0, &h, payload, out.bytes_written);
	m = phone_answer(h.id, 1000);
	return m == NULL ? -1 : m->status;
}

void test_media_too_long(void)
{
	/* The number of each text in the schema, and its most bytes */
	static const struct {
		uint32_t field;
		size_t most;
	} texts[] = {
		{ jcp_MediaState_title_tag, 95 },
		{ jcp_MediaState_artist_tag, 63 },
		{ jcp_MediaState_player_tag, 31 },
		{ jcp_MediaState_line_tag, 127 },
	};
	jcp_MediaState s = track(0);

	hello();
	for (size_t i = 0; i < DC_ARRAY_SIZE(texts); i++) {
		CHECK_EQ(say_text(texts[i].field, texts[i].most), OK);
		CHECK_EQ(say(&s), OK);
		CHECK_EQ(say_text(texts[i].field, texts[i].most + 1), INVALID);
		CHECK_EQ(say_text(texts[i].field, 1000), INVALID);
		/* Nothing of it is taken */
		CHECK_STR(music_now()->title, s.title);
		CHECK_STR(music_now()->artist, s.artist);
		CHECK_STR(music_now()->player, s.player);
	}
	phone_leave();
	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
}

/* Answers given twice, before they are asked for, to another question and to a phone's before */
void test_media_answers(void)
{
	struct vector_header h = { RESPONSE, OK, MEDIA, COMMAND, 0 };
	jcp_MediaState s = track(60);
	const struct phone_message *m;
	uint32_t size = 0;
	uint16_t first, second;

	hello();
	follow(true);
	followed(true, OK);

	/* A command's comes twice, and says something else then */
	s_answers = 0;
	ctl(0, DC_MUSIC_NEXT, 0);
	m = asked(COMMAND);
	h.id = m != NULL ? m->id : 0;
	answer(m, OK);
	h.status = DENIED;
	phone_send(0, &h, NULL, 0);
	CHECK_EQ(status_of(0), DC_OK);
	CHECK_EQ(s_answers, 1);

	/* A piece again, one that nobody has asked for yet, and one as the answer to a command */
	CHECK_EQ(say(&s), OK);
	m = piece(60, 0, &size);
	first = m != NULL ? m->id : 0;
	give(m, 60, 3000, 0, 1000);
	m = piece(60, 1000, &size);
	second = m != NULL ? m->id : 0;
	give_as(first, 99, 3000, 0, 1000);
	give_as((uint16_t)(second + 1), 99, 3000, 2000, 1000);
	h = (struct vector_header){ RESPONSE, OK, MEDIA, COMMAND, second };
	phone_send(1, &h, NULL, 0);
	none_asked();
	CHECK_EQ(cover_now().id, 0);
	give_as(second, 60, 3000, 1000, 1000);
	give_as(second, 99, 3000, 1000, 1000);
	CHECK_EQ(give_all(60, 3000, 2000, 4000), 1);
	check_cover(60, 3000);

	/* After the watch has ended the session nobody is asked and nothing is taken */
	s.cover = 61;
	CHECK_EQ(say(&s), OK);
	m = piece(61, 0, &size);
	first = m != NULL ? m->id : 0;
	ctl(0, DC_MUSIC_NEXT, 0);
	CHECK(link_leave(&link_janus, LINK_STOPPING));
	give_as(first, 61, 100, 0, 100);
	CHECK_EQ(phone_ended(100), 8);
	CHECK_EQ(s_status[0], DC_ENODATA);
	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
	CHECK_EQ(cover_now().id, 0);

	/* Nor has the next session a place for what the one before asked for */
	hello();
	followed(true, OK);
	give_as(first, 61, 100, 0, 100);
	h = (struct vector_header){ RESPONSE, OK, MEDIA, COMMAND, (uint16_t)(first + 1) };
	phone_send(0, &h, NULL, 0);
	none_asked();
	CHECK_EQ(cover_now().id, 0);
	CHECK_EQ(music_now()->state, DC_MUSIC_NO_PHONE);
	CHECK_EQ(s_answers, 2);
	phone_leave();
	follow(false);
}
