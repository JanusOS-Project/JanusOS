/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A session of the Janus Companion Protocol (docs/architecture/companion-protocol.md, "Messages"
 * and "Session"), and what each service of it, the other files here, gives to it: a table of its
 * methods, its events, and what the watch asks the phone for.
 *
 * A response is written only when its channel is free, straight into the channel's buffer, so that
 * no answer waits in memory: a call keeps only what its answer has to know, and the rest comes from
 * the features at that moment. So does an event.
 */
#ifndef COMPANION_JANUS_SESSION_H
#define COMPANION_JANUS_SESSION_H

#include "companion/protocol.h"
#include "janus/companion/v1/core.pb.h"
#include "janus/packet.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pb.h>

#define JCP_VERSION_MAJOR 1
#define JCP_VERSION_MINOR 0

/* core.Hello, the only method before it is answered */
#define JCP_HELLO 1

/* A message's header */
#define JCP_HEADER 8

enum jcp_service {
	JCP_CORE = 0x0000,
	JCP_DEVICE = 0x0001,
	JCP_TIME = 0x0002,
	JCP_ACTIVITY = 0x0003,
	JCP_SETTINGS = 0x0004,
	JCP_PHONE = 0x0005,
	JCP_MEDIA = 0x0011,
	JCP_UPDATE = 0x0021,
};

enum jcp_status {
	JCP_OK = 0,
	JCP_UNKNOWN = 1,
	JCP_INVALID = 2,
	JCP_NOT_READY = 3,
	JCP_BUSY = 4,
	JCP_NO_ROOM = 5, /* TOO_LONG, whose name the reason of CLOSE has here */
	JCP_DENIED = 6,
	JCP_FAILED = 7,
	JCP_NOT_FOUND = 8,
	/* Not on the wire: the answer comes later, with jcp_answer() */
	JCP_PENDING = 256,
};

/* The states a phone can subscribe to, in the order of s_events */
enum jcp_event {
	JCP_EVENT_BATTERY,
	JCP_EVENT_LOCATE,
	JCP_EVENT_TODAY,
	JCP_EVENT_SETTINGS,
	JCP_EVENTS,
};

/* What core.Hello said, in force once it is answered */
struct jcp_hello {
	uint32_t max_message;
	uint8_t window;
	uint8_t max_requests;
	uint8_t platform;
	/* A set of enum companion_feature */
	unsigned int features;
	char name[32];
};

/* What the answer of a call has to know */
union jcp_note {
	struct jcp_hello hello;
	/* core.Subscribe: the times in use, UINT32_MAX for what is not subscribed to */
	uint32_t intervals[JCP_EVENTS];
	/* core.Ping */
	struct {
		uint8_t size;
		uint8_t bytes[64];
	} ping;
	/* time.Set */
	struct {
		int64_t correction_ms;
		bool zone_known;
	} time;
	/* activity.ReadHistory and ReadHeartHistory */
	struct {
		uint32_t from;
		uint32_t limit;
	} history;
	/* update.Begin. All of boot is 0 if the address is not known */
	struct {
		uint8_t key[COMPANION_KEY];
		uint8_t boot[COMPANION_ADDRESS];
		uint16_t valid_s;
	} update;
};

/* A request of the phone, until its answer is sent */
struct jcp_call {
	enum {
		JCP_CALL_FREE, /* None */
		JCP_CALL_PENDING, /* A feature is at it */
		JCP_CALL_READY, /* status is known */
		JCP_CALL_SENDING, /* The answer is in its channel's buffer */
	} state;
	uint8_t channel;
	/* An enum jcp_status */
	uint8_t status;
	uint16_t id;
	const struct jcp_method *method;
	/* The one that is ready first is answered first */
	uint32_t order;
	union jcp_note note;
};

/* A request that never became a call: only the header of its answer */
struct jcp_refusal {
	uint8_t channel;
	uint8_t status;
	uint16_t service, method, id;
};

/* A request of the watch's own, from the host's ask() to the phone's answer */
struct jcp_ask {
	enum {
		JCP_ASK_FREE, /* None */
		JCP_ASK_WAITING, /* It has not been sent yet */
		JCP_ASK_SENT, /* The phone is at it */
	} state;
	uint16_t id;
	/* The host's, which grows from one request to the next */
	uint32_t token;
	uint32_t asked_ms;
	struct companion_request request;
};

/* A subscription to a state */
struct jcp_subscription {
	bool on;
	/* There may be a new value; and it is to be sent even if it is like the last */
	bool dirty, first;
	uint32_t interval_ms;
	uint32_t sent_ms;
	/* The payload sent last */
	uint8_t last_len;
	uint8_t last[127];
};

#define JCP_REFUSALS 8
/* What channel 0 sends is short, but for a history asked for on it: then as much as fits */
#define JCP_TX0_SIZE JCP_FIRST_MESSAGE

