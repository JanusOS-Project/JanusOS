/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The conformance vectors (companion/vectors/README.md) as gen_vectors.py makes them C.
 */
#ifndef TESTS_COMPANION_VECTORS_H
#define TESTS_COMPANION_VECTORS_H

#include "companion/protocol.h"
#include "janus/companion/v1/activity.pb.h"
#include "janus/companion/v1/core.pb.h"
#include "janus/companion/v1/device.pb.h"
#include "janus/companion/v1/media.pb.h"
#include "janus/companion/v1/phone.pb.h"
#include "janus/companion/v1/settings.pb.h"
#include "janus/companion/v1/time.pb.h"
#include "janus/companion/v1/update.pb.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct vector_bytes {
	const uint8_t *data;
	size_t len;
};

struct vector_message {
	uint8_t channel;
	struct vector_bytes bytes;
};

struct vector_credit {
	size_t after;
	struct vector_bytes bytes;
};

struct vector_receive {
	const char *name;
	uint8_t window, next;
	uint32_t max_message;
	const struct vector_bytes *packets;
	size_t packet_count;
	const struct vector_message *messages;
	size_t message_count;
	const struct vector_credit *credits;
	size_t credit_count;
	/* The reason, or -1; and whether it came from the other side */
	int close;
	bool received;
};

struct vector_step {
	/* None in the first step */
	struct vector_bytes credit;
	const struct vector_bytes *packets;
	size_t packet_count;
};

struct vector_send {
	const char *name;
	size_t packet_size;
	uint8_t window;
	const struct vector_message *queue;
	size_t queue_count;
	const struct vector_step *steps;
	size_t step_count;
	int close;
	bool received;
};

struct vector_header {
	uint8_t kind, status;
	uint16_t service, method, id;
};

struct vector_history {
	jcp_ReadHistoryResponse response;
	const jcp_Bucket *buckets;
	size_t bucket_count;
};

struct vector_heart {
	jcp_ReadHeartHistoryResponse response;
	const jcp_HeartBucket *buckets;
	size_t bucket_count;
};

struct vector_cover {
	uint32_t total;
	struct vector_bytes data;
};

/*
 * A payload's value: of a type of size bytes, or a history of the steps or the heart rate, or a
 * piece of a cover, or none
 */
struct vector_payload {
	const pb_msgdesc_t *type;
	size_t size;
	const void *value;
	const struct vector_history *history;
	const struct vector_heart *heart;
	const struct vector_cover *cover;
};

struct vector_whole {
	const char *name;
	struct vector_header header;
	struct vector_bytes bytes;
	struct vector_payload payload;
};

struct vector_odd {
	const char *name;
	const pb_msgdesc_t *type;
	struct vector_bytes bytes;
	/* Without a type: it is not to decode */
	struct vector_payload payload;
};

/* A row of the features table */
struct vector_feature {
	enum companion_feature feature;
	uint16_t service;
	uint32_t version, bits;
};

struct vector_hello {
	const char *name;
	/* The whole message */
	struct vector_bytes bytes;
	/* A set of enum companion_feature */
	unsigned int features;
	jcp_Platform platform;
};

extern const struct vector_feature vector_features[];
extern const size_t vector_features_count;
extern const struct vector_hello vector_hellos[];
extern const size_t vector_hellos_count;
extern const struct vector_receive vector_receives[];
extern const size_t vector_receives_count;
extern const struct vector_send vector_sends[];
extern const size_t vector_sends_count;
extern const struct vector_whole vector_messages[];
extern const size_t vector_messages_count;
extern const struct vector_odd vector_odds[];
extern const size_t vector_odds_count;

#endif /* TESTS_COMPANION_VECTORS_H */
