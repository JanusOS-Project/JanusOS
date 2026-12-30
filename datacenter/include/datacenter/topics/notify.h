/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Notification topics, owned by the notify service.
 */
#ifndef DATACENTER_TOPICS_NOTIFY_H
#define DATACENTER_TOPICS_NOTIFY_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Length of a notification title, including the terminator. */
#define DC_NOTIFY_TITLE_LEN 32

/** What the notification center holds. */
struct dc_notify_summary {
	/** Notifications stored. */
	uint16_t count;
	/** Notifications not seen yet; the watch face shows a dot when this is not 0. */
	uint16_t unread;
};

/** A notification just arrived. */
struct dc_notify_arrived {
	/** Its id, for the "notify/item" query. */
	uint32_t id;
	/** Sending app, as the phone reports it. */
	uint8_t app;
	/** Title, usually the sender. */
	char title[DC_NOTIFY_TITLE_LEN];
};

/**
 * @brief Result of the "notify/item" query.
 *
 * The body text follows the struct in the caller's buffer, terminated, cut short if the buffer
 * is too small.
 */
struct dc_notify_item {
	/** The id asked for. */
	uint32_t id;
	/** When it arrived, seconds since the epoch. */
	uint32_t time;
	/** Sending app. */
	uint8_t app;
	/** Title. */
	char title[DC_NOTIFY_TITLE_LEN];
};

/** State "notify/summary". */
extern const struct dc_topic dc_notify_summary;
/** Event "notify/arrived". */
extern const struct dc_topic dc_notify_arrived;
/**
 * Query "notify/ids": ids of the stored notifications, newest first, as uint32_t. No key; as
 * many as fit in the buffer.
 */
extern const struct dc_topic dc_notify_ids;
/** Query "notify/item": one notification. Key: its uint32_t id. Result: struct dc_notify_item. */
extern const struct dc_topic dc_notify_item;
/** Command "notify/dismiss": delete a notification. Arguments: its uint32_t id, 0 for all. */
extern const struct dc_topic dc_notify_dismiss;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_NOTIFY_H */
