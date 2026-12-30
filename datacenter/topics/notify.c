// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Notification topics.
 */
#include "datacenter/topics/notify.h"

#include "datacenter/fields.h"

static const struct dc_field summary_fields[] = {
	DC_FIELD(struct dc_notify_summary, count, DC_U16),
	DC_FIELD(struct dc_notify_summary, unread, DC_U16),
};

static const struct dc_field arrived_fields[] = {
	DC_FIELD(struct dc_notify_arrived, id, DC_U32),
	DC_FIELD(struct dc_notify_arrived, app, DC_U8),
	DC_FIELD(struct dc_notify_arrived, title, DC_STR),
};

DC_STATE_DEFINE(dc_notify_summary, "notify/summary", struct dc_notify_summary, summary_fields);
DC_EVENT_DEFINE(dc_notify_arrived, "notify/arrived", struct dc_notify_arrived, 4, arrived_fields);
DC_QUERY_DEFINE(dc_notify_ids, "notify/ids", 0);
DC_QUERY_DEFINE(dc_notify_item, "notify/item", sizeof(uint32_t));
DC_COMMAND_DEFINE(dc_notify_dismiss, "notify/dismiss", sizeof(uint32_t), 0);
