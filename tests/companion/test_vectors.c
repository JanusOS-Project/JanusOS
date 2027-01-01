// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The conformance vectors, companion/vectors/: the packets through the firmware's packet layer,
 * and the messages through the schemas as the firmware has them. And what the vectors leave out of
 * the packets: every size of packet with messages of every length around it.
 */
#include "harness.h"
#include "phone.h"
#include "vectors.h"

#include "janus/packet.h"

#include <pb_decode.h>
#include <pb_encode.h>

#include <string.h>

#define MAX PHONE_MESSAGE_MAX

static uint8_t s_a[MAX], s_b[MAX], s_out[2][MAX];

static bool same(const struct vector_bytes *v, const void *data, size_t len)
{
	return v->len == len && (len == 0 || memcmp(v->data, data, len) == 0);
}

static void receive_one(const struct vector_receive *v)
{
	size_t messages = 0, credits = 0;
	int close = -1;
	bool received = false;
	struct jcp_packets p;

	jcp_packets_init(&p, s_a, s_b);
	p.rx_window = v->window;
	p.rx_max = v->max_message;
	p.rx_next = v->next;
	for (size_t i = 0; i < v->packet_count; i++) {
		uint8_t credit[JCP_CONTROL_PACKET];
		struct jcp_in in = { 0 };
		size_t len;
		enum jcp_got got;

		CHECK_EQ(close, -1);
		got = jcp_receive(&p, v->packets[i].data, v->packets[i].len, &in);
		if (got == JCP_GOT_CLOSE || got == JCP_GOT_ERROR) {
			close = in.reason;
			received = got == JCP_GOT_CLOSE;
			continue;
		}
		if (got == JCP_GOT_MESSAGE) {
			CHECK(messages < v->message_count);
			if (messages < v->message_count) {
				CHECK_EQ(in.channel, v->messages[messages].channel);
				CHECK(same(&v->messages[messages].bytes, in.data, in.len));
			}
			messages++;
		}
		len = jcp_credit(&p, credit);
		if (len != 0) {
			CHECK(credits < v->credit_count);
			if (credits < v->credit_count) {
				CHECK_EQ(i, v->credits[credits].after);
				CHECK(same(&v->credits[credits].bytes, credit, len));
			}
			credits++;
		}
	}
	CHECK_EQ(messages, v->message_count);
	CHECK_EQ(credits, v->credit_count);
	CHECK_EQ(close, v->close);
	CHECK_EQ(received, v->received);
}

void test_vectors_receive(void)
{
	CHECK(vector_receives_count > 0);
	for (size_t i = 0; i < vector_receives_count; i++) {
		int before = test_failures;

		receive_one(&vector_receives[i]);
		if (test_failures != before)
			printf("  in \"%s\"\n", vector_receives[i].name);
	}
}

/* Give each free channel the next message queued for it */
static void queue_next(struct jcp_packets *p, const struct vector_send *v, size_t next[2])
{
	for (unsigned int c = 0; c < JCP_CHANNELS; c++) {
		while (next[c] < v->queue_count && v->queue[next[c]].channel != c)
			next[c]++;
		if (next[c] < v->queue_count && jcp_is_free(p, c)) {
			jcp_send(p, c, v->queue[next[c]].bytes.data, v->queue[next[c]].bytes.len);
			next[c]++;
		}
	}
}

static void send_one(const struct vector_send *v)
{
	size_t next[2] = { 0, 0 };
	struct jcp_packets p;
	uint8_t packet[512];
	int done;

	jcp_packets_init(&p, s_a, s_b);
	p.tx_window = v->window;
	for (size_t i = 0; i < v->step_count; i++) {
		const struct vector_step *s = &v->steps[i];
		size_t count = 0, len;

		if (s->credit.len > 0) {
			struct jcp_in in = { 0 };
			enum jcp_got got = jcp_receive(&p, s->credit.data, s->credit.len, &in);

			if (got == JCP_GOT_ERROR) {
				CHECK_EQ(i, v->step_count - 1);
				CHECK_EQ(in.reason, v->close);
				return;
			}
			CHECK_EQ(got, JCP_GOT_CREDIT);
		}
		for (;;) {
			queue_next(&p, v, next);
			len = jcp_next(&p, packet, v->packet_size, &done);
			if (len == 0)
				break;
			CHECK(count < s->packet_count);
			if (count < s->packet_count)
				CHECK(same(&s->packets[count], packet, len));
			count++;
		}
		CHECK_EQ(count, s->packet_count);
	}
	CHECK_EQ(v->close, -1);
}

void test_vectors_send(void)
{
	CHECK(vector_sends_count > 0);
	for (size_t i = 0; i < vector_sends_count; i++) {
		int before = test_failures;

		send_one(&vector_sends[i]);
		if (test_failures != before)
			printf("  in \"%s\"\n", vector_sends[i].name);
	}
}

