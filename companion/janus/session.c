// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A session, session.h: messages in, and out of it whatever is due, in the order answers, the
 * watch's own requests, events. All of it goes through run(), which sends as much as credit allows
 * and has the host call again when the next thing is due.
 *
 * A phone that sends and takes nothing back cannot make it keep more than the calls and refusals in
 * struct jcp_session: past those the session ends with OVERLOAD.
 */
#include "janus/session.h"

#include "osal/log.h"
#include "osal/osal.h"

#include <errno.h>
#include <string.h>

#include <pb_decode.h>
#include <pb_encode.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

/* A message's kinds */
#define REQUEST	 0
#define RESPONSE 1
#define EVENT	 2

/* How long the phone has for its Hello, and for an answer */
#define HELLO_MS  20000
#define ANSWER_MS 10000
/*
 * How long the answer to Hello waits for the version of JBM at most, which the watch reads soon
 * after its start. The phone gives its question up after 10 s
 */
#define HELLO_WAIT_MS 3000
/* Packets sent in one go, before what has come in meanwhile gets its turn */
#define BURST 16
/* Longest time set with companion_session_wake() at once */
#define WAKE_MAX (24u * 3600 * 1000)

static const struct jcp_method *const s_services[] = {
	jcp_core_methods,     jcp_device_methods, jcp_time_methods,   jcp_activity_methods,
	jcp_settings_methods, jcp_media_methods,  jcp_update_methods,
};

/* By enum companion_ask */
static const struct jcp_question *const s_questions[] = {
	[COMPANION_RING] = &jcp_ring,
	[COMPANION_MEDIA] = &jcp_media_command,
	[COMPANION_FOLLOW] = &jcp_media_follow,
	[COMPANION_COVER] = &jcp_media_cover,
};
_Static_assert(sizeof(s_questions) / sizeof(s_questions[0]) == COMPANION_ASKS,
	       "each question has its method");

/* By enum jcp_event */
static const struct {
	uint16_t service, event;
	/* It does not wait for the time between two events to be over */
	bool at_once;
	unsigned int what;
	enum jcp_status (*give)(pb_ostream_t *out);
} s_events[JCP_EVENTS] = {
	[JCP_EVENT_BATTERY] = { JCP_DEVICE, 0x8001, false, COMPANION_BATTERY, jcp_battery_give },
	[JCP_EVENT_LOCATE] = { JCP_DEVICE, 0x8002, true, COMPANION_LOCATE, jcp_locate_give },
	[JCP_EVENT_TODAY] = { JCP_ACTIVITY, 0x8001, false, COMPANION_TODAY, jcp_today_give },
	[JCP_EVENT_SETTINGS] = { JCP_SETTINGS, 0x8001, true, COMPANION_SETTINGS,
				 jcp_settings_give },
};

struct header {
	uint8_t kind, status;
	uint16_t service, method, id;
};

static uint16_t get16(const uint8_t *at)
{
	return (uint16_t)(at[0] | at[1] << 8);
}

static void put16(uint8_t *at, uint16_t v)
{
	at[0] = (uint8_t)v;
	at[1] = (uint8_t)(v >> 8);
}

/* ---------------------------------------------------------------- the end */

static void last_word(struct jcp_session *s, enum jcp_reason reason)
{
	uint8_t packet[JCP_CONTROL_PACKET];

	(void)companion_session_send(s->host, packet, jcp_close(packet, reason));
	s->state = JCP_ENDED;
}

void jcp_end(struct jcp_session *s, enum jcp_reason reason)
{
	if (s->state == JCP_ENDED)
		return;
	if (reason == JCP_FORGOTTEN)
		LOG_INF("session ended, the phone wants to be forgotten");
	else
		LOG_WRN("session ended, reason %d", reason);
	last_word(s, reason);
	if (reason == JCP_FORGOTTEN)
		companion_session_forget(s->host);
	else
		companion_session_close(s->host);
}

/* ---------------------------------------------------------------- out */

/* A channel's buffer, and how much of it the other side takes */
static uint8_t *buffer(struct jcp_session *s, unsigned int channel, size_t *size)
{
	*size = channel == 0 ? sizeof(s->tx0) : sizeof(s->tx1);
	if (*size > s->tx_max)
		*size = s->tx_max;
	return channel == 0 ? s->tx0 : s->tx1;
}

static pb_ostream_t payload_of(struct jcp_session *s, unsigned int channel)
{
	size_t size;
	uint8_t *message = buffer(s, channel, &size);

	return pb_ostream_from_buffer(message + JCP_HEADER, size - JCP_HEADER);
}

