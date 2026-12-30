// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The endpoint in memory, link.h.
 */
#include "link.h"

#include "../common/check.h"

#include <errno.h>
#include <string.h>

static int on_start(const struct link_endpoint *e, const struct link_endpoint_ops *ops, void *user);
static int on_send(const struct link_endpoint *e, uint32_t peer, const void *packet, size_t len);
static void on_close(const struct link_endpoint *e, uint32_t peer);
static void on_forget(const struct link_endpoint *e, uint32_t peer);
static int on_key(const struct link_endpoint *e, uint32_t peer, uint8_t key[LINK_KEY],
		  uint8_t boot[LINK_ADDRESS]);

struct mem_link link_janus = {
	.endpoint = { .name = "memory",
		      .start = on_start,
		      .send = on_send,
		      .close = on_close,
		      .forget = on_forget,
		      .key = on_key },
};
struct mem_link link_lines = {
	.endpoint = { .name = "lines",
		      .start = on_start,
		      .send = on_send,
		      .close = on_close,
		      .forget = on_forget,
		      .key = on_key },
};

static osal_workq_t s_radio;
/* Whether there is a phone; -1 while the bonds are not loaded */
static int s_known = -1;

static struct mem_link *link_of(const struct link_endpoint *e)
{
	return e == &link_janus.endpoint ? &link_janus : &link_lines;
}

/* The end, whoever wants it: closed() once for each opened() */
static void end(struct mem_link *m)
{
	uint32_t peer;
	bool was, forget;

	osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
	was = m->open;
	peer = m->peer;
	m->open = false;
	forget = m->forget;
	m->forget = false;
	osal_mutex_unlock(m->lock);
	if (was) {
		osal_sem_post(m->taken);
		m->ops->closed(peer, m->user);
	}
	if (forget) {
		m->forgotten++;
		link_set_known(false);
	}
	if (was)
		osal_sem_post(m->ended);
}

static void closing_work(void *arg)
{
	end(arg);
}

/* A packet has gone through */
static void count_down(struct mem_link *m)
{
	if (m->cut_after > 0 && --m->cut_after == 0)
		osal_work_submit(m->closing);
}

static int on_start(const struct link_endpoint *e, const struct link_endpoint_ops *ops, void *user)
{
	struct mem_link *m = link_of(e);

	if (m->start_rc != 0)
		return m->start_rc;
	m->ops = ops;
	m->user = user;
	if (s_known >= 0)
		ops->known(s_known > 0, user);
	return 0;
}

static int on_send(const struct link_endpoint *e, uint32_t peer, const void *packet, size_t len)
{
	struct mem_link *m = link_of(e);

	for (;;) {
		bool open, room;

		osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
		open = m->open && m->peer == peer;
		room = m->count < LINK_PACKETS;
		if (open && room && len <= m->packet) {
			unsigned int at = (m->first + m->count) % LINK_PACKETS;

			memcpy(m->packets[at], packet, len);
			m->lengths[at] = (uint16_t)len;
			m->count++;
			m->sent++;
			if (len > m->longest)
				m->longest = len;
		}
		osal_mutex_unlock(m->lock);
		if (!open)
			return -ENOTCONN;
		if (len > m->packet)
			return -EMSGSIZE;
		if (room)
			break;
		/* The radio is busy until the phone takes one, or is gone */
		osal_sem_wait(m->taken, OSAL_WAIT_FOREVER);
	}
	osal_sem_post(m->filled);
	count_down(m);
	return 0;
}

static void on_close(const struct link_endpoint *e, uint32_t peer)
{
	struct mem_link *m = link_of(e);

	if (peer == m->peer)
		osal_work_submit(m->closing);
}

static void on_forget(const struct link_endpoint *e, uint32_t peer)
{
	struct mem_link *m = link_of(e);

	if (peer != m->peer)
		return;
	osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
	m->forget = true;
	osal_mutex_unlock(m->lock);
	osal_work_submit(m->closing);
}

