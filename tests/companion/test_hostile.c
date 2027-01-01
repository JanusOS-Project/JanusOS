// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Phones that are broken or mean harm: whatever they send, the watch goes on, keeps no more memory
 * than before, and has a session for the next one. The numbers are the same in every run.
 */
#include "harness.h"
#include "phone.h"

#include "datacenter/topics/phone.h"

#include <zephyr/kernel.h>

#include <string.h>

/* xorshift32 */
static uint32_t s_random = 0x4a430001;

static uint32_t rnd(uint32_t below)
{
	s_random ^= s_random << 13;
	s_random ^= s_random >> 17;
	s_random ^= s_random << 5;
	return s_random % below;
}

static void fill(uint8_t *out, size_t len)
{
	for (size_t i = 0; i < len; i++)
		out[i] = (uint8_t)rnd(256);
}

static void check_works(void)
{
	jcp_Ping p = { .data = { .size = 3, .bytes = { 1, 2, 3 } } };

	phone_defaults();
	phone_hello();
	CHECK_EQ(phone_call(0, 3, jcp_Ping_fields, &p, jcp_Ping_fields, &p), 0);
	CHECK_EQ(p.data.size, 3);
	phone_leave();
}

/* Bytes that mean nothing, and packets whose first bytes look right */
void test_hostile_bytes(void)
{
	size_t heap;
	int ended = 0;

	check_works();
	heap = osal_heap_used();
	for (int i = 0; i < 1500; i++) {
		int packets = 1 + (int)rnd(12);

		phone_connect();
		for (int k = 0; k < packets && link_is_open(&link_janus); k++) {
			uint8_t packet[LINK_PACKET_MAX];
			size_t len = rnd(i % 3 == 0 ? LINK_PACKET_MAX + 1 : 24);

			fill(packet, len);
			if (i % 2 != 0 && len > 6) {
				/* The number expected, and a length that is not too long */
				packet[0] &= 0x31;
				packet[1] = (uint8_t)k;
				packet[3] &= 1;
				packet[4] = 0;
				packet[5] = 0;
			}
			(void)link_put(&link_janus, packet, len);
			osal_sleep_ms(1);
		}
		ended += !link_is_open(&link_janus);
		link_drop(&link_janus);
		osal_sleep_ms(1);
	}
	/* Most did not get far */
	CHECK(ended > 1000);
	CHECK_EQ(osal_heap_used(), heap);
	check_works();
	CHECK_EQ(osal_heap_used(), heap);
}

/*
 * Whole messages after a proper Hello, with any service, method and payload: each gets its answer
 */
void test_hostile_messages(void)
{
	size_t heap;
	int sessions = 0;
	uint32_t statuses[16] = { 0 };

	check_works();
	heap = osal_heap_used();
	phone_hello();
	for (int i = 0; i < 3000; i++) {
		uint8_t payload[200];
		struct vector_header h = { REQUEST, (uint8_t)rnd(3), (uint16_t)rnd(7),
					   (uint16_t)rnd(6), (uint16_t)(1 + rnd(65535)) };
		const struct phone_message *m;
		size_t len = rnd(4) == 0 ? 0 : rnd(rnd(2) ? sizeof(payload) : 12);

		/* The services have numbers in a row, but for the last one */
		if (rnd(8) == 0)
			h.service = 0x11;
		fill(payload, len);
		/* Now and then something that decodes: small numbers of fields, short lengths */
		for (size_t k = 0; rnd(2) && k + 1 < len; k += 2) {
			payload[k] = (uint8_t)((1 + rnd(5)) << 3 | (rnd(3) == 0 ? 2 : 0));
			payload[k + 1] &= 0x0f;
		}
		if (i % 100 == 99) {
			/* And what is no request: nothing comes back */
			h.kind = (uint8_t)(1 + rnd(255));
			phone_send(rnd(2), &h, payload, len);
			continue;
		}
		phone_send(rnd(2), &h, payload, len);
		m = phone_answer(h.id, 12000);
		CHECK(m != NULL);
		if (m == NULL)
			return;
		CHECK_EQ(m->service, h.service);
		CHECK_EQ(m->method, h.method);
		CHECK(m->status <= 8);
		statuses[m->status & 15]++;
		/* It has been forgotten, as it wished */
		if (h.service == 0 && h.method == 4 && m->status == 0) {
			CHECK_EQ(phone_ended(1000), 7);
			sessions++;
			phone_hello();
		}
	}
	/* All three of what is good, what is not there and what is wrong were among them */
	CHECK(statuses[0] > 100 && statuses[1] > 100 && statuses[2] > 100);
	CHECK(sessions > 0);
	phone_leave();
	osal_sleep_ms(1100);
	CHECK_EQ(osal_heap_used(), heap);
	check_works();
}

/* Answers to what the watch asks: bytes that mean nothing, or a piece of a cover with odd
 * numbers */
