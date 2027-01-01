// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_JANUS_LINK_TEST_PEER, for tests only: one client is let in with nobody at the watch, known
 * by the public address of the connection that asks. Apart from client_test.c: a watch without a
 * cable must not listen to its console, where a pin that nothing drives could type a "y".
 */

#include "client.h"

#include <zephyr/bluetooth/addr.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/logging/log.h>

LOG_MODULE_DECLARE(link, CONFIG_JANUS_LINK_LOG_LEVEL);

void client_test_peer(uint32_t generation, uint32_t number)
{
	bt_addr_le_t peer = { .type = BT_ADDR_LE_PUBLIC };
	struct bt_conn *conn = peer_ref(generation, 0);
	bool same;

	/* The client that asks has gone, and maybe another is there */
	if (conn == NULL)
		return;
	/* link/CMakeLists.txt has looked at the digits */
	same = bt_addr_from_str(CONFIG_JANUS_LINK_TEST_PEER, &peer.a) == 0 &&
	       bt_addr_le_eq(bt_conn_get_dst(conn), &peer);
	bt_conn_unref(conn);
	if (same && link_client_reply(number, true))
		LOG_WRN("TEST: a client is let in by CONFIG_JANUS_LINK_TEST_PEER, not by the user");
}
