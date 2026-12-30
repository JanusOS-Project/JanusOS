/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the companion's two parts, its GATT service (companion.c) and the pairing (pairing.c), and
 * the link's thread (link_bt.c) have of each other. Only with CONFIG_JANUS_COMPANION.
 *
 * The link's thread alone ends connections, answers pairings and deletes bonds: the others leave a
 * note and wake it. It calls the two steps each time it looks.
 */

#ifndef JANUS_LINK_COMPANION_H
#define JANUS_LINK_COMPANION_H

#include "client.h"
#include "link/endpoint.h"
#include "peer.h"

#include <zephyr/bluetooth/addr.h>

#include <stdbool.h>
#include <stdint.h>

/* 4a43xxxx-5a1e-4f7b-9d2c-6b0f3e8a71d5: the service is 1, its characteristics follow */
#define LINK_COMPANION_UUID(n) \
	BT_UUID_128_ENCODE(0x4a430000 + (n), 0x5a1e, 0x4f7b, 0x9d2c, 0x6b0f3e8a71d5)

/* How long a companion that is told to leave has for its last words to be on the air */
#define LEAVE_MS 1000

/* ---- companion.c. The link's thread, or link_stop()'s: */

/* End the connection if it was asked for. Returns when to look again, 0 for not before a wake */
int64_t companion_step(struct link_snapshot seen);
/*
 * Whether a packet has moved since the last call, one to the phone counting only on a fast
 * connection: a slow one takes a single event as it is, and a phone that asks for more speaks
 */
bool companion_moved(bool quiet);
/* Whether a packet to the phone is not out yet */
bool companion_busy(void);
/*
 * Tell a session's owner that the link is about to end it, and why. Whether it may have something
 * to say: companion_left() is then to be waited for, LEAVE_MS at most
 */
bool companion_leave(enum link_leaving why);
/* Whether there is no session, or its owner has closed it and its last packet is out */
bool companion_left(void);
/* Whether a phone is bonded, from when the bonds are loaded on; the same again is no news */
void companion_known(bool known);

/* On Bluetooth's thread: */
void companion_resized(uint16_t packet);
void companion_disconnected(void);

/* ---- pairing.c. In link_start(), Bluetooth up and nothing advertised yet: 0, or negative errno */
int pairing_start(void);
/* The link's thread: as companion_step() */
int64_t pairing_step(struct link_snapshot seen);
/* Whether one is under way, from the phone's request on. From any thread. */
bool pairing_busy(void);
/* Delete one phone's bond, by its identity, as soon as companion_left(). From any thread. */
void pairing_forget(const bt_addr_le_t *phone);
/* On Bluetooth's thread */
void pairing_disconnected(void);

#endif
