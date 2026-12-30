// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * See notify.h. The host waits for a buffer without an end, and a radio that acknowledges nothing
 * gives none back for as long as it keeps the connection. Under the link's lock that is a hang to
 * the watchdog, which anybody in range could bring about. So what the host has of ours is counted
 * here, and waited for here.
 */
#include "notify.h"

#include "peer.h"

#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdbool.h>

/* One buffer less than the host has, for its own answers */
#define ROOM (CONFIG_BT_ATT_TX_COUNT - 1)
/* Its answers to somebody who asks and acknowledges nothing may have the others too: tried again */
#define AGAIN_MS 50
BUILD_ASSERT(ROOM > 0, "the link and the host's own answers need a buffer each");

/* What of ours the host has not sent yet, of one connection */
static struct k_spinlock s_lock;
static struct {
	uint32_t generation;
	unsigned int n;
} s_out;
/* One was sent, or the connection is gone */
static K_SEM_DEFINE(s_room, 0, 1);

/* One of the notifications of this connection is with the host no more */
static void on_sent(struct bt_conn *conn, void *user)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	ARG_UNUSED(conn);
	if (s_out.generation == POINTER_TO_UINT(user) && s_out.n > 0)
		s_out.n--;
	k_spin_unlock(&s_lock, key);
	k_sem_give(&s_room);
}

void notify_gone(void)
{
	k_sem_give(&s_room);
}

static int room(uint32_t generation, int64_t until)
{
	for (;;) {
		k_spinlock_key_t key = k_spin_lock(&s_lock);
		bool free;

		if (s_out.generation != generation) {
			s_out.generation = generation;
			s_out.n = 0;
		}
		free = s_out.n < ROOM;
		s_out.n += free;
		k_spin_unlock(&s_lock, key);
		if (free)
			return 0;
		if (k_sem_take(&s_room, K_TIMEOUT_ABS_MS(until)) != 0)
			return -ETIMEDOUT;
		if (!peer_snapshot().connected || peer_snapshot().generation != generation)
			return -ENOTCONN;
	}
}

/*
 * On every other thread the host waits, on the system's work queue it fails with -ENOMEM: so it is
 * called there. Whoever called waits for that, and holds the connection and the bytes meanwhile
 */
static struct {
	struct bt_conn *conn;
	struct bt_gatt_notify_params *params;
	int rc;
} s_job;

static void work(struct k_work *item)
{
	ARG_UNUSED(item);
	s_job.rc = bt_gatt_notify_cb(s_job.conn, s_job.params);
}

static K_WORK_DEFINE(s_work, work);

static int hand_over(struct bt_conn *conn, struct bt_gatt_notify_params *params)
{
	struct k_work_sync sync;

	s_job.conn = conn;
	s_job.params = params;
	(void)k_work_submit(&s_work);
	(void)k_work_flush(&s_work, &sync);
	return s_job.rc;
}

int notify_send(uint32_t generation, const struct bt_gatt_attr *attr, const void *buf, size_t len,
		int64_t until)
{
	struct bt_gatt_notify_params params = {
		.attr = attr,
		.data = buf,
		.len = len,
		.func = on_sent,
		.user_data = UINT_TO_POINTER(generation),
	};
	struct bt_conn *conn;
	int rc = room(generation, until);

	if (rc != 0)
		return rc;
	conn = peer_ref(generation, LINK_SERIAL);
	rc = conn != NULL ? hand_over(conn, &params) : -ENOTCONN;
	while (rc == -ENOMEM && k_uptime_get() < until) {
		k_msleep(AGAIN_MS);
		rc = hand_over(conn, &params);
	}
	if (conn != NULL)
		bt_conn_unref(conn);
	if (rc != 0)
		on_sent(NULL, params.user_data);
	return rc == -ENOMEM ? -ETIMEDOUT : rc;
}
