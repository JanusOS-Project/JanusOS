// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Haptics topics.
 */
#include "datacenter/topics/haptics.h"

#include "datacenter/fields.h"

static const struct dc_field play_fields[] = {
	DC_FIELD(struct dc_haptics_play, pattern, DC_STR),
	DC_FIELD(struct dc_haptics_play, at_ms, DC_U32),
};

DC_COMMAND_DEFINE_FIELDS(dc_haptics_play, "haptics/play", struct dc_haptics_play, 0, play_fields);
DC_COMMAND_DEFINE(dc_haptics_score, "haptics/score", sizeof(struct dc_haptics_score), 0);
