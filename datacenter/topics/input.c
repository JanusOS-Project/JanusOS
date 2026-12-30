// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Input topics.
 */
#include "datacenter/topics/input.h"

#include "datacenter/fields.h"

static const struct dc_field key_fields[] = {
	DC_FIELD(struct dc_input_key, key, DC_U8),
	DC_FIELD(struct dc_input_key, action, DC_U8),
};

DC_EVENT_DEFINE(dc_input_key, "input/key", struct dc_input_key, 8, key_fields);