/* Send the message whose payload, len bytes, is in the channel's buffer already */
static void send_message(struct jcp_session *s, unsigned int channel, const struct header *h,
			 size_t len)
{
	size_t size;
	uint8_t *message = buffer(s, channel, &size);

	message[0] = h->kind;
	message[1] = h->status;
	put16(message + 2, h->service);
	put16(message + 4, h->method);
	put16(message + 6, h->id);
	jcp_send(&s->packets, channel, message, JCP_HEADER + len);
}

static bool send_refusal(struct jcp_session *s, unsigned int channel)
{
	for (unsigned int i = 0; i < s->refusal_count; i++) {
		const struct jcp_refusal *r = &s->refusals[i];
		const struct header h = { RESPONSE, r->status, r->service, r->method, r->id };

		if (r->channel != channel)
			continue;
		send_message(s, channel, &h, 0);
		s->refusal_count--;
		memmove(&s->refusals[i], &s->refusals[i + 1],
			(s->refusal_count - i) * sizeof(s->refusals[0]));
		return true;
	}
	return false;
}

static bool send_answer(struct jcp_session *s, unsigned int channel)
{
	struct jcp_call *call = NULL;
	struct header h = { .kind = RESPONSE };
	enum jcp_status status;
	pb_ostream_t out;

	for (size_t i = 0; i < CONFIG_JANUS_COMPANION_REQUESTS_MAX; i++) {
		struct jcp_call *c = &s->calls[i];

		if (c->state == JCP_CALL_READY && c->channel == channel &&
		    (call == NULL || (int32_t)(c->order - call->order) < 0))
			call = c;
	}
	if (call == NULL)
		return false;
	out = payload_of(s, channel);
	status = (enum jcp_status)call->status;
	if (status == JCP_OK && call->method->give != NULL)
		status = call->method->give(call, &out);
	call->status = (uint8_t)status;
	call->state = JCP_CALL_SENDING;
	s->sending[channel] = call;
	h.status = call->status;
	h.service = call->method->service;
	h.method = call->method->method;
	h.id = call->id;
	/* Part of an answer is none */
	send_message(s, channel, &h, status == JCP_OK ? out.bytes_written : 0);
	return true;
}

/* A number that no request of ours waits with */
static uint16_t new_id(struct jcp_session *s)
{
	bool taken;

	do {
		taken = ++s->last_id == 0;
		for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++)
			taken |= s->asks[i].state == JCP_ASK_SENT && s->asks[i].id == s->last_id;
	} while (taken);
	return s->last_id;
}

/*
 * The oldest request of a channel. The phone lets max_requests wait: of the last of them one that
 * waits for a lower channel is the first to have it, so that a cover never holds up a user
 */
static bool send_ask(struct jcp_session *s, unsigned int channel)
{
	struct header h = { .kind = REQUEST };
	struct jcp_ask *next = NULL;
	const struct jcp_question *q;
	unsigned int taken = 0;
	pb_ostream_t out;

	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		struct jcp_ask *a = &s->asks[i];

		if (a->state == JCP_ASK_FREE)
			continue;
		q = s_questions[a->request.ask];
		taken += a->state == JCP_ASK_SENT || q->channel < channel;
		if (a->state == JCP_ASK_WAITING && q->channel == channel &&
		    (next == NULL || (int32_t)(a->token - next->token) < 0))
			next = a;
	}
	if (next == NULL || taken >= s->max_requests)
		return false;
	q = s_questions[next->request.ask];
	out = payload_of(s, channel);
	(void)q->give(&next->request, &out);
	next->id = new_id(s);
	next->state = JCP_ASK_SENT;
	h.service = q->service;
	h.method = q->method;
	h.id = next->id;
	send_message(s, channel, &h, out.bytes_written);
	return true;
}

/* How long until the state may be sent again, in ms */
static uint32_t due_in(const struct jcp_subscription *e)
{
	uint32_t since = osal_time_ms() - e->sent_ms;

	return e->first || since >= e->interval_ms ? 0 : e->interval_ms - since;
}

static bool send_event(struct jcp_session *s)
{
	size_t size;
	const uint8_t *payload = buffer(s, 0, &size) + JCP_HEADER;

	for (int i = 0; i < JCP_EVENTS; i++) {
		struct jcp_subscription *e = &s->events[i];
		const struct header h = { EVENT, 0, s_events[i].service, s_events[i].event, 0 };
		pb_ostream_t out;

		if (!e->on || !e->dirty || due_in(e) != 0)
			continue;
		e->dirty = false;
		out = payload_of(s, 0);
		/* Without a value it waits for the first one */
		if (s_events[i].give(&out) != JCP_OK)
			continue;
		if (!e->first && out.bytes_written == e->last_len &&
		    memcmp(payload, e->last, e->last_len) == 0)
			continue;
		e->first = false;
		e->sent_ms = osal_time_ms();
		/* One too long to be kept counts as new each time */
		e->last_len = out.bytes_written <= sizeof(e->last) ? (uint8_t)out.bytes_written :
								     UINT8_MAX;
		if (e->last_len != UINT8_MAX)
			memcpy(e->last, payload, e->last_len);
		send_message(s, 0, &h, out.bytes_written);
		return true;
	}
	return false;
}

