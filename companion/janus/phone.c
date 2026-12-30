// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The phone service, 0x0005, which the phone serves: what the watch asks it for.
 */
#include "janus/session.h"

#include "janus/companion/v1/phone.pb.h"

static enum jcp_status give_ring(const struct companion_request *r, pb_ostream_t *out)
{
	const jcp_RingRequest request = { .duration_s = r->ring.seconds };

	return jcp_encode(out, jcp_RingRequest_fields, &request);
}

const struct jcp_question jcp_ring = { JCP_PHONE, 1, 0, give_ring, NULL };