void test_hostile_answers(void)
{
	static const struct dc_phone_music_follow on = { .on = 1 }, off = { .on = 0 };
	jcp_MediaState state = { .status = jcp_MEDIA_STATUS_TRACK };
	size_t heap;
	uint32_t asked = 0;

	check_works();
	heap = osal_heap_used();
	for (int i = 0; i < 300; i++) {
		phone.has_media = true;
		phone_hello();
		CHECK_EQ(test_command(&dc_phone_music_follow, &on, sizeof(on)), DC_OK);
		for (int k = 0; k < 8; k++) {
			uint8_t payload[200];
			const struct phone_message *m = phone_request(5);
			struct vector_header h = { RESPONSE, 0, 0, 0, 0 };
			size_t len = rnd(sizeof(payload));

			if (m == NULL) {
				state.cover = 1 + rnd(9);
				CHECK_EQ(phone_call(0x11, 1, jcp_MediaState_fields, &state, NULL,
						    NULL),
					 0);
				continue;
			}
			asked++;
			h.status = (uint8_t)(rnd(8) == 0 ? rnd(256) : 0);
			h.service = m->service;
			h.method = m->method;
			h.id = m->id;
			fill(payload, len);
			/* A total, then bytes whose length may be past the end of the message */
			if (m->method == 4 && rnd(4) != 0 && len > 8) {
				payload[0] = 0x08;
				payload[1] = (uint8_t)(0x80 | payload[1]);
				payload[2] = (uint8_t)rnd(3);
				payload[3] = 0x12;
				payload[4] = (uint8_t)(rnd(3) == 0 ? rnd(128) : (len - 5) & 0x7f);
			}
			phone_send(rnd(2), &h, payload, len);
			osal_sleep_ms(1);
		}
		phone_leave();
	}
	/* It asked for something each time, and went on after what it got */
	CHECK(asked > 600);
	CHECK_EQ(test_command(&dc_phone_music_follow, &off, sizeof(off)), DC_OK);
	/* The companion's thread is done with the command as well */
	osal_sleep_ms(5);
	CHECK_EQ(osal_heap_used(), heap);
	check_works();
}

/* A good conversation with a bit changed here and there */
void test_hostile_bits(void)
{
	size_t heap = osal_heap_used();
	int ended = 0;

	for (int i = 0; i < 400; i++) {
		phone_defaults();
		phone_connect();
		for (size_t v = 0; v < vector_messages_count && link_is_open(&link_janus); v++) {
			const struct vector_whole *w = &vector_messages[v];
			uint8_t packet[LINK_PACKET_MAX] = { 0x30, phone_packets.tx_next };

			if (w->header.kind != REQUEST || w->bytes.len > LINK_PACKET_MAX - 6)
				continue;
			packet[2] = (uint8_t)w->bytes.len;
			memcpy(packet + 6, w->bytes.data, w->bytes.len);
			if (rnd(3) == 0)
				packet[rnd((uint32_t)w->bytes.len + 6)] ^= (uint8_t)(1 << rnd(8));
			phone_packets.tx_next++;
			(void)link_put(&link_janus, packet, w->bytes.len + 6);
			osal_sleep_ms(1);
			/* What it answers is of no interest, but it is not to run out of credit */
			while (link_janus.count > 0) {
				uint8_t out[LINK_PACKET_MAX];

				if (link_get(&link_janus, out, 0) > 2 && out[0] >> 6 == 0)
					(void)link_put(&link_janus, (uint8_t[]){ 0x40, out[1], 8 },
						       3);
			}
		}
		ended += !link_is_open(&link_janus);
		link_drop(&link_janus);
		osal_sleep_ms(1);
	}
	CHECK(ended > 0);
	osal_sleep_ms(1100);
	CHECK_EQ(osal_heap_used(), heap);
	check_works();
}

/* One that takes nothing, and has the watch set up as much as it can */
void test_hostile_silent(void)
{
	/* Service and method */
	static const uint16_t what[][2] = { { 4, 1 }, { 3, 2 }, { 0, 3 }, { 9, 9 } };
	size_t heap = osal_heap_used();

	for (int i = 0; i < 30; i++) {
		phone.window = 1 + rnd(3);
		phone_hello();
		phone.credits = false;
		/* Either too many are waiting at some point, or it goes when it likes */
		for (int k = 0; k < 40 && link_is_open(&link_janus); k++) {
			const uint16_t *w = what[rnd(4)];

			if (phone_packets.tx_flying >= phone_packets.tx_window)
				phone_listen(1);
			if (link_is_open(&link_janus))
				(void)phone_ask(w[0], w[1], NULL, NULL);
		}
		if (link_is_open(&link_janus) && i % 2 != 0)
			phone_leave();
		else
			CHECK_EQ(phone_ended(1000), 9);
		phone_defaults();
	}
	CHECK_EQ(osal_heap_used(), heap);
	check_works();
}

/* A radio that is stuck: the watch's thread waits in it, until the connection ends */
void test_hostile_stuck(void)
{
	size_t heap = osal_heap_used();

	phone.window = 127;
	phone.packet = 20;
	phone_hello();
	/* Nobody takes the packets, but there is credit for all of them */
	for (int i = 0; i < 6; i++) {
		if (link_is_open(&link_janus) && phone_packets.tx_flying < phone_packets.tx_window)
			(void)phone_ask(4, 1, NULL, NULL);
	}
	osal_sleep_ms(100);
	CHECK_EQ(link_janus.count, LINK_PACKETS);
	phone_leave();
	check_works();
	CHECK_EQ(osal_heap_used(), heap);
}

/* ---------------------------------------------------------------- what all of it has used */

static void find_stack(const struct k_thread *thread, void *user)
{
	size_t *left = user;

	if (strcmp(k_thread_name_get((k_tid_t)thread), "companion") == 0)
		CHECK_EQ(k_thread_stack_space_get(thread, left), 0);
}

/* Last: the companion's stack has been through every group before this one */
void test_stack(void)
{
	size_t left = 0;

	k_thread_foreach(find_stack, &left);
	printf("  the companion's stack: %u of %u bytes were never used\n", (unsigned int)left,
	       CONFIG_JANUS_COMPANION_STACK_SIZE);
	/* The endpoint in memory needs less of it than Bluetooth: a kilobyte and a half is its */
	CHECK(left >= 1536);
}
