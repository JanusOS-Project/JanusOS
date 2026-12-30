// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Watch face topics.
 */
#include "datacenter/topics/face.h"

#include "datacenter/fields.h"

static const struct dc_field clock_fields[] = {
	DC_FIELD(struct dc_face_clock, second, DC_U8),
};

/* In the order of the DC_FACE_WATCHFACE_* numbers: the set command's mask follows them */
static const struct dc_field watchface_fields[] = {
	[DC_FACE_WATCHFACE_NAME] = DC_FIELD(struct dc_face_watchface, name, DC_STR),
	[DC_FACE_WATCHFACE_OPT0] = DC_FIELD(struct dc_face_watchface, opt0, DC_U8),
	[DC_FACE_WATCHFACE_OPT1] = DC_FIELD(struct dc_face_watchface, opt1, DC_U8),
	[DC_FACE_WATCHFACE_OPT2] = DC_FIELD(struct dc_face_watchface, opt2, DC_U8),
	[DC_FACE_WATCHFACE_OPT3] = DC_FIELD(struct dc_face_watchface, opt3, DC_U8),
	[DC_FACE_WATCHFACE_SLOT0] = DC_FIELD(struct dc_face_watchface, slot0, DC_U8),
	[DC_FACE_WATCHFACE_SLOT1] = DC_FIELD(struct dc_face_watchface, slot1, DC_U8),
	[DC_FACE_WATCHFACE_SLOT2] = DC_FIELD(struct dc_face_watchface, slot2, DC_U8),
	[DC_FACE_WATCHFACE_SLOT3] = DC_FIELD(struct dc_face_watchface, slot3, DC_U8),
};

DC_STATE_DEFINE(dc_face_clock, "face/clock", struct dc_face_clock, clock_fields);
DC_STATE_DEFINE(dc_face_watchface, "face/watchface", struct dc_face_watchface, watchface_fields);
DC_SET_DEFINE(dc_face_watchface_set, "face/watchface_set", struct dc_face_watchface,
	      watchface_fields);

/* The header's argument struct is what the command takes */
_Static_assert(sizeof(struct dc_face_watchface_set) == DC_SET_ARGS_SIZE(struct dc_face_watchface),
	       "face/watchface_set arguments");
