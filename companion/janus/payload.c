// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A message's payload, by nanopb. The types it fills are zeroed first, so what is absent is at its
 * default.
 */
#include "janus/session.h"

#include <pb_decode.h>
#include <pb_encode.h>

bool jcp_decode(pb_istream_t *in, const pb_msgdesc_t *fields, void *out)
{
	return pb_decode(in, fields, out);
}

bool jcp_decode_empty(pb_istream_t *in)
{
	pb_wire_type_t type;
	uint32_t tag;
	bool eof;

	while (pb_decode_tag(in, &type, &tag, &eof)) {
		if (tag == 0 || !pb_skip_field(in, type))
			return false;
	}
	return eof;
}

enum jcp_status jcp_encode(pb_ostream_t *out, const pb_msgdesc_t *fields, const void *in)
{
	return pb_encode(out, fields, in) ? JCP_OK : JCP_NO_ROOM;
}