static int on_key(const struct link_endpoint *e, uint32_t peer, uint8_t key[LINK_KEY],
		  uint8_t boot[LINK_ADDRESS])
{
	struct mem_link *m = link_of(e);

	if (!link_is_open(m) || peer != m->peer)
		return -ENOTCONN;
	if (m->key_rc < 0)
		return m->key_rc;
	memset(key, ++m->keys, LINK_KEY);
	memcpy(boot, m->boot, LINK_ADDRESS);
	return m->key_rc;
}

void link_init(void)
{
	struct mem_link *links[] = { &link_janus, &link_lines };

	s_radio = osal_workq_create("radio", 4096, 9);
	for (size_t i = 0; i < 2; i++) {
		links[i]->lock = osal_mutex_create();
		links[i]->filled = osal_sem_create(0, LINK_PACKETS + 1);
		links[i]->taken = osal_sem_create(0, 1);
		links[i]->ended = osal_sem_create(0, 1);
		links[i]->closing = osal_work_create(s_radio, closing_work, links[i]);
	}
}

void link_open(struct mem_link *m, uint16_t packet)
{
	CHECK(!m->open);
	osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
	m->peer++;
	m->packet = packet;
	m->open = true;
	m->count = 0;
	m->sent = 0;
	m->longest = 0;
	osal_mutex_unlock(m->lock);
	while (osal_sem_wait(m->filled, OSAL_NO_WAIT) == OSAL_OK)
		;
	(void)osal_sem_wait(m->taken, OSAL_NO_WAIT);
	(void)osal_sem_wait(m->ended, OSAL_NO_WAIT);
	m->ops->opened(m->peer, packet, m->user);
}

void link_resize(struct mem_link *m, uint16_t packet)
{
	osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
	m->packet = packet;
	osal_mutex_unlock(m->lock);
	m->ops->resized(m->peer, packet, m->user);
}

void link_drop(struct mem_link *m)
{
	end(m);
}

bool link_leave(struct mem_link *m, enum link_leaving why)
{
	uint32_t peer = m->peer;
	bool in_time = true;

	if (!link_is_open(m))
		return true;
	m->ops->leaving(peer, why, m->user);
	for (int ms = 0; link_is_open(m) && in_time; ms++) {
		osal_sleep_ms(1);
		in_time = ms < 1000;
	}
	end(m);
	return in_time;
}

bool link_known(void)
{
	return s_known > 0;
}

void link_set_known(bool known)
{
	struct mem_link *links[] = { &link_janus, &link_lines };

	if (s_known == (int)known)
		return;
	s_known = known;
	for (size_t i = 0; i < 2; i++) {
		if (links[i]->ops != NULL)
			links[i]->ops->known(known, links[i]->user);
	}
	osal_sleep_ms(1);
}

bool link_put(struct mem_link *m, const void *packet, size_t len)
{
	bool ok = link_is_open(m) && m->ops->input(m->peer, packet, len, m->user);

	if (ok)
		count_down(m);
	else
		end(m);
	return ok;
}

size_t link_get(struct mem_link *m, uint8_t out[LINK_PACKET_MAX], uint32_t timeout_ms)
{
	size_t len = 0;

	(void)osal_sem_wait(m->filled, timeout_ms);
	osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
	if (m->count > 0) {
		len = m->lengths[m->first];
		memcpy(out, m->packets[m->first], len);
		m->first = (m->first + 1) % LINK_PACKETS;
		m->count--;
	}
	osal_mutex_unlock(m->lock);
	osal_sem_post(m->taken);
	return len;
}

bool link_is_open(struct mem_link *m)
{
	bool open;

	osal_mutex_lock(m->lock, OSAL_WAIT_FOREVER);
	open = m->open;
	osal_mutex_unlock(m->lock);
	return open;
}

bool link_wait_end(struct mem_link *m, uint32_t timeout_ms)
{
	return !link_is_open(m) || osal_sem_wait(m->ended, timeout_ms) == OSAL_OK;
}