/* One value of any type of the schemas, but for a history's */
static union {
	uint64_t align;
	uint8_t bytes[1024];
} s_value;

static bool encode(const pb_msgdesc_t *type, const void *value, uint8_t *out, size_t *len)
{
	pb_ostream_t stream = pb_ostream_from_buffer(out, MAX);
	bool ok = pb_encode(&stream, type, value);

	*len = stream.bytes_written;
	return ok;
}

/* The payload decodes to the value: nanopb writes both the same, so equal bytes are equal values */
static void check_value(const struct vector_payload *want, const uint8_t *data, size_t len)
{
	size_t a = 0, b = 0;
	pb_istream_t in = pb_istream_from_buffer(data, len);

	CHECK(want->size <= sizeof(s_value));
	CHECK(pb_decode(&in, want->type, &s_value));
	CHECK(encode(want->type, &s_value, s_a, &a));
	CHECK(encode(want->type, want->value, s_b, &b));
	CHECK_EQ(a, b);
	CHECK(memcmp(s_a, s_b, a) == 0);
	/* And what is written of it decodes to it */
	in = pb_istream_from_buffer(s_b, b);
	memset(&s_value, 0xa5, sizeof(s_value));
	CHECK(pb_decode(&in, want->type, &s_value));
	CHECK(encode(want->type, &s_value, s_out[0], &a));
	CHECK_EQ(a, b);
	CHECK(memcmp(s_out[0], s_b, a) == 0);
}

static void check_history(const struct vector_history *want, const uint8_t *data, size_t len)
{
	jcp_ReadHistoryResponse got;
	jcp_Bucket buckets[4];
	size_t count;

	CHECK(phone_decode_history(data, len, &got, buckets, 4, &count));
	CHECK_EQ(got.history_id, want->response.history_id);
	CHECK_EQ(got.bucket_s, want->response.bucket_s);
	CHECK_EQ(got.covered_until, want->response.covered_until);
	CHECK_EQ(got.next, want->response.next);
	CHECK_EQ(got.more, want->response.more);
	CHECK_EQ(count, want->bucket_count);
	for (size_t i = 0; i < count && i < want->bucket_count; i++) {
		CHECK_EQ(buckets[i].start, want->buckets[i].start);
		CHECK_EQ(buckets[i].steps, want->buckets[i].steps);
		CHECK_EQ(buckets[i].utc_offset_min, want->buckets[i].utc_offset_min);
	}
}

static void check_heart(const struct vector_heart *want, const uint8_t *data, size_t len)
{
	jcp_ReadHeartHistoryResponse got;
	jcp_HeartBucket buckets[4];
	size_t count;

	CHECK(phone_decode_heart(data, len, &got, buckets, 4, &count));
	CHECK_EQ(got.history_id, want->response.history_id);
	CHECK_EQ(got.bucket_s, want->response.bucket_s);
	CHECK_EQ(got.covered_until, want->response.covered_until);
	CHECK_EQ(got.next, want->response.next);
	CHECK_EQ(got.more, want->response.more);
	CHECK_EQ(got.resting_count, want->response.resting_count);
	for (size_t i = 0; i < got.resting_count && i < want->response.resting_count; i++) {
		CHECK_EQ(got.resting[i].day, want->response.resting[i].day);
		CHECK_EQ(got.resting[i].bpm, want->response.resting[i].bpm);
	}
	CHECK_EQ(count, want->bucket_count);
	for (size_t i = 0; i < count && i < want->bucket_count; i++) {
		const jcp_HeartBucket *a = &buckets[i], *b = &want->buckets[i];

		CHECK_EQ(a->start, b->start);
		CHECK_EQ(a->utc_offset_min, b->utc_offset_min);
		CHECK_EQ(a->low, b->low);
		CHECK_EQ(a->high, b->high);
		CHECK_EQ(a->mean, b->mean);
		CHECK_EQ(a->count, b->count);
		CHECK_EQ(a->has_resting, b->has_resting);
		CHECK_EQ(a->resting, b->resting);
	}
}

/* A piece's bytes are not kept in the message's struct but go where they belong */
static bool take_data(pb_istream_t *in, const pb_field_iter_t *field, void **arg)
{
	size_t *len = *arg;

	(void)field;
	*len = in->bytes_left;
	return *len <= sizeof(s_a) && pb_read(in, s_a, *len);
}

static void check_cover(const struct vector_cover *want, const uint8_t *data, size_t len)
{
	pb_istream_t in = pb_istream_from_buffer(data, len);
	jcp_ReadCoverResponse got = jcp_ReadCoverResponse_init_zero;
	size_t bytes = 0;

	got.data.funcs.decode = take_data;
	got.data.arg = &bytes;
	CHECK(pb_decode_ex(&in, jcp_ReadCoverResponse_fields, &got, PB_DECODE_NOINIT));
	CHECK_EQ(got.total, want->total);
	CHECK(same(&want->data, s_a, bytes));
}

