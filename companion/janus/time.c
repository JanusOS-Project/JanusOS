// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time service, 0x0002.
 */
#include "janus/session.h"

#include "companion/feature/time.h"
#include "janus/companion/v1/time.pb.h"

#include <errno.h>
#include <string.h>

#define SET 1
#define GET 2

static void on_set(int rc, const struct feature_time_result *result, void *user)
{
	union jcp_note note = { 0 };

	if (result != NULL) {
		note.time.correction_ms = result->correction_ms;
		note.time.zone_known = result->zone_known;
	}
	jcp_answer(companion_session_data(user), JCP_TIME, SET,
		   rc == 0	? JCP_OK :
		   rc == -EPERM ? JCP_DENIED :
				  JCP_FAILED,
		   &note);
}

static enum jcp_status take_set(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	jcp_SetTimeRequest request;
	struct feature_time t;

	(void)call;
	if (!jcp_decode(in, jcp_SetTimeRequest_fields, &request) || request.unix_ms > INT64_MAX)
		return JCP_INVALID;
	t.unix_ms = (int64_t)request.unix_ms;
	t.utc_offset_min = request.utc_offset_min;
	t.zone = request.zone;
	switch (feature_time_set(&t, on_set, s->host)) {
	case 0:
		return JCP_PENDING;
	case -EINVAL:
		return JCP_INVALID;
	case -EPERM:
		return JCP_DENIED;
	case -EBUSY:
		return JCP_BUSY;
	case -EAGAIN:
		return JCP_NOT_READY;
	default:
		return JCP_FAILED;
	}
}

static enum jcp_status give_set(const struct jcp_call *call, pb_ostream_t *out)
{
	const jcp_SetTimeResponse response = {
		.correction_ms = call->note.time.correction_ms,
		.zone_known = call->note.time.zone_known,
	};

	return jcp_encode(out, jcp_SetTimeResponse_fields, &response);
}

static enum jcp_status take_get(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	(void)s;
	(void)call;
	return jcp_decode_empty(in) ? JCP_OK : JCP_INVALID;
}

static enum jcp_status give_time(const struct jcp_call *call, pb_ostream_t *out)
{
	jcp_Time response = jcp_Time_init_zero;
	struct feature_clock clock;

	(void)call;
	if (feature_clock(&clock) != 0)
		return JCP_NOT_READY;
	response.unix_ms = (uint64_t)clock.unix_ms;
	response.utc_offset_min = clock.utc_offset_min;
	_Static_assert(sizeof(response.zone) == sizeof(clock.zone), "copied as a whole");
	memcpy(response.zone, clock.zone, sizeof(response.zone));
	return jcp_encode(out, jcp_Time_fields, &response);
}

const struct jcp_method jcp_time_methods[] = {
	{ JCP_TIME, SET, take_set, give_set, NULL },
	{ JCP_TIME, GET, take_get, give_time, NULL },
	{ 0 },
};
