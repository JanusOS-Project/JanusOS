// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The core service, 0x0000: what the two sides are, what the phone wants to hear of, and the end.
 */
#include "janus/session.h"

#include "companion/feature/device.h"
#include "janus/companion/v1/core.pb.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

_Static_assert((int)COMPANION_PLATFORM_UNKNOWN == (int)jcp_PLATFORM_UNSPECIFIED &&
		       (int)COMPANION_PLATFORM_ANDROID == (int)jcp_PLATFORM_ANDROID &&
		       (int)COMPANION_PLATFORM_IOS == (int)jcp_PLATFORM_IOS &&
		       (int)COMPANION_PLATFORM_DESKTOP == (int)jcp_PLATFORM_DESKTOP,
	       "a platform is passed on by its number");

/* What this version serves. Feature bit 0 of the device service: Locate is there */
static const jcp_ServiceInfo s_services[] = {
	{ .id = JCP_DEVICE, .version = 1, .features = 1 << 0 },
	{ .id = JCP_TIME, .version = 1 },
	{ .id = JCP_ACTIVITY, .version = 2 },
	{ .id = JCP_SETTINGS, .version = 1 },
	{ .id = JCP_MEDIA, .version = 1 },
	{ .id = JCP_UPDATE, .version = 1 },
};

/*
 * What the watch can have a phone do, by what the phone serves. Nothing else says it: no version
 * of an app, and no other place in the firmware
 */
const struct jcp_need jcp_needs[] = {
	[COMPANION_FEATURE_RING] = { JCP_PHONE, 1, 0 },
	[COMPANION_FEATURE_MEDIA] = { JCP_MEDIA, 1, 0 },
};
_Static_assert(sizeof(jcp_needs) / sizeof(jcp_needs[0]) == COMPANION_FEATURES,
	       "each feature has its service");

/* ---------------------------------------------------------------- Hello */

static bool are_limits(const jcp_Limits *l)
{
	return l->max_message >= JCP_FIRST_MESSAGE && l->window >= 1 &&
	       l->window <= JCP_WINDOW_MAX && l->max_requests >= 1;
}

/* A version of 0 is one that was not said */
bool jcp_is_listed(const struct jcp_need *need, const jcp_ServiceInfo *services, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (services[i].id == need->service && services[i].version >= need->version &&
		    (services[i].features & need->bits) == need->bits)
			return true;
	}
	return false;
}

static enum jcp_status take_hello(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	struct jcp_hello *hello = &call->note.hello;
	struct feature_identity identity;
	jcp_HelloRequest request;

	if (s->state != JCP_BEFORE_HELLO || !jcp_decode(in, jcp_HelloRequest_fields, &request) ||
	    !request.has_limits || !are_limits(&request.limits))
		return JCP_INVALID;
	if (feature_identity(&identity) != 0)
		return JCP_NOT_READY;
	hello->max_message = request.limits.max_message;
	hello->window = (uint8_t)request.limits.window;
	hello->max_requests =
		(uint8_t)(request.limits.max_requests < 255 ? request.limits.max_requests : 255);
	/* One of a later version is none that this one knows */
	hello->platform = request.phone.platform <= _jcp_Platform_MAX ?
				  (uint8_t)request.phone.platform :
				  (uint8_t)COMPANION_PLATFORM_UNKNOWN;
	_Static_assert(sizeof(hello->name) == sizeof(request.phone.name), "copied as a whole");
	memcpy(hello->name, request.phone.name, sizeof(hello->name));
	hello->features = 0;
	for (int f = 0; f < COMPANION_FEATURES; f++) {
		if (jcp_is_listed(&jcp_needs[f], request.services, request.services_count))
			hello->features |= 1U << f;
	}
	/*
	 * There is one major version. A phone that does not speak it is told so by the answer, and
	 * ends the session itself
	 */
	LOG_INF("a phone says hello, version %u.%u", (unsigned int)request.major,
		(unsigned int)request.minor);
	/*
	 * The phone hears which JBM there is with this answer or not at all, and a session may last
	 * for days. Where the watch has looked already, the change comes at once
	 */
	if (companion_session_watch(s->host, COMPANION_BOOT_MANAGER) == 0) {
		s->state = JCP_HELLO_WAITING;
		s->hello_ms = osal_time_ms();
		return JCP_PENDING;
	}
	s->state = JCP_HELLO_SENDING;
	return JCP_OK;
}

static enum jcp_status give_hello(const struct jcp_call *call, pb_ostream_t *out)
{
	jcp_HelloResponse response = jcp_HelloResponse_init_zero;
	struct feature_identity identity;