struct jcp_session {
	struct companion_session *host;
	enum {
		JCP_BEFORE_HELLO,
		JCP_HELLO_WAITING, /* Its answer waits for COMPANION_BOOT_MANAGER, hello_ms */
		JCP_HELLO_SENDING, /* Its answer is not out yet */
		JCP_OPEN,
		JCP_ENDED, /* The host has been told to end it */
	} state;
	uint32_t opened_ms;
	/* Since when Hello's answer waits */
	uint32_t hello_ms;
	struct jcp_packets packets;
	/* The other side's */
	uint32_t tx_max;
	uint8_t max_requests;

	struct jcp_call calls[CONFIG_JANUS_COMPANION_REQUESTS_MAX];
	/* The call whose answer a channel sends, or NULL */
	struct jcp_call *sending[JCP_CHANNELS];
	uint32_t order;
	struct jcp_refusal refusals[JCP_REFUSALS];
	uint8_t refusal_count;
	/* As many as the host has at a time */
	struct jcp_ask asks[COMPANION_REQUESTS_MAX];
	uint16_t last_id;
	struct jcp_subscription events[JCP_EVENTS];

	uint8_t rx[JCP_CHANNELS][CONFIG_JANUS_COMPANION_MESSAGE_MAX];
	uint8_t tx0[JCP_TX0_SIZE];
	uint8_t tx1[CONFIG_JANUS_COMPANION_MESSAGE_MAX];
};

/* A method the watch answers */
struct jcp_method {
	uint16_t service, method;
	/*
	 * Take the request. What the answer has to know goes into call->note. JCP_PENDING if
	 * jcp_answer() ends it, later or before this has returned.
	 */
	enum jcp_status (*take)(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in);
	/* Write the payload of an answer that is JCP_OK so far. NULL if it is empty */
	enum jcp_status (*give)(const struct jcp_call *call, pb_ostream_t *out);
	/* The answer is out, whatever its status. NULL if nothing depends on it */
	void (*sent)(struct jcp_session *s, const struct jcp_call *call);
};

/* A method the watch asks the phone for */
struct jcp_question {
	uint16_t service, method;
	uint8_t channel;
	/* Write the payload of the request, which is short */
	enum jcp_status (*give)(const struct companion_request *r, pb_ostream_t *out);
	/*
	 * Read the payload of an answer that is JCP_OK. False if it makes no sense. NULL if the
	 * method answers nothing else
	 */
	bool (*take)(const struct companion_request *r, pb_istream_t *in,
		     struct companion_answer *answer);
};

/* What a feature takes: a service, at least this version of it, and all of these bits */
struct jcp_need {
	uint16_t service;
	uint32_t version, bits;
};

/* Each service's methods, ended by one without take */
extern const struct jcp_method jcp_core_methods[];
extern const struct jcp_method jcp_device_methods[];
extern const struct jcp_method jcp_time_methods[];
extern const struct jcp_method jcp_activity_methods[];
extern const struct jcp_method jcp_settings_methods[];
extern const struct jcp_method jcp_media_methods[];
extern const struct jcp_method jcp_update_methods[];

/* The payload of each event; JCP_NOT_READY while there is no value */
enum jcp_status jcp_battery_give(pb_ostream_t *out);
enum jcp_status jcp_locate_give(pb_ostream_t *out);
enum jcp_status jcp_today_give(pb_ostream_t *out);
enum jcp_status jcp_settings_give(pb_ostream_t *out);

/* What the host may ask() for: phone.c and media.c */
extern const struct jcp_question jcp_ring, jcp_media_command, jcp_media_follow, jcp_media_cover;

/* core.c: by enum companion_feature. The table of the specification, "Features" */
extern const struct jcp_need jcp_needs[COMPANION_FEATURES];
/* Whether one of the count services that a phone lists in its Hello is that */
bool jcp_is_listed(const struct jcp_need *need, const jcp_ServiceInfo *services, size_t count);

/* The call of this method that is JCP_PENDING, of which there is one, ends with status */
void jcp_answer(struct jcp_session *s, enum jcp_service service, uint16_t method,
		enum jcp_status status, const union jcp_note *note);

/* The service of a state */
uint16_t jcp_event_service(enum jcp_event event);
/*
 * Send these states from now on and no others, and each of them once now. Each goes at most once in
 * so many ms, but for one that goes at once; UINT32_MAX for not at all. JCP_OK, or JCP_FAILED
 * without memory for it
 */
enum jcp_status jcp_subscribe(struct jcp_session *s, const uint32_t intervals[JCP_EVENTS]);

/* End the session with this reason; with JCP_FORGOTTEN the watch forgets the phone */
void jcp_end(struct jcp_session *s, enum jcp_reason reason);

/* payload.c. Decode all of in: false if it does not decode, or a text is too long or no UTF-8 */
bool jcp_decode(pb_istream_t *in, const pb_msgdesc_t *fields, void *out);
/* The same for a method whose request is empty: a later version may have put something there */
bool jcp_decode_empty(pb_istream_t *in);
/* JCP_OK, or JCP_NO_ROOM */
enum jcp_status jcp_encode(pb_ostream_t *out, const pb_msgdesc_t *fields, const void *in);

#endif /* COMPANION_JANUS_SESSION_H */
