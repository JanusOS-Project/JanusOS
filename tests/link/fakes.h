/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The connection of main.c, which notify.c uses as well.
 */

#ifndef JANUS_TEST_LINK_FAKES_H
#define JANUS_TEST_LINK_FAKES_H

#include "peer.h"

#include <zephyr/bluetooth/conn.h>

struct bt_conn {
	int refs;
	bt_security_t security;
	bt_addr_le_t dst;
};

/* The one connection Zephyr has a place for, and what peer.c says of it */
extern struct bt_conn t_conn;
extern struct link_snapshot t_seen;

/* notify.c */
void test_notify(void);

#endif
