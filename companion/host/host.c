// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The host of the companion protocols: the one thread that all of them run on, and the session of
 * each phone. docs/architecture/companion.md.
 *
 * An endpoint's calls come on the transport's threads. They leave what they have behind s->lock and
 * submit s->input, which does the rest on the companion's thread: it opens and closes the session
 * as peers come and go, and hands the packets on in their order. A peer that is gone takes what it
 * has sent with it. If one comes before the last one's end was seen, the old session is closed
 * first.
 */
#include "host/host.h"

#include "companion/companion.h"
#include "link/endpoint.h"
#include "osal/log.h"

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

#define PACKET_MAX CONFIG_JANUS_COMPANION_PACKET_MAX
/* A packet in the ring has its length before it */
#define LENGTH 2
/*
 * Room for short packets beside a window of long ones: what a protocol sends without waiting for
 * credit, such as the credit itself. 64 of up to 6 bytes.
 */
#define RING_EXTRA (64 * (LENGTH + 6))
/* Packets handled in one run, before whatever else waits for the thread gets its turn */
#define RUN_MAX 16

static osal_workq_t s_q;
static dc_exec_t s_ex;
static struct companion_session s_sessions[SESSIONS_MAX];
static size_t s_count;
/* The packet being handled */
static uint8_t s_packet[PACKET_MAX];

/* Asks the link whether it knows a phone */
static osal_work_t s_known;

osal_workq_t host_q(void)
{
	return s_q;
}

dc_exec_t host_exec(void)
{
	return s_ex;
}

struct companion_session *host_sessions(size_t *count)
{
	*count = s_count;
	return s_sessions;
}

/* ---------------------------------------------------------------- the endpoint's threads */

static void put(struct companion_session *s, const void *data, size_t len)
{
	size_t at = (s->head + s->used) % s->size;
	size_t first = len < s->size - at ? len : s->size - at;

	memcpy(s->ring + at, data, first);
	memcpy(s->ring, (const uint8_t *)data + first, len - first);
	s->used += len;
}

static void get(struct companion_session *s, void *data, size_t len)
{
	size_t first = len < s->size - s->head ? len : s->size - s->head;

	memcpy(data, s->ring + s->head, first);
	memcpy((uint8_t *)data + first, s->ring, len - first);
	s->head = (s->head + len) % s->size;
	s->used -= len;
}

static void on_opened(uint32_t peer, uint16_t packet, void *user)
{
	struct companion_session *s = user;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	s->open = true;
	s->opens++;
	s->peer = peer;
	s->packet = packet;
	s->head = 0;
	s->used = 0;
	s->leaving = false;
	osal_mutex_unlock(s->lock);
	osal_work_submit(s->input);
}

static void on_resized(uint32_t peer, uint16_t packet, void *user)
{
	struct companion_session *s = user;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	if (s->open && s->peer == peer)
		s->packet = packet;
	osal_mutex_unlock(s->lock);
}

static bool on_input(uint32_t peer, const void *packet, size_t len, void *user)
{
	struct companion_session *s = user;
	uint16_t length = (uint16_t)len;
	bool ok = true;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	/* One of a peer that is gone is nobody's */
	if (s->open && s->peer == peer) {
		ok = len <= PACKET_MAX && LENGTH + len <= s->size - s->used;
		if (ok) {
			put(s, &length, LENGTH);
			put(s, packet, len);
		}
	}
	osal_mutex_unlock(s->lock);
	if (ok)
		osal_work_submit(s->input);
	else
		LOG_WRN("%s: no room for a packet of %u bytes", s->proto->name, (unsigned int)len);
	return ok;
}

static void on_closed(uint32_t peer, void *user)
{
	struct companion_session *s = user;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	if (s->peer == peer)
		s->open = false;
	osal_mutex_unlock(s->lock);
	osal_work_submit(s->input);
}

static void on_leaving(uint32_t peer, enum link_leaving why, void *user)
{
	struct companion_session *s = user;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	if (s->open && s->peer == peer) {
		s->leaving = true;
		s->why = why == LINK_FORGOTTEN ? COMPANION_FORGOTTEN : COMPANION_RESTART;
	}
	osal_mutex_unlock(s->lock);
	osal_work_submit(s->input);
}

/*
 * Once the link has read its bonds, and at each change. known_work() asks again, so that the last
 * word is the link's whatever the order was
 */
static void on_known(bool known, void *user)
{
	(void)known;
	(void)user;
	osal_work_submit(s_known);
}

static void known_work(void *arg)
{
	(void)arg;
	feature_phone_known(link_known());
}

static const struct link_endpoint_ops s_ops = {
	.opened = on_opened,
	.resized = on_resized,
	.input = on_input,
	.closed = on_closed,
	.leaving = on_leaving,
	.known = on_known,
};

/* ---------------------------------------------------------------- sessions */

void *companion_session_data(struct companion_session *s)
{
	return s->data;
}

size_t companion_session_packet(struct companion_session *s)
{
	uint16_t packet;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	packet = s->packet;
	osal_mutex_unlock(s->lock);
	return packet < PACKET_MAX ? packet : PACKET_MAX;
}

