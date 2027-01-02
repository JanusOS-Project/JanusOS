/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The phone's side of the Janus Companion Protocol, for the tests: it speaks the packets as the
 * firmware does (companion/janus/packet.h, which the vectors check), and says what the test has it
 * say. One phone at a time, on the runner's thread.
 */
#ifndef TESTS_COMPANION_PHONE_H
#define TESTS_COMPANION_PHONE_H

#include "link.h"
#include "vectors.h"

#include "janus/packet.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Longest message this phone takes, more than the watch sends */
#define PHONE_MESSAGE_MAX 4096

enum {
	REQUEST,
	RESPONSE,
	EVENT
};

/* A message from the watch */
struct phone_message {
	uint8_t channel, kind, status;
	uint16_t service, method, id;
	/* When its last packet was taken, and which one it is of all */
	uint32_t at_ms, order;
	size_t len;
	uint8_t payload[PHONE_MESSAGE_MAX];
};

/* What the phone is like. Set after phone_defaults(), before phone_hello() */
struct phone_options {
	uint16_t packet;
	uint32_t major, max_message, window, max_requests;
	bool can_ring;
	/* It serves media */
	bool has_media;
	/* Whether it gives credit */
	bool credits;
	const char *name;
	jcp_Platform platform;
};
extern struct phone_options phone;
/* Packets as the protocol has them on the phone's side, for tests that send odd ones */
extern struct jcp_packets phone_packets;

void phone_defaults(void);
/* Subscribe to the watch, without a word */
void phone_connect(void);
/* The same, and introduce itself */
void phone_hello(void);
/* What it would say; and wait for the answer: its status */
jcp_HelloRequest phone_hello_request(void);
int phone_say_hello(const jcp_HelloRequest *request, jcp_HelloResponse *response);
/* Leave, without a word */
void phone_leave(void);

/* Send a request, fields NULL for one without payload: its number. On channel 0 */
uint16_t phone_ask(uint16_t service, uint16_t method, const pb_msgdesc_t *fields,
		   const void *payload);
/* Send any message, in packets, as the watch gives credit */
void phone_send(unsigned int channel, const struct vector_header *h, const void *payload,
		size_t len);

/*
 * The next message of the watch that is a response to id, an event of a service, or a request,
 * within so many ms; NULL without one. Others stay for later. Valid until the next but seven.
 */
const struct phone_message *phone_answer(uint16_t id, uint32_t timeout_ms);
const struct phone_message *phone_event(uint16_t service, uint32_t timeout_ms);
const struct phone_message *phone_request(uint32_t timeout_ms);

/* Ask and wait: the status, with the payload in response if that is OK; -1 without an answer */
int phone_call(uint16_t service, uint16_t method, const pb_msgdesc_t *fields, const void *payload,
	       const pb_msgdesc_t *response_fields, void *response);
/* Decode a message's payload */
bool phone_decode(const struct phone_message *m, const pb_msgdesc_t *fields, void *out);

/* A page of history: at most max buckets go to out */
bool phone_decode_history(const uint8_t *payload, size_t len, jcp_ReadHistoryResponse *response,
			  jcp_Bucket *out, size_t max, size_t *count);

/* A page of the heart rate's, the same way */
bool phone_decode_heart(const uint8_t *payload, size_t len, jcp_ReadHeartHistoryResponse *response,
			jcp_HeartBucket *out, size_t max, size_t *count);

/* Credit for everything taken so far, due or not */
void phone_credit(void);
/* Take what the watch sends for so many ms */
void phone_listen(uint32_t ms);
/*
 * Wait for the watch to end the session: the reason of its CLOSE, or -1 without one, or -2 if it
 * goes on
 */
int phone_ended(uint32_t timeout_ms);

#endif /* TESTS_COMPANION_PHONE_H */
