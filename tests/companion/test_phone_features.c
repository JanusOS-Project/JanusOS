// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the phone can do (docs/architecture/phone-features.md): the features behind the services a
 * phone lists, phone/features in every state, and the gate that keeps a question from a phone
 * without the feature for it.
 */
#include "harness.h"
#include "lines.h"
#include "phone.h"
#include "vectors.h"

#include "companion/companion.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "host/host.h"
#include "janus/session.h"

#include <errno.h>
#include <string.h>

#define OK 0

static struct dc_phone_features features_now(void)
{
	struct dc_phone_features f = { 0 };

	CHECK_EQ(dc_read(&dc_phone_features, &f, sizeof(f)), DC_OK);
	return f;
}

/* The field of a feature, which the topic has in the order of enum companion_feature */
static const struct dc_field *field_of(int feature)
{
	for (size_t i = 0; i < dc_phone_features.nfields; i++) {
		const struct dc_field *f = &dc_phone_features.fields[i];

		if (f->type == DC_U8 && feature-- == 0)
			return f;
	}
	return NULL;
}

/* ---------------------------------------------------------------- what is listed */

/* A version that is high enough, all of the bits, and both in one entry */
void test_features_listed(void)
{
	static const struct jcp_need need = { 9, 3, 0x5 };
	static const struct {
		jcp_ServiceInfo listed[2];
		bool there;
	} cases[] = {
		{ { { 9, 3, 0x5 }, { 1, 1, 0 } }, true },
		{ { { 1, 1, 0 }, { 9, 4, 0xf } }, true },
		{ { { 9, 2, 0x5 }, { 1, 1, 0 } }, false },
		{ { { 9, 0, 0x5 }, { 1, 1, 0 } }, false },
		{ { { 9, 3, 0x4 }, { 1, 1, 0 } }, false },
		{ { { 9, 3, 0x0 }, { 1, 1, 0 } }, false },
		{ { { 9, 3, 0x4 }, { 9, 3, 0x1 } }, false },
		{ { { 9, 2, 0x5 }, { 9, 3, 0x0 } }, false },
		{ { { 8, 3, 0x5 }, { 10, 3, 0x5 } }, false },
		{ { { 0x10009, 3, 0x5 }, { 1, 1, 0 } }, false },
	};

	for (size_t i = 0; i < DC_ARRAY_SIZE(cases); i++) {
		if (jcp_is_listed(&need, cases[i].listed, 2) != cases[i].there) {
			printf("  case %u\n", (unsigned int)i);
			CHECK(false);
		}
	}
	/* Past the end of the list there is nothing */
	CHECK(!jcp_is_listed(&need, cases[1].listed, 1));
	CHECK(!jcp_is_listed(&need, cases[0].listed, 0));
}

/* The firmware's table is the specification's, each question has a feature, each feature a field */
void test_features_table(void)
{
	size_t fields = 0;

	CHECK_EQ(vector_features_count, COMPANION_FEATURES);
	for (size_t i = 0; i < vector_features_count; i++) {
		const struct vector_feature *v = &vector_features[i];

		CHECK_EQ(jcp_needs[v->feature].service, v->service);
		CHECK_EQ(jcp_needs[v->feature].version, v->version);
		CHECK_EQ(jcp_needs[v->feature].bits, v->bits);
		/* 0 is what a phone that says none has */
		CHECK(v->version > 0);
	}
	for (int ask = 0; ask < COMPANION_ASKS; ask++)
		CHECK(host_feature((enum companion_ask)ask) < COMPANION_FEATURES);
	CHECK_EQ(host_feature(COMPANION_ASKS), COMPANION_FEATURES);
	for (size_t i = 0; i < dc_phone_features.nfields; i++)
		fields += dc_phone_features.fields[i].type == DC_U8;
	CHECK_EQ(fields, COMPANION_FEATURES);
	CHECK(dc_field_find(&dc_phone_features, "ring") == field_of(COMPANION_FEATURE_RING));
	CHECK(dc_field_find(&dc_phone_features, "media") == field_of(COMPANION_FEATURE_MEDIA));
}

/* ---------------------------------------------------------------- Hello */

