// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The phone, phone.h.
 */
#include "phone.h"

#include "../common/check.h"

#include <pb_decode.h>
#include <pb_encode.h>

#include <string.h>

#define INBOX	  8
#define ANSWER_MS 12000

struct phone_options phone;
struct jcp_packets phone_packets;

static uint8_t s_rx[JCP_CHANNELS][PHONE_MESSAGE_MAX];
static struct {
	bool used;
	uint32_t order;
	struct phone_message m;
} s_inbox[INBOX];
static uint32_t s_order;
static uint16_t s_id;
/* The reason of the watch's CLOSE, or -1 */
static int s_close;

void phone_defaults(void)
{
	phone = (struct phone_options){
		.packet = LINK_PACKET_MAX,
		.major = 1,
		.max_message = PHONE_MESSAGE_MAX,
		.window = 16,
		.max_requests = 4,
		.can_ring = true,
		.credits = true,
		.name = "Test phone",
		.platform = jcp_PLATFORM_DESKTOP,
	};
}

void phone_connect(void)
{
	jcp_packets_init(&phone_packets, s_rx[0], s_rx[1]);
	for (size_t i = 0; i < INBOX; i++)
		s_inbox[i].used = false;
	s_close = -1;
	link_open(&link_janus, phone.packet);
}

void phone_leave(void)
{
	link_drop(&link_janus);
	/* The watch ends the session on its own thread */
	osal_sleep_ms(20);
}

static void keep(const struct jcp_in *in)
{
	size_t at = 0;
	struct phone_message *m;

	CHECK(in->len >= 8);
	if (in->len < 8)
		return;
	/*
	 * One that somebody has asked for, of those the one that was so the longest ago: a test may
	 * still look at the others. The oldest one goes if nobody has asked for any of them
	 */
	for (size_t i = 1; i < INBOX; i++) {
		if (s_inbox[i].used != s_inbox[at].used ? !s_inbox[i].used :
							  s_inbox[i].order < s_inbox[at].order)
			at = i;
	}
	m = &s_inbox[at].m;
	s_inbox[at].used = true;
	s_inbox[at].order = ++s_order;
	m->channel = (uint8_t)in->channel;
	m->kind = in->data[0];
	m->status = in->data[1];
	m->service = (uint16_t)(in->data[2] | in->data[3] << 8);
	m->method = (uint16_t)(in->data[4] | in->data[5] << 8);
	m->id = (uint16_t)(in->data[6] | in->data[7] << 8);
	m->at_ms = osal_time_ms();
	m->order = s_order;
	m->len = in->len - 8;
	memcpy(m->payload, in->data + 8, m->len);
}

void phone_credit(void)
{
	uint8_t credit[JCP_CONTROL_PACKET] = { 0x40, (uint8_t)(phone_packets.rx_next - 1),
					       phone_packets.rx_window };

	phone_packets.rx_uncredited = 0;
	(void)link_put(&link_janus, credit, sizeof(credit));
}

/* Take one packet of the watch: false without one within so many ms */
static bool take(uint32_t timeout_ms)
{
	uint8_t packet[LINK_PACKET_MAX], credit[JCP_CONTROL_PACKET];
	size_t len = link_get(&link_janus, packet, timeout_ms);
	struct jcp_in in = { 0 };

	if (len == 0)
		return false;
	/* Nothing follows a CLOSE */
	CHECK_EQ(s_close, -1);
	switch (jcp_receive(&phone_packets, packet, len, &in)) {
	case JCP_GOT_MESSAGE:
		keep(&in);
		break;
	case JCP_GOT_CLOSE:
		s_close = in.reason;
		return true;
	case JCP_GOT_ERROR:
		printf("  the watch breaks the protocol: %d\n", in.reason);
		CHECK(false);
		return true;
	default:
		break;
	}
	if (phone.credits) {
		len = jcp_credit(&phone_packets, credit);
		if (len != 0 && link_is_open(&link_janus))
			(void)link_put(&link_janus, credit, len);
	}
	return true;
}

void phone_listen(uint32_t ms)
{
	uint32_t start = osal_time_ms(), waited = 0;

	do {
		(void)take(ms - waited);
		waited = osal_time_ms() - start;
	} while (waited < ms);
}

