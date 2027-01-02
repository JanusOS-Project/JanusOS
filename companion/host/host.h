/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the host and the features share, inside companion/host and companion/feature only: a
 * protocol sees neither of it.
 */
#ifndef COMPANION_HOST_HOST_H
#define COMPANION_HOST_HOST_H

#include "companion/protocol.h"

#include "datacenter/datacenter.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Protocols at most, each with its endpoint and one session */
#define SESSIONS_MAX 2

/* The topics a session may hear of, feature/watch.c */
#define WATCH_TOPICS 14

/* What became of host_ask() */
typedef void (*host_answer_fn)(const struct companion_answer *answer, void *user);

/* One protocol on its endpoint, and its session while there is one */
struct companion_session {
	const struct companion_protocol *proto;
	const struct link_endpoint *endpoint;

	/*
	 * What the endpoint's threads leave for the companion's, under lock: the peer that listens,
	 * and its packets, each behind its length in two bytes, in a ring
	 */
	osal_mutex_t lock;
	bool open;
	/* How often a peer has begun to listen: another number, another session */
	uint32_t opens;
	uint32_t peer;
	uint16_t packet;
	uint8_t *ring;
	size_t size, head, used;
	/* The link is about to end the connection, and why */
	bool leaving;
	enum companion_end why;

	/*
	 * On the companion's thread. live from opened() to closed(), with this peer, of that open
	 */
	osal_work_t input, wake;
	void *data;
	bool live;
	/* Nothing is sent or passed on any more, the endpoint has been told to end it */
	bool ending;
	uint32_t live_peer, live_open;

	/* The phone, once it has introduced itself */
	bool introduced;
	uint8_t platform;
	/* A set of enum companion_feature */
	unsigned int features;
	char name[32];

	/* companion_session_watch() */
	dc_sub_t subs[WATCH_TOPICS];

	/* What the phone was asked for. answered is NULL if the place is free */
	struct {
		host_answer_fn answered;
		void *user;
		uint32_t token;
	} asked[COMPANION_REQUESTS_MAX];
};

/* The companion's thread as a work queue and as an executor */
osal_workq_t host_q(void);
dc_exec_t host_exec(void);
/* Each protocol's, in the order they were started; count is SESSIONS_MAX at most */
struct companion_session *host_sessions(size_t *count);

/* The feature that a phone needs to be asked for this; COMPANION_FEATURES for no question */
enum companion_feature host_feature(enum companion_ask ask);
/*
 * Ask the session's phone, the only way to have a phone do something. answered is called once,
 * later, on the companion's thread: also when the session ends, with -ENOTCONN. 0, or a negative
 * errno if it is not asked, and then no answer comes: -ENOTCONN without a session, -ENOTSUP if the
 * phone does not have the feature, -EBUSY if too much waits already
 */
int host_ask(struct companion_session *s, const struct companion_request *request,
	     host_answer_fn answered, void *user);
/* The status of a command that was answered so, a DC_* code */
int host_status(int rc);

/* feature/watch.c: subscribe to what, a set of enum companion_change, and to nothing else */
int feature_watch(struct companion_session *s, unsigned int what);

/* feature/phone.c: phone/link, phone/features and phone/find. Start: 0, or -ENOMEM */
int feature_phone_start(void);
/* The link has read its bonds, and has one with a phone, or none */
void feature_phone_known(bool known);
/* A session's introduced has changed */
void feature_phone_changed(void);

/* feature/media.c: what the phone plays, and its cover. Start: 0, or -ENOMEM */
int feature_media_start(void);
/* The session's phone has introduced itself */
void feature_media_introduced(struct companion_session *s);

/* feature/device.c: phone/locate and phone/locate_stop. Start: 0, or -ENOMEM */
int feature_device_start(void);
/* feature/time.c: what its operation needs. 0, or -ENOMEM */
int feature_time_start(void);
/* feature/no_phone.c: a watch without a phone is ready for the next one. 0, or -ENOMEM */
int feature_no_phone_start(void);

/* The session is over: nothing that it asked for answers any more */
void feature_media_ended(struct companion_session *s);
void feature_time_ended(struct companion_session *s);
void feature_settings_ended(struct companion_session *s);

#endif /* COMPANION_HOST_HOST_H */
