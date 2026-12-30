/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The shared vectors of the link's session, dfu/vectors/session.json, as gen_session.py makes them
 * into C; dfu/vectors/README.md says what each list is for.
 */
#ifndef TESTS_DFU_SESSION_VECTORS_H
#define TESTS_DFU_SESSION_VECTORS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct vector_bytes {
	const uint8_t *p;
	size_t n;
};

struct vector_list {
	const struct vector_bytes *item;
	size_t n;
};

struct vector_pair {
	const char *name;
	uint32_t number;
	struct vector_bytes client_private, watch_private, pair, watch_public;
	struct vector_bytes client_nonce, watch_nonce, secret, commitment, transcript;
	struct vector_bytes key, id, proof, to_watch, to_client;
};

struct vector_resume {
	const char *name;
	struct vector_bytes key, client_nonce, watch_nonce, id, proof, to_watch, to_client;
};

struct vector_seal {
	const char *name;
	struct vector_bytes key;
	uint64_t sequence;
	struct vector_bytes message, sealed;
	uint16_t mtu;
	struct vector_list frames;
};

/* A NULL p in taken is one refused */
struct vector_receive {
	const char *name;
	struct vector_bytes key;
	struct vector_list sealed, taken;
	bool ends;
};

/* The same in whole: nothing came together; the first byte is the category */
struct vector_frames {
	const char *name;
	struct vector_list frames, whole;
};

struct vector_named {
	const char *name;
	struct vector_bytes bytes;
};

enum vector_step_from {
	VECTOR_CLIENT,
	VECTOR_WATCH,
	VECTOR_ALLOWS,
	VECTOR_REFUSES,
	VECTOR_NOTHING
};

struct vector_step {
	enum vector_step_from from;
	struct vector_list frames;
};

struct vector_connection {
	const char *name;
	uint16_t mtu;
	/* What the watch keeps before, NULL p for none */
	struct vector_bytes key;
	struct vector_list watch_random;
	const struct vector_step *steps;
	size_t n_steps;
};

extern const struct vector_pair vector_pair[];
extern const struct vector_resume vector_resume[];
extern const struct vector_seal vector_seal[];
extern const struct vector_receive vector_receive[];
extern const struct vector_frames vector_frames[];
extern const struct vector_named vector_keys_refused[];
extern const struct vector_connection vector_connections[];
extern const size_t vector_pair_count, vector_resume_count, vector_seal_count;
extern const size_t vector_receive_count, vector_frames_count, vector_keys_refused_count;
extern const size_t vector_connections_count;

#endif /* TESTS_DFU_SESSION_VECTORS_H */