int phone_ended(uint32_t timeout_ms)
{
	uint32_t start = osal_time_ms();

	while (s_close == -1 && link_is_open(&link_janus) && osal_time_ms() - start < timeout_ms)
		(void)take(10);
	/* What was sent before the end comes before it is seen */
	while (take(OSAL_NO_WAIT))
		;
	if (!link_wait_end(&link_janus, 1000))
		return -2;
	/* The next session starts from a watch that has none */
	osal_sleep_ms(20);
	return s_close;
}

void phone_send(unsigned int channel, const struct vector_header *h, const void *payload,
		size_t len)
{
	static uint8_t message[PHONE_MESSAGE_MAX + 8];
	uint8_t packet[LINK_PACKET_MAX];
	int done = -1;

	message[0] = h->kind;
	message[1] = h->status;
	message[2] = (uint8_t)h->service;
	message[3] = (uint8_t)(h->service >> 8);
	message[4] = (uint8_t)h->method;
	message[5] = (uint8_t)(h->method >> 8);
	message[6] = (uint8_t)h->id;
	message[7] = (uint8_t)(h->id >> 8);
	if (len > 0)
		memcpy(message + 8, payload, len);
	jcp_send(&phone_packets, channel, message, 8 + len);
	while (done < 0 && s_close == -1) {
		size_t n = jcp_next(&phone_packets, packet, phone.packet, &done);

		if (n == 0) {
			/* Without credit in time, the watch is stuck */
			if (!take(5000)) {
				CHECK(!link_is_open(&link_janus));
				return;
			}
		} else if (!link_put(&link_janus, packet, n)) {
			return;
		}
	}
}

uint16_t phone_ask(uint16_t service, uint16_t method, const pb_msgdesc_t *fields,
		   const void *payload)
{
	static uint8_t bytes[1024];
	pb_ostream_t out = pb_ostream_from_buffer(bytes, sizeof(bytes));
	struct vector_header h = { REQUEST, 0, service, method, 0 };

	if (++s_id == 0)
		s_id++;
	h.id = s_id;
	if (fields != NULL)
		CHECK(pb_encode(&out, fields, payload));
	phone_send(0, &h, bytes, out.bytes_written);
	return h.id;
}

/* The oldest message that fits: of a kind, with a number or of a service */
static const struct phone_message *find(uint8_t kind, uint16_t id, uint16_t service)
{
	int at = -1;

	for (int i = 0; i < INBOX; i++) {
		const struct phone_message *m = &s_inbox[i].m;

		if (!s_inbox[i].used || m->kind != kind || (kind == RESPONSE && m->id != id) ||
		    (kind == EVENT && m->service != service))
			continue;
		if (at < 0 || s_inbox[i].order < s_inbox[at].order)
			at = i;
	}
	if (at < 0)
		return NULL;
	s_inbox[at].used = false;
	/* It is the last one to be written over */
	s_inbox[at].order = ++s_order;
	return &s_inbox[at].m;
}

static const struct phone_message *wait(uint8_t kind, uint16_t id, uint16_t service,
					uint32_t timeout_ms)
{
	uint32_t start = osal_time_ms();
	const struct phone_message *m;

	for (;;) {
		uint32_t waited = osal_time_ms() - start;

		m = find(kind, id, service);
		if (m != NULL || waited >= timeout_ms || s_close != -1)
			return m;
		if (!take(timeout_ms - waited) && !link_is_open(&link_janus))
			return NULL;
	}
}

const struct phone_message *phone_answer(uint16_t id, uint32_t timeout_ms)
{
	return wait(RESPONSE, id, 0, timeout_ms);
}

const struct phone_message *phone_event(uint16_t service, uint32_t timeout_ms)
{
	return wait(EVENT, 0, service, timeout_ms);
}

const struct phone_message *phone_request(uint32_t timeout_ms)
{
	return wait(REQUEST, 0, 0, timeout_ms);
}

bool phone_decode(const struct phone_message *m, const pb_msgdesc_t *fields, void *out)
{
	pb_istream_t in = pb_istream_from_buffer(m->payload, m->len);

	return pb_decode(&in, fields, out);
}

