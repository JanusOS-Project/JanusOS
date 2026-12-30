// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The owner of link_companion for the tests of the link alone, in place of companion/: it sends
 * each packet back as it came, and what it is told about the phone goes to the console
 * (CONFIG_JANUS_COMPANION_ECHO, tests/scripts/companion_link.py).
 *
 * A packet that begins with one of these bytes is an order instead:
 *   F0 ms.16            wait that long before the next packet, for more than its queue holds
 *   F1 count.16 len.16  send count packets of len bytes, each with its number (16 bits) first
 *   F2 count.16         send count packets as above of 8 bytes, then close the connection
 *   F3 back.16 ms.16    send the order back, wait that long, and forget the phone of the session
 *                       that many before this one
 */
#include "link/endpoint.h"

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <string.h>

LOG_MODULE_REGISTER(echo, CONFIG_JANUS_ECHO_LOG_LEVEL);

#define PACKET_MAX 512
/* More than a window of the protocol's, less than what a phone can write at once */
#define QUEUED	   16
#define STACK_SIZE 2048

enum what {
	INPUT,
	LEAVING,
};

struct item {
	enum what what;
	uint32_t peer;
	uint16_t len;
	uint8_t packet[PACKET_MAX];
};

K_MSGQ_DEFINE(s_items, sizeof(struct item), QUEUED, 4);

static void on_opened(uint32_t peer, uint16_t packet, void *user)
{
	ARG_UNUSED(user);
	LOG_INF("opened peer=%u packet=%u", peer, packet);
}

static void on_resized(uint32_t peer, uint16_t packet, void *user)
{
	ARG_UNUSED(user);
	LOG_INF("resized peer=%u packet=%u", peer, packet);
}

static bool on_input(uint32_t peer, const void *packet, size_t len, void *user)
{
	/* One call at a time (link/endpoint.h) */
	static struct item it;

	ARG_UNUSED(user);
	if (len > sizeof(it.packet))
		return false;
	it.what = INPUT;
	it.peer = peer;
	it.len = (uint16_t)len;
	memcpy(it.packet, packet, len);
	return k_msgq_put(&s_items, &it, K_NO_WAIT) == 0;
}

static void on_closed(uint32_t peer, void *user)
{
	ARG_UNUSED(user);
	/* Nobody waits for these any more, and the next session finds room */
	k_msgq_purge(&s_items);
	LOG_INF("closed peer=%u", peer);
}

static void on_leaving(uint32_t peer, enum link_leaving why, void *user)
{
	static struct item it;

	ARG_UNUSED(user);
	LOG_INF("leaving peer=%u why=%d", peer, why);
	it.what = LEAVING;
	it.peer = peer;
	it.len = 2;
	/* A word that no test sends, and why */
	it.packet[0] = 0xff;
	it.packet[1] = (uint8_t)why;
	k_msgq_put(&s_items, &it, K_NO_WAIT);
}

static void on_known(bool known, void *user)
{
	ARG_UNUSED(user);
	LOG_INF("known=%d link_known=%d", known, link_known());
}

static const struct link_endpoint_ops s_ops = {
	.opened = on_opened,
	.resized = on_resized,
	.input = on_input,
	.closed = on_closed,
	.leaving = on_leaving,
	.known = on_known,
};

static void numbered(uint32_t peer, uint16_t count, uint16_t len)
{
	static uint8_t packet[PACKET_MAX];
	int rc = 0;

	len = CLAMP(len, 2, sizeof(packet));
	for (uint16_t i = 0; i < count && rc == 0; i++) {
		memset(packet, (uint8_t)i, len);
		sys_put_le16(i, packet);
		rc = link_endpoint_send(&link_companion, peer, packet, len);
	}
	LOG_INF("sent %u of %u bytes (%d)", count, len, rc);
}

static void handle(const struct item *it)
{
	uint16_t count = it->len >= 3 ? sys_get_le16(&it->packet[1]) : 0;
	uint16_t len = it->len >= 5 ? sys_get_le16(&it->packet[3]) : 0;
	int rc;

	if (it->what == INPUT && it->len >= 3 && it->packet[0] == 0xf0) {
		k_msleep(count);
		return;
	}
	if (it->what == INPUT && it->len >= 5 && it->packet[0] == 0xf1) {
		numbered(it->peer, count, len);
		return;
	}
	if (it->what == INPUT && it->len >= 3 && it->packet[0] == 0xf2) {
		numbered(it->peer, count, 8);
		link_endpoint_close(&link_companion, it->peer);
		return;
	}
	rc = link_endpoint_send(&link_companion, it->peer, it->packet, it->len);
	if (rc != 0)
		LOG_INF("not sent back to peer=%u (%d)", it->peer, rc);
	if (it->what == INPUT && it->len >= 5 && it->packet[0] == 0xf3) {
		k_msleep(len);
		LOG_INF("forget peer=%u", it->peer - count);
		link_endpoint_forget(&link_companion, it->peer - count);
		return;
	}
	if (it->what == LEAVING)
		link_endpoint_close(&link_companion, it->peer);
}

static void run(void *a, void *b, void *c)
{
	static struct item it;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		/* on_closed()'s purge ends the wait as well, without an item */
		if (k_msgq_get(&s_items, &it, K_FOREVER) == 0)
			handle(&it);
	}
}

/* Before the link, as companion/ does: a phone may be there before the thread's first turn */
static int start(void)
{
	return link_endpoint_start(&link_companion, &s_ops, NULL);
}

SYS_INIT(start, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

/*
 * Below the threads that the watchdog watches: the board's serial line costs the CPU more than half
 * of its time (docs/development/testing.md), and an echo as fast as it goes leaves the others none
 */
K_THREAD_DEFINE(companion_echo, STACK_SIZE, run, NULL, NULL, NULL, K_PRIO_PREEMPT(32), 0, 0);
