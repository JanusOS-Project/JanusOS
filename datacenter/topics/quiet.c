// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Do Not Disturb topics.
 */
#include "datacenter/topics/quiet.h"

#include "datacenter/fields.h"

static const struct dc_field now_fields[] = {
	DC_FIELD(struct dc_quiet_now, on, DC_BOOL),
	DC_FIELD(struct dc_quiet_now, look, DC_U8),
	DC_FIELD(struct dc_quiet_now, day, DC_U8),
	DC_FIELD(struct dc_quiet_now, minute, DC_U16),
};

static const struct dc_field set_fields[] = {
	DC_FIELD(struct dc_quiet_set, choice, DC_U8),
};

DC_STATE_DEFINE(dc_quiet_now, "quiet/now", struct dc_quiet_now, now_fields);
DC_QUERY_DEFINE(dc_quiet_choices, "quiet/choices", 0);
DC_COMMAND_DEFINE_FIELDS(dc_quiet_set, "quiet/set", struct dc_quiet_set, 0, set_fields);
