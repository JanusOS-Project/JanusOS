/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the link's thread (link_bt.c) and the serial service's session around dfu (client.c) have
 * of each other.
 */

#ifndef JANUS_LINK_CLIENT_H
#define JANUS_LINK_CLIENT_H

#include "link/client.h"
#include "link/endpoint.h"
#include "link/link.h"
#include "peer.h"

#include <stdbool.h>
#include <stdint.h>

/* Have the link's thread look again. From any thread (link_bt.c). */
void link_wake(void);

/*
 * The first or the second address of the watch (link_bt.c, link/client.h), its first byte last as
 * Bluetooth has it. false if there is none to make it from
 */
bool link_address(bool second, uint8_t addr[LINK_ADDRESS]);

/* Everything that dfu may be called under (link_bt.c). Not from its own calls */
void link_lock(void);
void link_unlock(void);

/*
 * Give dfu its session, and the key that the program before left. Before anybody can connect.
 * Returns whether this program is to be at the watch's second address (link/client.h)
 */
bool client_start(void);
/* Which one it is at, if it has one of the two */
void client_address(bool second);
/*
 * The link is stopped, dfu's end of it too: leave the key for the next program, or not.
 * Under the link's lock
 */
void client_leave(enum link_next next);
/* No client is known any more. The link's thread, without the lock */
void client_forget(void);
/*
 * A key for a phone that is paired with, whose user was asked then; and JBM's address, as
 * link_endpoint::key has both, with what it returns. Takes the link's lock
 */
int client_new_key(uint8_t key[LINK_KEY], uint8_t boot[LINK_ADDRESS]);
/*
 * The link's thread, under its lock, after what came in: gives dfu the user's answer, sees to the
 * session's times and ends a connection that is to be ended, as one that is stuck. Returns when to
 * look again, 0 for not before something comes
 */
int64_t client_look(struct link_snapshot seen, bool stuck);
/* The link's thread, without the lock: tells who shows the question. As client_look() */
int64_t client_step(void);

/* ---- client_test.c, only with CONFIG_JANUS_LINK_TEST_ANSWER. The link's thread, no lock held */

/* A question begins: say it on the console, and listen there */
void client_test_ask(uint32_t number);
/* What was typed meanwhile, while the question is open. Returns when to look again */
int64_t client_test_step(uint32_t number);
/* It is over */
void client_test_over(void);

/* ---- client_test_peer.c, only with CONFIG_JANUS_LINK_TEST_PEER. Under the link's lock */

/*
 * A question is open, asked on the connection of this generation: answers it with a yes if that
 * connection is the option's client, as link_client_reply() does for a user
 */
void client_test_peer(uint32_t generation, uint32_t number);

#endif