void test_vectors_messages(void)
{
	CHECK(vector_messages_count > 0);
	for (size_t i = 0; i < vector_messages_count; i++) {
		const struct vector_whole *v = &vector_messages[i];
		const uint8_t *d = v->bytes.data;
		int before = test_failures;

		CHECK(v->bytes.len >= 8);
		CHECK_EQ(d[0], v->header.kind);
		CHECK_EQ(d[1], v->header.status);
		CHECK_EQ(d[2] | d[3] << 8, v->header.service);
		CHECK_EQ(d[4] | d[5] << 8, v->header.method);
		CHECK_EQ(d[6] | d[7] << 8, v->header.id);
		if (v->payload.type != NULL)
			check_value(&v->payload, d + 8, v->bytes.len - 8);
		else if (v->payload.history != NULL)
			check_history(v->payload.history, d + 8, v->bytes.len - 8);
		else if (v->payload.heart != NULL)
			check_heart(v->payload.heart, d + 8, v->bytes.len - 8);
		else if (v->payload.cover != NULL)
			check_cover(v->payload.cover, d + 8, v->bytes.len - 8);
		else
			CHECK_EQ(v->bytes.len, 8);
		if (test_failures != before)
			printf("  in \"%s\"\n", v->name);
	}
}

void test_vectors_odd(void)
{
	CHECK(vector_odds_count > 0);
	for (size_t i = 0; i < vector_odds_count; i++) {
		const struct vector_odd *v = &vector_odds[i];
		int before = test_failures;

		if (v->payload.type == NULL) {
			pb_istream_t in = pb_istream_from_buffer(v->bytes.data, v->bytes.len);

			CHECK(!pb_decode(&in, v->type, &s_value));
		} else if (strcmp(v->name, "an enum value of a later version") == 0) {
			pb_istream_t in = pb_istream_from_buffer(v->bytes.data, v->bytes.len);
			jcp_Battery battery;

			/* nanopb hands the number on: who uses it takes it for unknown (core.c) */
			CHECK(pb_decode(&in, v->type, &battery));
			CHECK((int)battery.state > (int)_jcp_ChargeState_MAX);
			CHECK_EQ(battery.percent, 50);
		} else {
			check_value(&v->payload, v->bytes.data, v->bytes.len);
		}
		if (test_failures != before)
			printf("  in \"%s\"\n", v->name);
	}
}

/* ---------------------------------------------------------------- packets of every size */

/* Message lengths that end around the ends of the packets, with two channels at once */
void test_packets_sizes(void)
{
	static struct jcp_packets watch, other;
	static uint8_t rx[2][MAX];
	uint32_t packets = 0;

	for (size_t size = JCP_PACKET_MIN; size <= 512; size++) {
		jcp_packets_init(&watch, s_a, s_b);
		jcp_packets_init(&other, rx[0], rx[1]);
		for (int turn = 0; turn < 7; turn++) {
			size_t lengths[2] = { size - 6 + (size_t)turn - 3,
					      2 * size - 8 + (size_t)turn - 3 };
			bool got[2] = { false, false };

			for (unsigned int c = 0; c < 2; c++) {
				for (size_t i = 0; i < lengths[c]; i++)
					s_out[c][i] = (uint8_t)(i * 7 + size + c);
				jcp_send(&watch, c, s_out[c], lengths[c]);
			}
			while (!got[0] || !got[1]) {
				uint8_t packet[512], credit[JCP_CONTROL_PACKET];
				struct jcp_in in = { 0 };
				size_t len, n;
				enum jcp_got what;
				int done;

				len = jcp_next(&watch, packet, size, &done);
				if (len == 0 || len > size) {
					CHECK(false);
					return;
				}
				packets++;
				what = jcp_receive(&other, packet, len, &in);
				CHECK(what == JCP_GOT_PART || what == JCP_GOT_MESSAGE);
				CHECK_EQ(done >= 0, what == JCP_GOT_MESSAGE);
				if (what == JCP_GOT_MESSAGE) {
					CHECK_EQ(in.channel, done);
					CHECK_EQ(in.len, lengths[in.channel]);
					CHECK(memcmp(in.data, s_out[in.channel], in.len) == 0);
					got[in.channel] = true;
				}
				n = jcp_credit(&other, credit);
				if (n != 0)
					CHECK_EQ(jcp_receive(&watch, credit, n, &in),
						 JCP_GOT_CREDIT);
			}
		}
	}
	/* Their numbers have gone round many times */
	CHECK(packets > 10000);
}
