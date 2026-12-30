/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Connection lifetime and power constraints shared by GATT callbacks and the link worker.
 */

#ifndef JANUS_LINK_PEER_H
#define JANUS_LINK_PEER_H

#include <stdbool.h>
#include <stdint.h>

struct bt_conn;

/* Who listens on the connection: a bit for each endpoint whose notifications the peer asked for */
enum link_listener {
	LINK_SERIAL = 1 << 0,
	LINK_COMPANION = 1 << 1,
};

/* One live peer. Generation rejects stale payloads. A callback that
 * interrupts a quiet decision invalidates the snapshot via revision. */
struct link_snapshot {
	uint32_t generation;
	uint32_t revision;
	uint16_t mtu;
	bool connected;
	/* enum link_listener's bits, 0 while disconnected */
	uint8_t listening;
};

/* The caller keeps a connection reference from successful attach
 * until matching detach. No callback waits on the link worker. */
bool peer_attach(struct bt_conn *conn);
bool peer_detach(struct bt_conn *conn);
struct link_snapshot peer_snapshot(void);
/* Returns an owned reference to the same generation, with all of listeners listening, or NULL. */
struct bt_conn *peer_ref(uint32_t generation, uint8_t listeners);
void peer_subscribed(enum link_listener listener, bool enabled);
void peer_mtu(struct bt_conn *conn, uint16_t mtu);
bool peer_input(struct bt_conn *conn, uint32_t *generation);
/* Cancel the current interval proof on a request or asynchronous rejection. */
bool peer_invalidate_interval(struct bt_conn *conn);
void peer_report(struct bt_conn *conn, uint32_t interval_us, uint16_t latency, uint16_t timeout);
void peer_permit(struct link_snapshot seen, bool quiet);

#endif