/* Say a whole message to a watch that has just been connected to */
static void say(const struct vector_hello *v)
{
	const uint8_t *d = v->bytes.data;
	const struct vector_header h = { d[0], d[1], (uint16_t)(d[2] | d[3] << 8),
					 (uint16_t)(d[4] | d[5] << 8),
					 (uint16_t)(d[6] | d[7] << 8) };
	const struct phone_message *m;

	phone_connect();
	phone_send(0, &h, d + 8, v->bytes.len - 8);
	m = phone_answer(h.id, 1000);
	CHECK(m != NULL && m->status == OK);
	osal_sleep_ms(1);
}

void test_features_vectors(void)
{
	CHECK(vector_hellos_count > 10);
	for (size_t i = 0; i < vector_hellos_count; i++) {
		const struct vector_hello *v = &vector_hellos[i];
		struct dc_phone_features now;
		int before = test_failures;
		uint8_t missing = 0;

		say(v);
		now = features_now();
		for (int f = 0; f < COMPANION_FEATURES; f++) {
			/* What a computer cannot have is a ringer */
			bool never = f == COMPANION_FEATURE_RING &&
				     v->platform == jcp_PLATFORM_DESKTOP;
			uint8_t want = v->features & 1u << f ? DC_FEATURE_READY :
				       never		     ? DC_FEATURE_NEVER :
							       DC_FEATURE_MISSING;

			CHECK_EQ(((const uint8_t *)&now)[field_of(f)->offset], want);
			missing |= want == DC_FEATURE_MISSING;
		}
		CHECK_EQ(now.update, missing);
		phone_leave();
		if (test_failures != before)
			printf("  in \"%s\"\n", v->name);
	}
}

/* ---------------------------------------------------------------- the topic */

static void check_ring(uint8_t ring, uint8_t update)
{
	struct dc_phone_features now = features_now();

	CHECK_EQ(now.ring, ring);
	CHECK_EQ(now.update, update);
}

static void check_media(uint8_t media, uint8_t update)
{
	struct dc_phone_features now = features_now();

	CHECK_EQ(now.media, media);
	CHECK_EQ(now.update, update);
}

void test_features_states(void)
{
	jcp_HelloRequest request;
	jcp_HelloResponse response;

	link_set_known(false);
	check_ring(DC_FEATURE_UNPAIRED, 0);
	check_media(DC_FEATURE_UNPAIRED, 0);
	link_set_known(true);
	check_ring(DC_FEATURE_AWAY, 0);
	check_media(DC_FEATURE_AWAY, 0);
	/* Connected is not enough: the phone has said nothing yet */
	phone.platform = jcp_PLATFORM_ANDROID;
	phone.has_media = true;
	request = phone_hello_request();
	phone_connect();
	osal_sleep_ms(20);
	check_ring(DC_FEATURE_AWAY, 0);
	CHECK_EQ(phone_say_hello(&request, &response), OK);
	check_ring(DC_FEATURE_READY, 0);
	check_media(DC_FEATURE_READY, 0);
	phone_leave();
	check_ring(DC_FEATURE_AWAY, 0);
	check_media(DC_FEATURE_AWAY, 0);

	/* A newer app may have it, also on a platform nothing is known of */
	phone.can_ring = false;
	phone_hello();
	check_ring(DC_FEATURE_MISSING, 1);
	phone_leave();
	check_ring(DC_FEATURE_AWAY, 0);
	phone.platform = (jcp_Platform)99;
	phone_hello();
	check_ring(DC_FEATURE_MISSING, 1);
	phone_leave();
	/* A computer never will, unless it says that it does */
	phone.platform = jcp_PLATFORM_DESKTOP;
	phone_hello();
	check_ring(DC_FEATURE_NEVER, 0);
	phone_leave();
	phone.can_ring = true;
	phone_hello();
	check_ring(DC_FEATURE_READY, 0);
	phone_leave();
	/* It may have music, so an app for it may too. One missing is enough for the update */
	phone.has_media = false;
	phone_hello();
	check_ring(DC_FEATURE_READY, 1);
	check_media(DC_FEATURE_MISSING, 1);

	/* The watch forgets it while it is there */
	link_set_known(false);
	phone_leave();
	check_ring(DC_FEATURE_UNPAIRED, 0);
	link_set_known(true);
}

