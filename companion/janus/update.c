// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The update service, 0x0021: a key for the link's serial service, over which the app then does
 * what the web page does (docs/architecture/link-session.md).
 */
#include "janus/session.h"

#include "janus/companion/v1/update.pb.h"

#include <string.h>

static enum jcp_status take_begin(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	int valid_s;

	if (!jcp_decode_empty(in))
		return JCP_INVALID;
	valid_s = companion_session_key(s->host, call->note.update.key, call->note.update.boot);
	if (valid_s < 0)
		return JCP_FAILED;
	call->note.update.valid_s = (uint16_t)valid_s;
	return JCP_OK;
}

static enum jcp_status give_begin(const struct jcp_call *call, pb_ostream_t *out)
{
	static const uint8_t none[COMPANION_ADDRESS];
	jcp_BeginUpdateResponse response = { .valid_s = call->note.update.valid_s };

	_Static_assert(sizeof(response.key.bytes) == COMPANION_KEY &&
			       sizeof(response.boot_address.bytes) == COMPANION_ADDRESS,
		       "both are copied as a whole");
	response.key.size = COMPANION_KEY;
	memcpy(response.key.bytes, call->note.update.key, COMPANION_KEY);
	if (memcmp(call->note.update.boot, none, COMPANION_ADDRESS) != 0) {
		response.boot_address.size = COMPANION_ADDRESS;
		memcpy(response.boot_address.bytes, call->note.update.boot, COMPANION_ADDRESS);
	}
	return jcp_encode(out, jcp_BeginUpdateResponse_fields, &response);
}

const struct jcp_method jcp_update_methods[] = {
	{ JCP_UPDATE, 1, take_begin, give_begin, NULL },
	{ 0 },
};
