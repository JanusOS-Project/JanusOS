/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The serial service's notifications, which wait for room in the Bluetooth host, but not without an
 * end (link_bt.c).
 */

#ifndef JANUS_LINK_NOTIFY_H
#define JANUS_LINK_NOTIFY_H

#include <stddef.h>
#include <stdint.h>

struct bt_gatt_attr;

/*
 * Send buf to who is connected in this generation (peer.h) and listens to the serial service, by
 * the uptime until, in ms. Under the link's lock, and so never on the system's work queue, which it
 * waits for. buf is the caller's again as it returns. 0; -ETIMEDOUT if the client's radio took too
 * little for that; -ENOTCONN if the connection is gone; or the host's error
 */
int notify_send(uint32_t generation, const struct bt_gatt_attr *attr, const void *buf, size_t len,
		int64_t until);
/* A connection is gone, after peer_detach(). From any thread */
void notify_gone(void);

#endif