/* Give each channel that has nothing to send its next message */
static void fill(struct jcp_session *s)
{
	if (jcp_is_free(&s->packets, 1) && !send_refusal(s, 1) && !send_answer(s, 1) &&
	    s->state == JCP_OPEN)
		(void)send_ask(s, 1);
	if (jcp_is_free(&s->packets, 0) && !send_refusal(s, 0) && !send_answer(s, 0) &&
	    s->state == JCP_OPEN && !send_ask(s, 0))
		(void)send_event(s);
}

/* The last packet of a channel's message is out */
static void sent(struct jcp_session *s, unsigned int channel)
{
	struct jcp_call *call = s->sending[channel];

	s->sending[channel] = NULL;
	if (call == NULL)
		return;
	call->state = JCP_CALL_FREE;
	if (call->method->sent != NULL)
		call->method->sent(s, call);
}

/* Send what may go: true if there may be more to send at once */
static bool pump(struct jcp_session *s)
{
	/* All sessions are on one thread */
	static uint8_t packet[CONFIG_JANUS_COMPANION_PACKET_MAX];

	for (int i = 0; i < BURST; i++) {
		size_t size = companion_session_packet(s->host), len;
		int done;

		fill(s);
		len = jcp_next(&s->packets, packet, size, &done);
		if (len == 0)
			return false;
		if (companion_session_send(s->host, packet, len) != 0) {
			s->state = JCP_ENDED;
			return false;
		}
		if (done >= 0)
			sent(s, (unsigned int)done);
		if (s->state == JCP_ENDED)
			return false;
	}
	return true;
}

static uint32_t least(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

/* What is left of limit_ms since start; 0 once it is over, as after a send that took long */
static uint32_t left_of(uint32_t limit_ms, uint32_t start)
{
	uint32_t since = osal_time_ms() - start;

	return since < limit_ms ? limit_ms - since : 0;
}

/* Have the host call when the next thing is due */
static void schedule(struct jcp_session *s, bool at_once)
{
	uint32_t after = at_once ? 0 : COMPANION_NEVER;

	if (s->state == JCP_BEFORE_HELLO)
		after = least(after, left_of(HELLO_MS, s->opened_ms));
	if (s->state == JCP_HELLO_WAITING)
		after = least(after, left_of(HELLO_WAIT_MS, s->hello_ms));
	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		if (s->asks[i].state != JCP_ASK_FREE)
			after = least(after, left_of(ANSWER_MS, s->asks[i].asked_ms));
	}
	for (size_t i = 0; i < JCP_EVENTS; i++) {
		uint32_t left = due_in(&s->events[i]);

		/* One that is due already waits for its channel or for credit */
		if (s->events[i].on && s->events[i].dirty && left != 0)
			after = least(after, least(left, WAKE_MAX));
	}
	companion_session_wake(s->host, after);
}

/* The host hears once, and may ask for the next thing at once, in this place too */
static void answered(struct jcp_session *s, struct jcp_ask *ask, const struct companion_answer *a)
{
	ask->state = JCP_ASK_FREE;
	companion_session_answered(s->host, ask->token, a);
}

/* It has waited long enough, or for what it waited for */
static void answer_hello(struct jcp_session *s)
{
	s->state = JCP_HELLO_SENDING;
	(void)companion_session_watch(s->host, 0);
	jcp_answer(s, JCP_CORE, JCP_HELLO, JCP_OK, NULL);
}

static void run(struct jcp_session *s)
{
	static const struct companion_answer none = { .rc = -ETIMEDOUT };
	bool more;

	if (s->state == JCP_ENDED)
		return;
	if (s->state == JCP_BEFORE_HELLO && left_of(HELLO_MS, s->opened_ms) == 0) {
		jcp_end(s, JCP_NO_HELLO);
		return;
	}
	if (s->state == JCP_HELLO_WAITING && left_of(HELLO_WAIT_MS, s->hello_ms) == 0) {
		answer_hello(s);
		return;
	}
	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		struct jcp_ask *a = &s->asks[i];

		if (a->state != JCP_ASK_FREE && left_of(ANSWER_MS, a->asked_ms) == 0)
			answered(s, a, &none);
	}
	more = pump(s);
	if (s->state != JCP_ENDED)
		schedule(s, more);
}