/* Two phones at once, one on the protocol in lines: the better one counts */
void test_features_sessions(void)
{
	link_open(&link_lines, 64);
	CHECK(link_put(&link_lines, "steps\n", 6));
	osal_sleep_ms(20);
	check_ring(DC_FEATURE_NEVER, 0);
	check_media(DC_FEATURE_NEVER, 0);
	phone.can_ring = false;
	phone.platform = jcp_PLATFORM_ANDROID;
	phone_hello();
	check_ring(DC_FEATURE_MISSING, 1);
	check_media(DC_FEATURE_MISSING, 1);
	phone_leave();
	check_ring(DC_FEATURE_NEVER, 0);
	phone.can_ring = true;
	phone.has_media = true;
	phone_hello();
	check_ring(DC_FEATURE_READY, 0);
	link_drop(&link_lines);
	osal_sleep_ms(20);
	check_ring(DC_FEATURE_READY, 0);
	phone_leave();
	check_ring(DC_FEATURE_AWAY, 0);
}

/* ---------------------------------------------------------------- the gate */

static int s_asked, s_answers, s_answer;

static void on_answer(const struct companion_answer *answer, void *user)
{
	CHECK(user == &s_asked);
	s_answers++;
	s_answer = answer->rc;
}

/* On the companion's thread, as a feature asks */
static void ask_work(void *arg)
{
	static uint8_t piece[16];
	struct companion_request request = { .ask = *(const enum companion_ask *)arg };
	size_t count;
	struct companion_session *s = host_sessions(&count);

	switch (request.ask) {
	case COMPANION_RING:
		request.ring.seconds = 7;
		break;
	case COMPANION_MEDIA:
		request.media.action = COMPANION_MEDIA_NEXT;
		break;
	case COMPANION_FOLLOW:
		request.follow.on = true;
		break;
	case COMPANION_COVER:
		request.cover.cover = 1;
		request.cover.into = piece;
		request.cover.size = sizeof(piece);
		break;
	case COMPANION_ASKS:
		break;
	}
	s_asked = host_ask(&s[0], &request, on_answer, &s_asked);
}

static int ask(enum companion_ask what)
{
	osal_work_t work = osal_work_create(host_q(), ask_work, &what);

	s_asked = 1;
	s_answers = 0;
	CHECK(work != NULL);
	osal_work_submit(work);
	osal_sleep_ms(5);
	osal_work_delete(work);
	return s_asked;
}

void test_features_gate(void)
{
	const struct phone_message *m;

	for (int i = 0; i < COMPANION_ASKS; i++) {
		enum companion_ask what = (enum companion_ask)i;

		phone_defaults();
		CHECK_EQ(ask(what), -ENOTCONN);
		phone_connect();
		osal_sleep_ms(20);
		CHECK_EQ(ask(what), -ENOTCONN);
		phone_leave();

		/* Not a word to a phone that lists only the others, and no answer either */
		phone.can_ring = host_feature(what) != COMPANION_FEATURE_RING;
		phone.has_media = host_feature(what) != COMPANION_FEATURE_MEDIA;
		phone_hello();
		CHECK_EQ(ask(what), -ENOTSUP);
		CHECK(phone_request(200) == NULL);
		phone_leave();
		CHECK_EQ(s_answers, 0);

		/* One answer, with the session's end if the phone gives none */
		phone.can_ring = !phone.can_ring;
		phone.has_media = !phone.has_media;
		phone_hello();
		CHECK_EQ(ask(what), 0);
		m = phone_request(200);
		CHECK(m != NULL && m->service == jcp_needs[host_feature(what)].service);
		CHECK_EQ(s_answers, 0);
		phone_leave();
		CHECK_EQ(s_answers, 1);
		CHECK_EQ(s_answer, -ENOTCONN);
	}
	/* Nothing is asked that is no question */
	phone_defaults();
	phone_hello();
	CHECK_EQ(ask(COMPANION_ASKS), -ENOTSUP);
	phone_leave();
	CHECK_EQ(host_status(-ENOTSUP), DC_ENODATA);
	CHECK_EQ(host_status(-ENOTCONN), DC_ENODATA);
}