int companion_session_send(struct companion_session *s, const void *packet, size_t len)
{
	int rc;

	if (!s->live || s->ending)
		return -ENOTCONN;
	rc = link_endpoint_send(s->endpoint, s->live_peer, packet, len);
	if (rc != 0) {
		if (rc != -ENOTCONN)
			LOG_WRN("%s: cannot send (%d)", s->proto->name, rc);
		companion_session_close(s);
	}
	return rc;
}

void companion_session_close(struct companion_session *s)
{
	if (!s->live || s->ending)
		return;
	s->ending = true;
	osal_work_cancel(s->wake);
	link_endpoint_close(s->endpoint, s->live_peer);
}

/* Also if a send has just found the phone gone: whoever asks for it may not wait for the end */
void companion_session_forget(struct companion_session *s)
{
	if (!s->live)
		return;
	s->ending = true;
	osal_work_cancel(s->wake);
	link_endpoint_forget(s->endpoint, s->live_peer);
}

int companion_session_key(struct companion_session *s, uint8_t key[COMPANION_KEY],
			  uint8_t boot[COMPANION_ADDRESS])
{
	_Static_assert(COMPANION_KEY == LINK_KEY && COMPANION_ADDRESS == LINK_ADDRESS,
		       "the link's own lengths");
	return s->live && !s->ending ? link_endpoint_key(s->endpoint, s->live_peer, key, boot) :
				       -ENOTCONN;
}

void companion_session_wake(struct companion_session *s, uint32_t after_ms)
{
	if (!s->live || s->ending || after_ms == COMPANION_NEVER)
		osal_work_cancel(s->wake);
	else
		osal_work_schedule(s->wake, after_ms);
}

int companion_session_watch(struct companion_session *s, unsigned int what)
{
	return feature_watch(s, s->live && !s->ending ? what : 0);
}

void companion_session_phone(struct companion_session *s, const struct companion_phone *phone)
{
	size_t n = strlen(phone->name);

	if (n >= sizeof(s->name))
		n = sizeof(s->name) - 1;
	memcpy(s->name, phone->name, n);
	s->name[n] = '\0';
	s->platform = (uint8_t)phone->platform;
	s->features = s->proto->ask != NULL ? phone->features : 0;
	s->introduced = true;
	feature_phone_changed();
	feature_media_introduced(s);
}

/* ---------------------------------------------------------------- what the watch asks for */

/* Without a default, so that the compiler names a question that has no feature */
enum companion_feature host_feature(enum companion_ask ask)
{
	switch (ask) {
	case COMPANION_RING:
		return COMPANION_FEATURE_RING;
	case COMPANION_MEDIA:
	case COMPANION_FOLLOW:
	case COMPANION_COVER:
		return COMPANION_FEATURE_MEDIA;
	case COMPANION_ASKS:
		break;
	}
	return COMPANION_FEATURES;
}

int host_ask(struct companion_session *s, const struct companion_request *request,
	     host_answer_fn answered, void *user)
{
	static uint32_t token;
	size_t i = 0;
	int rc;

	if (!s->live || s->ending || !s->introduced)
		return -ENOTCONN;
	if ((s->features & 1U << host_feature(request->ask)) == 0)
		return -ENOTSUP;
	while (i < COMPANION_REQUESTS_MAX && s->asked[i].answered != NULL)
		i++;
	if (i == COMPANION_REQUESTS_MAX)
		return -EBUSY;
	s->asked[i].answered = answered;
	s->asked[i].user = user;
	s->asked[i].token = ++token;
	rc = s->proto->ask(s, request, token);
	if (rc != 0)
		s->asked[i].answered = NULL;
	return rc;
}

/* Its place is free before the answer is given, which may ask for the next thing */
static void answer(struct companion_session *s, size_t i, const struct companion_answer *a)
{
	host_answer_fn answered = s->asked[i].answered;

	s->asked[i].answered = NULL;
	answered(a, s->asked[i].user);
}

void companion_session_answered(struct companion_session *s, uint32_t token,
				const struct companion_answer *a)
{
	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		if (s->asked[i].answered != NULL && s->asked[i].token == token) {
			answer(s, i, a);
			return;
		}
	}
}

int host_status(int rc)
{
	switch (rc) {
	case 0:
		return DC_OK;
	case -ETIMEDOUT:
		return DC_ETIMEOUT;
	case -ENOTCONN:
	case -ENOTSUP:
		return DC_ENODATA;
	default:
		return DC_EBUSY;
	}
}

/* ---------------------------------------------------------------- the session's course */

/* The protocol wants no more of a session: an error of opened() or input() */
static void give_up(struct companion_session *s, int rc)
{
	if (rc == 0 || s->ending)
		return;
	LOG_WRN("%s: session given up (%d)", s->proto->name, rc);
	companion_session_close(s);
}

