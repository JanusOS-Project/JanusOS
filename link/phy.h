/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * How fast the connection is: packets of 251 bytes and the 2M PHY, asked for as it comes up. A
 * central that has another procedure under way at that moment says no to the PHY, and the
 * connection would stay at half its speed for good. So the answer is looked at, and the PHY asked
 * for again, a few times and no more.
 */

#ifndef JANUS_LINK_PHY_H
#define JANUS_LINK_PHY_H

#include "peer.h"

#include <stdint.h>

struct bt_conn;
struct bt_conn_le_phy_info;

/*
 * The connection is up, on Bluetooth's own thread, which takes what comes in: nothing is asked for
 * there (docs/architecture/threading.md, "Commands to the Bluetooth controller")
 */
void phy_connected(uint32_t generation);
/* What the connection has now, for struct bt_conn_cb */
void phy_updated(struct bt_conn *conn, struct bt_conn_le_phy_info *info);
/*
 * The link's thread, not once the link is about to stop: asks, and again when it is time to. That
 * waits for the controller alone, whatever the central does. Returns when to look again, 0 for not
 * before something comes
 */
int64_t phy_look(struct link_snapshot seen);

#endif
