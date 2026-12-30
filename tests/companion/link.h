/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An endpoint in memory (link/endpoint.h), which holds what the watch sends until the test takes
 * it, and the test as the phone at its other end. The endpoint's calls to the watch come from the
 * runner's thread or, for the end of a connection the watch wants to end, from a queue of its own.
 */
#ifndef TESTS_COMPANION_LINK_H
#define TESTS_COMPANION_LINK_H

#include "link/endpoint.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Longest packet either way, and how many the radio holds before send() waits */
#define LINK_PACKET_MAX 244
#define LINK_PACKETS	40

struct mem_link {
	struct link_endpoint endpoint;
	const struct link_endpoint_ops *ops;
	void *user;

	osal_mutex_t lock;
	/* Posted as a packet is there, as one is taken, and as the connection ends */
	osal_sem_t filled, taken, ended;
	osal_work_t closing;
	uint32_t peer;
	uint16_t packet;
	bool open;
	/* The phone is to be forgotten with the end of the connection */
	bool forget;
	uint8_t packets[LINK_PACKETS][LINK_PACKET_MAX];
	uint16_t lengths[LINK_PACKETS];
	unsigned int first, count;

	/* What start() returns */
	int start_rc;
	/* The phone is gone after so many packets more, either way. 0 for never */
	int cut_after;
	/* Phones forgotten, one by one */
	int forgotten;
	/* What key() returns, the address it gives, and how many keys it gave: each byte of one */
	int key_rc;
	uint8_t boot[LINK_ADDRESS];
	int keys;
	/* Of this connection: packets sent, and the longest */
	uint32_t sent;
	size_t longest;
};

/* The endpoints of our own protocol and of the tests' */
extern struct mem_link link_janus, link_lines;

void link_init(void);

/* A phone subscribes: the new connection is the peer */
void link_open(struct mem_link *m, uint16_t packet);
/* It has got another packet size */
void link_resize(struct mem_link *m, uint16_t packet);
/* It is gone */
void link_drop(struct mem_link *m);
/* It sends a packet. If the watch has no room for that, the connection ends: false */
bool link_put(struct mem_link *m, const void *packet, size_t len);
/* The next packet from the watch, within so many ms: its length, 0 without one */
size_t link_get(struct mem_link *m, uint8_t out[LINK_PACKET_MAX], uint32_t timeout_ms);
/*
 * The watch's own side ends the connection, as the firmware's link does: the owner has a second for
 * its last words. Whether it needed less
 */
bool link_leave(struct mem_link *m, enum link_leaving why);
/*
 * Whether the watch knows a phone, connected or not. Until the first call it is still to load its
 * bonds. Forgetting the one there is ends that too
 */
void link_set_known(bool known);
bool link_is_open(struct mem_link *m);
/* Wait until the watch has ended the connection */
bool link_wait_end(struct mem_link *m, uint32_t timeout_ms);

#endif /* TESTS_COMPANION_LINK_H */
