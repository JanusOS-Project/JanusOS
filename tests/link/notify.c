// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The notifications of the serial service (link/notify.h): how long one waits for room in the host,
 * and that one which is still on its way as the connection goes is nobody's.
 */
#include "notify.h"
#include "common/check.h"
#include "fakes.h"

#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <limits.h>
#include <string.h>

/* As link/notify.c has it: the host's buffers less one */
#define ROOM (CONFIG_BT_ATT_TX_COUNT - 1)

static const struct bt_gatt_attr t_attr;

/* ---- Zephyr's host */

static struct {
	/* How many it refuses for want of a buffer, and what it says to the others */
	int full;
	int rc;
	unsigned int calls, taken;
	struct bt_gatt_notify_params last;
	uint8_t bytes[4];
} t_host;

struct link_snapshot peer_snapshot(void)
{
	return t_seen;
}

int bt_gatt_notify_cb(struct bt_conn *conn, struct bt_gatt_notify_params *params)
{
	/* On any other thread it may wait without an end */
	CHECK(k_current_get() == k_work_queue_thread_get(&k_sys_work_q));
	CHECK(conn == &t_conn);
	CHECK_EQ(conn->refs, 1);
	CHECK(params->attr == &t_attr);
	t_host.calls++;
	t_host.last = *params;
	memcpy(t_host.bytes, params->data, MIN(params->len, sizeof(t_host.bytes)));
	if (!t_seen.connected)
		return -ENOTCONN;
	if (t_host.full > 0) {
		t_host.full--;
		return -ENOMEM;
	}
	if (t_host.rc == 0)
		t_host.taken++;
	return t_host.rc;
}

/* The radio has sent one of this generation */
static void sent(uint32_t generation)
{
	t_host.last.func(&t_conn, UINT_TO_POINTER(generation));
}

/* ---- the link's thread */

static K_SEM_DEFINE(t_go, 0, 1);
static struct {
	uint32_t generation;
	int64_t until;
	uint8_t bytes[4];
	volatile bool busy;
	int rc;
	int64_t at;
} t_send;

static void sender(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_sem_take(&t_go, K_FOREVER);
		t_send.rc = notify_send(t_send.generation, &t_attr, t_send.bytes,
					sizeof(t_send.bytes), t_send.until);
		t_send.at = k_uptime_get();
		/* The caller's again: whoever reads them now reads something else */
		memset(t_send.bytes, 0xff, sizeof(t_send.bytes));
		t_send.busy = false;
	}
}

K_THREAD_DEFINE(t_sender, 1024, sender, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, 0);

/* Begin to send, with so much time, and give the thread a moment */
static void begin(uint32_t ms)
{
	CHECK(!t_send.busy);
	t_send.generation = t_seen.generation;
	t_send.until = k_uptime_get() + ms;
	memcpy(t_send.bytes, "abcd", sizeof(t_send.bytes));
	t_send.busy = true;
	k_sem_give(&t_go);
	k_msleep(10);
}

static int send(void)
{
	begin(0);
	CHECK(!t_send.busy);
	CHECK_EQ(t_conn.refs, 0);
	return t_send.rc;
}

static void fresh(void)
{
	t_seen.generation++;
	t_seen.connected = true;
	t_seen.listening = LINK_SERIAL;
	memset(&t_host, 0, sizeof(t_host));
}

static void gone(void)
{
	t_seen.connected = false;
	t_seen.listening = 0;
	notify_gone();
	k_msleep(10);
}

static void fill(void)
{
	for (int i = 0; i < ROOM; i++)
		CHECK_EQ(send(), 0);
	CHECK_EQ(t_host.taken, ROOM);
}

/* ---- the tests */