/* ---------------------------------------------------------------- in */

static void refuse(struct jcp_session *s, unsigned int channel, const struct header *h,
		   enum jcp_status status)
{
	if (s->refusal_count == JCP_REFUSALS) {
		jcp_end(s, JCP_OVERLOAD);
		return;
	}
	s->refusals[s->refusal_count++] = (struct jcp_refusal){
		.channel = (uint8_t)channel,
		.status = (uint8_t)status,
		.service = h->service,
		.method = h->method,
		.id = h->id,
	};
}

static const struct jcp_method *find_method(uint16_t service, uint16_t method)
{
	for (size_t i = 0; i < sizeof(s_services) / sizeof(s_services[0]); i++) {
		for (const struct jcp_method *m = s_services[i]; m->take != NULL; m++) {
			if (m->service == service && m->method == method)
				return m;
		}
	}
	return NULL;
}

static void ready(struct jcp_session *s, struct jcp_call *call, enum jcp_status status)
{
	call->status = (uint8_t)status;
	call->order = ++s->order;
	call->state = JCP_CALL_READY;
}

static void on_request(struct jcp_session *s, unsigned int channel, const struct header *h,
		       pb_istream_t *in)
{
	const struct jcp_method *method = find_method(h->service, h->method);
	struct jcp_call *call = NULL;
	enum jcp_status status = JCP_OK;

	for (size_t i = 0; i < CONFIG_JANUS_COMPANION_REQUESTS_MAX; i++) {
		if (s->calls[i].state == JCP_CALL_FREE)
			call = &s->calls[i];
		else if (s->calls[i].id == h->id)
			status = JCP_INVALID;
	}
	if (h->id == 0)
		status = JCP_INVALID;
	else if (s->state != JCP_OPEN && (h->service != JCP_CORE || h->method != JCP_HELLO))
		status = JCP_NOT_READY;
	else if (method == NULL && status == JCP_OK)
		status = JCP_UNKNOWN;
	else if (call == NULL && status == JCP_OK)
		status = JCP_BUSY;
	if (status != JCP_OK) {
		refuse(s, channel, h, status);
		return;
	}
	memset(call, 0, sizeof(*call));
	call->state = JCP_CALL_PENDING;
	call->channel = (uint8_t)channel;
	call->id = h->id;
	call->method = method;
	status = method->take(s, call, in);
	if (status != JCP_PENDING)
		ready(s, call, status);
}

void jcp_answer(struct jcp_session *s, enum jcp_service service, uint16_t method,
		enum jcp_status status, const union jcp_note *note)
{
	for (size_t i = 0; i < CONFIG_JANUS_COMPANION_REQUESTS_MAX; i++) {
		struct jcp_call *call = &s->calls[i];

		if (call->state != JCP_CALL_PENDING || call->method->service != service ||
		    call->method->method != method)
			continue;
		if (note != NULL)
			call->note = *note;
		ready(s, call, status);
		run(s);
		return;
	}
}

/* An answer of the phone. One that nobody waits for, or no longer, is let go */
static void on_response(struct jcp_session *s, const struct header *h, pb_istream_t *in)
{
	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		struct jcp_ask *ask = &s->asks[i];
		struct companion_answer a = { .rc = h->status == JCP_OK ? 0 : -EACCES };
		const struct jcp_question *q;

		if (ask->state != JCP_ASK_SENT || ask->id != h->id)
			continue;
		q = s_questions[ask->request.ask];
		if (q->service != h->service || q->method != h->method)
			return;
		if (a.rc == 0 && q->take != NULL && !q->take(&ask->request, in, &a))
			a.rc = -EBADMSG;
		answered(s, ask, &a);
		return;
	}
}

static void on_message(struct jcp_session *s, const struct jcp_in *message)
{
	const uint8_t *at = message->data;
	pb_istream_t in;
	struct header h;

	if (message->len < JCP_HEADER) {
		jcp_end(s, JCP_PROTOCOL);
		return;
	}
	h.kind = at[0];
	h.status = at[1];
	h.service = get16(at + 2);
	h.method = get16(at + 4);
	h.id = get16(at + 6);
	in = pb_istream_from_buffer(at + JCP_HEADER, message->len - JCP_HEADER);
	if (h.kind == REQUEST)
		on_request(s, message->channel, &h, &in);
	else if (h.kind == RESPONSE)
		on_response(s, &h, &in);
	/* No service has an event for the watch, and another kind is a later version's */
}