int phone_call(uint16_t service, uint16_t method, const pb_msgdesc_t *fields, const void *payload,
	       const pb_msgdesc_t *response_fields, void *response)
{
	uint16_t id = phone_ask(service, method, fields, payload);
	const struct phone_message *m = phone_answer(id, ANSWER_MS);

	if (m == NULL)
		return -1;
	CHECK_EQ(m->service, service);
	CHECK_EQ(m->method, method);
	CHECK_EQ(m->channel, 0);
	if (m->status != 0)
		return m->status;
	if (response_fields != NULL)
		CHECK(phone_decode(m, response_fields, response));
	else
		CHECK_EQ(m->len, 0);
	return 0;
}

jcp_HelloRequest phone_hello_request(void)
{
	jcp_HelloRequest r = jcp_HelloRequest_init_zero;

	r.major = phone.major;
	r.has_limits = true;
	r.limits.max_message = phone.max_message;
	r.limits.window = phone.window;
	r.limits.max_requests = phone.max_requests;
	r.has_phone = true;
	r.phone.platform = phone.platform;
	snprintf(r.phone.name, sizeof(r.phone.name), "%s", phone.name);
	snprintf(r.phone.app, sizeof(r.phone.app), "tests");
	if (phone.can_ring)
		r.services[r.services_count++].id = 5;
	if (phone.has_media)
		r.services[r.services_count++].id = 0x11;
	for (pb_size_t i = 0; i < r.services_count; i++)
		r.services[i].version = 1;
	return r;
}

int phone_say_hello(const jcp_HelloRequest *request, jcp_HelloResponse *response)
{
	int status = phone_call(0, 1, jcp_HelloRequest_fields, request, jcp_HelloResponse_fields,
				response);

	if (status != 0)
		return status;
	/* From the next message on */
	phone_packets.tx_window = (uint8_t)response->limits.window;
	phone_packets.rx_window = (uint8_t)request->limits.window;
	phone_packets.rx_max = request->limits.max_message < PHONE_MESSAGE_MAX ?
				       request->limits.max_message :
				       PHONE_MESSAGE_MAX;
	/* What was not due by the first window may be by a smaller one */
	if (phone.credits)
		phone_credit();
	/* The watch has noted that its answer is out */
	osal_sleep_ms(1);
	return 0;
}

void phone_hello(void)
{
	jcp_HelloRequest request = phone_hello_request();
	jcp_HelloResponse response;

	phone_connect();
	CHECK_EQ(phone_say_hello(&request, &response), 0);
}

/* Where the buckets of a page go: size bytes each, of the schema's type fields */
struct bucket_list {
	const pb_msgdesc_t *fields;
	uint8_t *out;
	size_t size, max, count;
};

static bool take_bucket(pb_istream_t *in, const pb_field_iter_t *field, void **arg)
{
	struct bucket_list *list = *arg;

	(void)field;
	if (list->count == list->max ||
	    !pb_decode(in, list->fields, list->out + list->count * list->size))
		return false;
	list->count++;
	return true;
}

bool phone_decode_history(const uint8_t *payload, size_t len, jcp_ReadHistoryResponse *response,
			  jcp_Bucket *out, size_t max, size_t *count)
{
	pb_istream_t in = pb_istream_from_buffer(payload, len);
	struct bucket_list list = { jcp_Bucket_fields, (uint8_t *)out, sizeof(*out), max, 0 };
	bool ok;

	*response = (jcp_ReadHistoryResponse)jcp_ReadHistoryResponse_init_zero;
	response->buckets.funcs.decode = take_bucket;
	response->buckets.arg = &list;
	ok = pb_decode_ex(&in, jcp_ReadHistoryResponse_fields, response, PB_DECODE_NOINIT);
	*count = list.count;
	return ok;
}

bool phone_decode_heart(const uint8_t *payload, size_t len, jcp_ReadHeartHistoryResponse *response,
			jcp_HeartBucket *out, size_t max, size_t *count)
{
	pb_istream_t in = pb_istream_from_buffer(payload, len);
	struct bucket_list list = { jcp_HeartBucket_fields, (uint8_t *)out, sizeof(*out), max, 0 };
	bool ok;

	*response = (jcp_ReadHeartHistoryResponse)jcp_ReadHeartHistoryResponse_init_zero;
	response->buckets.funcs.decode = take_bucket;
	response->buckets.arg = &list;
	ok = pb_decode_ex(&in, jcp_ReadHeartHistoryResponse_fields, response, PB_DECODE_NOINIT);
	*count = list.count;
	return ok;
}