	(void)call;
	if (feature_identity(&identity) != 0)
		return JCP_NOT_READY;
	response.major = JCP_VERSION_MAJOR;
	response.minor = JCP_VERSION_MINOR;
	response.has_limits = true;
	response.limits.max_message = CONFIG_JANUS_COMPANION_MESSAGE_MAX;
	response.limits.window = CONFIG_JANUS_COMPANION_WINDOW;
	response.limits.max_requests = CONFIG_JANUS_COMPANION_REQUESTS_MAX;
	response.has_device = true;
	_Static_assert(sizeof(response.device.model) == sizeof(identity.model) &&
			       sizeof(response.device.firmware) == sizeof(identity.firmware) &&
			       sizeof(response.device.serial) == sizeof(identity.serial) &&
			       sizeof(response.device.name) == sizeof(identity.name) &&
			       sizeof(response.device.boot_manager) ==
				       sizeof(identity.boot_manager),
		       "the texts are copied as a whole");
	memcpy(response.device.model, identity.model, sizeof(identity.model));
	memcpy(response.device.firmware, identity.firmware, sizeof(identity.firmware));
	response.device.has_serial = identity.serial[0] != '\0';
	memcpy(response.device.serial, identity.serial, sizeof(identity.serial));
	memcpy(response.device.name, identity.name, sizeof(identity.name));
	response.device.has_boot_manager = identity.boot_manager[0] != '\0';
	memcpy(response.device.boot_manager, identity.boot_manager, sizeof(identity.boot_manager));
	response.services_count = sizeof(s_services) / sizeof(s_services[0]);
	memcpy(response.services, s_services, sizeof(s_services));
	return jcp_encode(out, jcp_HelloResponse_fields, &response);
}

/* The limits that both sides have said are in force from here on */
static void sent_hello(struct jcp_session *s, const struct jcp_call *call)
{
	const struct jcp_hello *hello = &call->note.hello;
	const struct companion_phone phone = {
		.platform = (enum companion_platform)hello->platform,
		.name = hello->name,
		.features = hello->features,
	};

	/* It was a second one, or not good enough */
	if (s->state != JCP_HELLO_SENDING || call->status == JCP_INVALID)
		return;
	if (call->status != JCP_OK) {
		s->state = JCP_BEFORE_HELLO;
		return;
	}
	s->state = JCP_OPEN;
	s->tx_max = hello->max_message;
	s->max_requests = hello->max_requests;
	s->packets.tx_window = hello->window;
	s->packets.rx_window = CONFIG_JANUS_COMPANION_WINDOW;
	s->packets.rx_max = CONFIG_JANUS_COMPANION_MESSAGE_MAX;
	companion_session_phone(s->host, &phone);
}

/* ---------------------------------------------------------------- Subscribe */

static enum jcp_status take_subscribe(struct jcp_session *s, struct jcp_call *call,
				      pb_istream_t *in)
{
	jcp_SubscribeRequest request;

	if (!jcp_decode(in, jcp_SubscribeRequest_fields, &request))
		return JCP_INVALID;
	for (int e = 0; e < JCP_EVENTS; e++) {
		uint32_t *interval = &call->note.intervals[e];

		*interval = UINT32_MAX;
		/* If a service is there twice, the last one counts */
		for (pb_size_t i = 0; i < request.subscriptions_count; i++) {
			const jcp_Subscription *sub = &request.subscriptions[i];

			if (sub->service != jcp_event_service((enum jcp_event)e))
				continue;
			*interval = sub->min_interval_ms;
			if (*interval < CONFIG_JANUS_COMPANION_EVENT_MIN_MS)
				*interval = CONFIG_JANUS_COMPANION_EVENT_MIN_MS;
			if (*interval == UINT32_MAX)
				(*interval)--;
		}
	}
	return jcp_subscribe(s, call->note.intervals);
}

static enum jcp_status give_subscribe(const struct jcp_call *call, pb_ostream_t *out)
{
	jcp_SubscribeResponse response = jcp_SubscribeResponse_init_zero;

	for (int e = 0; e < JCP_EVENTS; e++) {
		uint16_t service = jcp_event_service((enum jcp_event)e);

		/* The events of a service follow each other, and have one time in common */
		if (call->note.intervals[e] == UINT32_MAX ||
		    (e > 0 && jcp_event_service((enum jcp_event)(e - 1)) == service))
			continue;
		response.subscriptions[response.subscriptions_count++] = (jcp_Subscription){
			.service = service,
			.min_interval_ms = call->note.intervals[e],
		};
	}
	return jcp_encode(out, jcp_SubscribeResponse_fields, &response);
}

/* ---------------------------------------------------------------- Ping and Forget */

static enum jcp_status take_ping(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	jcp_Ping request;

	(void)s;
	if (!jcp_decode(in, jcp_Ping_fields, &request))
		return JCP_INVALID;
	_Static_assert(sizeof(request.data.bytes) == sizeof(call->note.ping.bytes),
		       "all of it is kept");
	call->note.ping.size = (uint8_t)request.data.size;
	memcpy(call->note.ping.bytes, request.data.bytes, request.data.size);
	return JCP_OK;
}

static enum jcp_status give_ping(const struct jcp_call *call, pb_ostream_t *out)
{
	jcp_Ping response = jcp_Ping_init_zero;

	response.data.size = call->note.ping.size;
	memcpy(response.data.bytes, call->note.ping.bytes, call->note.ping.size);
	return jcp_encode(out, jcp_Ping_fields, &response);
}

static enum jcp_status take_forget(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	(void)s;
	(void)call;
	return jcp_decode_empty(in) ? JCP_OK : JCP_INVALID;
}

/* The answer is on its way: the reason follows, and the link lets both out */
static void sent_forget(struct jcp_session *s, const struct jcp_call *call)
{
	if (call->status == JCP_OK)
		jcp_end(s, JCP_FORGOTTEN);
}

const struct jcp_method jcp_core_methods[] = {
	{ JCP_CORE, JCP_HELLO, take_hello, give_hello, sent_hello },
	{ JCP_CORE, 2, take_subscribe, give_subscribe, NULL },
	{ JCP_CORE, 3, take_ping, give_ping, NULL },
	{ JCP_CORE, 4, take_forget, NULL, sent_forget },
	{ 0 },
};