static void test_room(void)
{
	int64_t since;

	/* What fits goes at once, the next one waits as long as it may */
	fresh();
	fill();
	CHECK(memcmp(t_host.bytes, "abcd", 4) == 0);
	since = k_uptime_get();
	begin(3000);
	CHECK(t_send.busy);
	k_msleep(2900);
	CHECK(t_send.busy);
	k_msleep(200);
	CHECK(!t_send.busy);
	CHECK_EQ(t_send.rc, -ETIMEDOUT);
	CHECK(t_send.at >= since + 3000);
	CHECK_EQ(t_host.calls, ROOM);
	CHECK_EQ(t_conn.refs, 0);

	/* or until the radio has sent one */
	begin(3000);
	k_msleep(1000);
	CHECK(t_send.busy);
	sent(t_seen.generation);
	k_msleep(10);
	CHECK(!t_send.busy);
	CHECK_EQ(t_send.rc, 0);
	CHECK_EQ(t_host.taken, ROOM + 1);
	CHECK_EQ(send(), -ETIMEDOUT);
	gone();
}

/* The host's own answers have the buffers that are ours by the count */
static void test_no_buffer(void)
{
	int64_t since;

	fresh();
	t_host.full = 4;
	since = k_uptime_get();
	begin(3000);
	CHECK(t_send.busy);
	k_msleep(400);
	CHECK(!t_send.busy);
	CHECK_EQ(t_send.rc, 0);
	CHECK(t_send.at >= since + 200);
	CHECK_EQ(t_host.calls, 5);

	t_host.full = INT_MAX;
	since = k_uptime_get();
	begin(3000);
	k_msleep(3200);
	CHECK(!t_send.busy);
	CHECK_EQ(t_send.rc, -ETIMEDOUT);
	CHECK(t_send.at >= since + 3000);
	CHECK_EQ(t_conn.refs, 0);

	/* What it did not take is no longer counted, whatever its reason */
	t_host.full = 0;
	t_host.rc = -EINVAL;
	for (int i = 0; i < 2 * ROOM; i++)
		CHECK_EQ(send(), -EINVAL);
	t_host.rc = 0;
	for (int i = 0; i < ROOM - 1; i++)
		CHECK_EQ(send(), 0);
	CHECK_EQ(send(), -ETIMEDOUT);
	gone();
}

/* The connection goes: nobody waits any longer, and the next client begins anew */
static void test_gone(void)
{
	uint32_t old;
	unsigned int calls;

	fresh();
	fill();
	old = t_seen.generation;
	begin(3000);
	CHECK(t_send.busy);
	gone();
	CHECK(!t_send.busy);
	CHECK_EQ(t_send.rc, -ENOTCONN);

	/* The host may never say what became of the old ones, or late, which is not of these */
	fresh();
	fill();
	sent(old);
	CHECK_EQ(send(), -ETIMEDOUT);

	/* An answer to the one before is not for the one who is connected now */
	calls = t_host.calls;
	sent(t_seen.generation);
	CHECK_EQ(notify_send(old, &t_attr, "old", 3, k_uptime_get()), -ENOTCONN);
	CHECK_EQ(t_host.calls, calls);
	/* Nor for one who has not asked for any */
	t_seen.listening = LINK_COMPANION;
	CHECK_EQ(send(), -ENOTCONN);
	CHECK_EQ(t_host.calls, calls);
	gone();
}

static K_SEM_DEFINE(t_release, 0, 1);

static void block(struct k_work *work)
{
	ARG_UNUSED(work);
	k_sem_take(&t_release, K_FOREVER);
}

static K_WORK_DEFINE(t_block, block);

/* The same with the notification still in the system's work queue, which is busy with something */
static void test_queued(void)
{
	fresh();
	(void)k_work_submit(&t_block);
	begin(3000);
	CHECK(t_send.busy);
	CHECK_EQ(t_host.calls, 0);
	gone();
	/*
	 * Its connection stays held, and Zephyr has no place for the next client before it is given
	 * back. The bytes stay as they are too, as send() is not back
	 */
	CHECK(t_send.busy);
	CHECK_EQ(t_conn.refs, 1);
	k_sem_give(&t_release);
	k_msleep(10);
	CHECK(!t_send.busy);
	CHECK_EQ(t_send.rc, -ENOTCONN);
	CHECK_EQ(t_conn.refs, 0);
	CHECK_EQ(t_host.calls, 1);
	CHECK_EQ(t_host.taken, 0);
	CHECK(memcmp(t_host.bytes, "abcd", 4) == 0);

	fresh();
	fill();
	gone();
}

void test_notify(void)
{
	test_room();
	test_no_buffer();
	test_gone();
	test_queued();
}