static void begin(struct companion_session *s, uint32_t peer, uint32_t open)
{
	int rc;

	memset(s->data, 0, s->proto->session_size);
	s->live = true;
	s->ending = false;
	s->live_peer = peer;
	s->live_open = open;
	LOG_DBG("%s: session opened", s->proto->name);
	rc = s->proto->opened(s);
	give_up(s, rc);
	/* Its closed() is not called: the protocol has cleaned up */
	if (rc != 0)
		s->live = false;
}

static void end(struct companion_session *s)
{
	static const struct companion_answer gone = { .rc = -ENOTCONN };
	bool introduced = s->introduced;

	feature_time_ended(s);
	feature_settings_ended(s);
	(void)feature_watch(s, 0);
	osal_work_cancel(s->wake);
	s->ending = true;
	s->proto->closed(s);
	s->live = false;
	s->introduced = false;
	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		if (s->asked[i].answered != NULL)
			answer(s, i, &gone);
	}
	feature_media_ended(s);
	LOG_DBG("%s: session closed", s->proto->name);
	if (introduced)
		feature_phone_changed();
}

/* The link gives it a second: this comes before the packets that wait */
static void leave(struct companion_session *s, enum companion_end why)
{
	if (s->proto->ending != NULL)
		s->proto->ending(s, why);
	companion_session_close(s);
}

/* The next thing the endpoint has left: false if there is nothing */
static bool next(struct companion_session *s)
{
	enum {
		NOTHING,
		END,
		BEGIN,
		LEAVE,
		PACKET
	} what = NOTHING;
	uint16_t len = 0;
	uint32_t peer, open;
	enum companion_end why;

	osal_mutex_lock(s->lock, OSAL_WAIT_FOREVER);
	peer = s->peer;
	open = s->opens;
	why = s->why;
	if (s->live && (!s->open || open != s->live_open)) {
		what = END;
	} else if (s->open && open != s->live_open) {
		what = BEGIN;
	} else if (s->live && s->leaving) {
		s->leaving = false;
		what = LEAVE;
	} else if (s->live && s->used > 0) {
		get(s, &len, LENGTH);
		get(s, s_packet, len);
		what = PACKET;
	}
	osal_mutex_unlock(s->lock);

	/* What comes behind the end of a session is let go */
	if (what == END)
		end(s);
	else if (what == BEGIN)
		begin(s, peer, open);
	else if (what == LEAVE && !s->ending)
		leave(s, why);
	else if (what == PACKET && !s->ending)
		give_up(s, s->proto->input(s, s_packet, len));
	return what != NOTHING;
}

static void input_work(void *arg)
{
	struct companion_session *s = arg;

	for (int i = 0; i < RUN_MAX; i++) {
		if (!next(s))
			return;
	}
	osal_work_submit(s->input);
}

static void wake_work(void *arg)
{
	struct companion_session *s = arg;

	if (!s->live || s->ending)
		return;
	s->proto->wake(s);
}

/* ---------------------------------------------------------------- start */

/* The thread and what does not belong to one protocol */
static int start_host(void)
{
	s_q = osal_workq_create("companion", CONFIG_JANUS_COMPANION_STACK_SIZE,
				CONFIG_JANUS_COMPANION_PRIO);
	if (s_q == NULL)
		return -ENOMEM;
	s_known = osal_work_create(s_q, known_work, NULL);
	s_ex = dc_exec_create_workq(s_q);
	if (s_known == NULL || s_ex == NULL)
		return -ENOMEM;
	if (feature_time_start() != 0 || feature_no_phone_start() != 0 ||
	    feature_device_start() != 0 || feature_phone_start() != 0 || feature_media_start() != 0)
		return -ENOMEM;
	return 0;
}

int companion_start(const struct companion_protocol *p, const struct link_endpoint *e)
{
	static int host_rc = 1;
	struct companion_session *s = &s_sessions[s_count];
	int rc;

	/* Once, however it went */
	if (host_rc > 0)
		host_rc = start_host();
	if (host_rc != 0 || s_count == SESSIONS_MAX) {
		LOG_ERR("%s: cannot make its session", p->name);
		return -ENOMEM;
	}
	s->proto = p;
	s->endpoint = e;
	s->size = p->queue_packets * (LENGTH + PACKET_MAX) + RING_EXTRA;
	s->lock = osal_mutex_create();
	s->ring = osal_malloc(s->size);
	s->data = osal_malloc(p->session_size);
	s->input = osal_work_create(s_q, input_work, s);
	s->wake = osal_work_create(s_q, wake_work, s);
	if (s->lock == NULL || s->ring == NULL || s->data == NULL || s->input == NULL ||
	    s->wake == NULL) {
		LOG_ERR("%s: out of memory", p->name);
		return -ENOMEM;
	}
	/* Its session is there before the endpoint's first call */
	s_count++;
	rc = link_endpoint_start(e, &s_ops, s);
	if (rc != 0) {
		LOG_ERR("%s: no endpoint %s (%d)", p->name, e->name, rc);
		s_count--;
		osal_work_delete(s->input);
		osal_work_delete(s->wake);
		osal_mutex_delete(s->lock);
		osal_free(s->ring);
		osal_free(s->data);
		return rc;
	}
	return 0;
}