/* ---------------------------------------------------------------- subscriptions */

uint16_t jcp_event_service(enum jcp_event event)
{
	return s_events[event].service;
}

enum jcp_status jcp_subscribe(struct jcp_session *s, const uint32_t intervals[JCP_EVENTS])
{
	unsigned int what = 0;

	for (size_t i = 0; i < JCP_EVENTS; i++) {
		struct jcp_subscription *e = &s->events[i];

		e->on = intervals[i] != UINT32_MAX;
		e->interval_ms = s_events[i].at_once ? 0 : intervals[i];
		e->first = true;
		e->dirty = true;
		what |= e->on ? s_events[i].what : 0;
	}
	if (companion_session_watch(s->host, what) == 0)
		return JCP_OK;
	LOG_ERR("no memory for what the phone wants to hear of");
	return JCP_FAILED;
}

/* ---------------------------------------------------------------- the host's calls */

static int on_opened(struct companion_session *host)
{
	struct jcp_session *s = companion_session_data(host);

	if (companion_session_packet(host) < JCP_PACKET_MIN)
		return -EINVAL;
	s->host = host;
	s->state = JCP_BEFORE_HELLO;
	s->opened_ms = osal_time_ms();
	s->tx_max = JCP_FIRST_MESSAGE;
	jcp_packets_init(&s->packets, s->rx[0], s->rx[1]);
	schedule(s, false);
	return 0;
}

static int on_input(struct companion_session *host, const uint8_t *packet, size_t len)
{
	struct jcp_session *s = companion_session_data(host);
	uint8_t credit[JCP_CONTROL_PACKET];
	struct jcp_in in;

	switch (jcp_receive(&s->packets, packet, len, &in)) {
	case JCP_GOT_CLOSE:
		LOG_INF("the phone has ended the session, reason %d", in.reason);
		s->state = JCP_ENDED;
		companion_session_close(host);
		return 0;
	case JCP_GOT_ERROR:
		jcp_end(s, in.reason);
		return 0;
	case JCP_GOT_MESSAGE:
		on_message(s, &in);
		break;
	default:
		break;
	}
	if (s->state == JCP_ENDED)
		return 0;
	/* What came is dealt with: the phone may go on */
	len = jcp_credit(&s->packets, credit);
	if (len != 0 && companion_session_send(host, credit, len) != 0) {
		s->state = JCP_ENDED;
		return 0;
	}
	run(s);
	return 0;
}

static void on_changed(struct companion_session *host, unsigned int what)
{
	struct jcp_session *s = companion_session_data(host);

	for (size_t i = 0; i < JCP_EVENTS; i++)
		s->events[i].dirty |= (s_events[i].what & what) != 0;
	if (s->state == JCP_HELLO_WAITING && (what & COMPANION_BOOT_MANAGER) != 0)
		answer_hello(s);
	else
		run(s);
}

static void on_wake(struct companion_session *host)
{
	run(companion_session_data(host));
}

/*
 * It goes out from run(), which may be what this was called from, by way of an answer: so it is not
 * run here. Whatever is under way sends it, or the wake does
 */
static int on_ask(struct companion_session *host, const struct companion_request *request,
		  uint32_t token)
{
	struct jcp_session *s = companion_session_data(host);

	for (size_t i = 0; i < COMPANION_REQUESTS_MAX; i++) {
		if (s->asks[i].state != JCP_ASK_FREE)
			continue;
		s->asks[i] = (struct jcp_ask){
			.state = JCP_ASK_WAITING,
			.token = token,
			.asked_ms = osal_time_ms(),
			.request = *request,
		};
		companion_session_wake(host, 0);
		return 0;
	}
	return -EBUSY;
}

static void on_ending(struct companion_session *host, enum companion_end why)
{
	struct jcp_session *s = companion_session_data(host);

	if (s->state != JCP_ENDED)
		last_word(s, why == COMPANION_FORGOTTEN ? JCP_FORGOTTEN : JCP_RESTART);
}

/* Everything of a session is in its memory, which the host clears for the next one */
static void on_closed(struct companion_session *host)
{
	(void)host;
}

const struct companion_protocol companion_janus = {
	.name = "janus",
	.session_size = sizeof(struct jcp_session),
	/* The phone's window. Before Hello it is a smaller one */
	.queue_packets = CONFIG_JANUS_COMPANION_WINDOW,
	.opened = on_opened,
	.input = on_input,
	.changed = on_changed,
	.wake = on_wake,
	.ask = on_ask,
	.ending = on_ending,
	.closed = on_closed,
};
