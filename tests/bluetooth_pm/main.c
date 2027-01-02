// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Observe the native host command lifetime and transport deferrals.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/buf.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/device.h>
#include <zephyr/drivers/bluetooth.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/pm.h>
#include <zephyr/random/random.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "hci_sf32lb_flow.h"
#include "../../link/peer.h"

/* These virtual controllers have no entropy peripheral. */
int bt_rand(void *buf, size_t len)
{
	sys_rand_get(buf, len);
	return 0;
}

static atomic_t acquisitions;

void __real_pm_policy_device_power_lock_get(const struct device *dev);
void __wrap_pm_policy_device_power_lock_get(const struct device *dev);

void __wrap_pm_policy_device_power_lock_get(const struct device *dev)
{
	__real_pm_policy_device_power_lock_get(dev);
	if (dev == DEVICE_DT_GET(DT_CHOSEN(zephyr_bt_hci)))
		atomic_inc(&acquisitions);
}

/* Exercise real state accounting on the emulator without a platform
 * sleep implementation. Actual entry here would be a test failure. */
const struct pm_state_info *pm_policy_next_state(uint8_t cpu, int32_t ticks)
{
	ARG_UNUSED(cpu);
	ARG_UNUSED(ticks);
	return NULL;
}

void pm_state_set(enum pm_state state, uint8_t id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(id);
	zassert_unreachable();
}

void pm_state_exit_post_ops(enum pm_state state, uint8_t id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(id);
	zassert_unreachable();
}

static void balanced(const struct ztest_unit_test *test, void *fixture)
{
	ARG_UNUSED(test);
	ARG_UNUSED(fixture);
	if (IS_ENABLED(CONFIG_TEST_CTLR_STOPS) || IS_ENABLED(CONFIG_TEST_SEND_BLOCKS))
		return;
	if (!bt_is_ready())
		zassert_false(pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0));
}

ZTEST_RULE(hci_lifetime, NULL, balanced);

ZTEST(bluetooth_pm, test_host_constraints)
{
	struct net_buf *response = NULL;
	atomic_val_t before;

	if (IS_ENABLED(CONFIG_TEST_CTLR_STOPS) || IS_ENABLED(CONFIG_TEST_SEND_BLOCKS) ||
	    IS_ENABLED(CONFIG_TEST_DRIVER_NO_CLOSE))
		ztest_test_skip();
	if (!bt_is_ready())
		zassert_ok(bt_enable(NULL));
	before = atomic_get(&acquisitions);
	zassert_ok(bt_hci_cmd_send_sync(BT_HCI_OP_READ_BD_ADDR, NULL, &response));
	net_buf_unref(response);
	zassert_true(atomic_get(&acquisitions) > before);
	zassert_false(pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0));
	zassert_ok(bt_disable());
}

ZTEST(bluetooth_pm, test_transport)
{
	struct sf32lb_hci_flow flow = { .ready = true, .tx_idle = true };

	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_CLEAR);
	flow.ready = false;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.ready = true;
	flow.type = BT_HCI_H4_EVT;
	flow.remaining = 2;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.type = 0;
	flow.remaining = 0;
	flow.rx_buf = true;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.rx_buf = false;
	flow.discard = 3;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.discard = 0;
	flow.signalled = true;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.signalled = false;
	flow.tx_fifo = true;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.tx_fifo = false;
	flow.rx_fifo = true;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_EVENT);
	flow.rx_fifo = false;
	flow.tx_idle = false;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_RETRY);
	flow.tx_idle = true;
	flow.unread = 1;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_RETRY);
	flow.unread = 0;
	flow.tx_buf = true;
	zassert_equal(sf32lb_hci_wait(&flow), SF32LB_HCI_RETRY);
}

static bool blocked(void)
{
	return pm_policy_state_lock_is_active(PM_STATE_SUSPEND_TO_IDLE, 0);
}

ZTEST(bluetooth_pm, test_peer)
{
	/* Identities are opaque until the worker asks for a live reference.
	 * No operation in this test takes a Bluetooth reference. */
	static uintptr_t first, second;
	struct bt_conn *a = (struct bt_conn *)&first;
	struct bt_conn *b = (struct bt_conn *)&second;
	struct link_snapshot old;
	uint32_t generation;

	zassert_true(peer_attach(a));
	zassert_false(peer_attach(b));
	zassert_true(peer_invalidate_interval(a));
	peer_permit(peer_snapshot(), true);
	zassert_true(blocked());
	peer_report(a, 15000, 0, 400);
	peer_permit(peer_snapshot(), true);
	zassert_true(blocked());
	peer_report(a, 90000, 4, 90);
	peer_permit(peer_snapshot(), true);
	zassert_true(blocked());
	peer_report(a, 90000, 4, 400);
	peer_permit(peer_snapshot(), false);
	zassert_true(blocked());
	old = peer_snapshot();
	peer_permit(old, true);
	zassert_false(blocked());
	/* A refusal can race with the worker's quiet decision. */
	zassert_true(peer_invalidate_interval(a));
	peer_permit(old, true);
	zassert_true(blocked());
	peer_permit(peer_snapshot(), true);
	zassert_true(blocked());
	peer_report(a, 90000, 4, 400);
	old = peer_snapshot();
	peer_permit(old, true);
	zassert_false(blocked());
	zassert_true(peer_input(a, &generation));
	zassert_equal(generation, old.generation);
	peer_permit(old, true);
	zassert_true(blocked());
	peer_permit(peer_snapshot(), true);
	zassert_false(blocked());
	peer_report(a, 15000, 0, 400);
	zassert_true(blocked());
	zassert_true(peer_detach(a));
	zassert_false(blocked());
	zassert_true(peer_attach(b));
	zassert_false(peer_input(a, &generation));
	peer_report(a, 90000, 4, 400);
	peer_permit(peer_snapshot(), true);
	zassert_true(blocked());
	peer_report(b, 60000, 0, 400);
	peer_permit(old, true);
	zassert_true(blocked());
	peer_permit(peer_snapshot(), true);
	zassert_false(blocked());
	zassert_false(peer_invalidate_interval(a));
	zassert_false(blocked());
	zassert_true(peer_detach(b));
	zassert_false(peer_detach(b));
	zassert_false(blocked());
}

/* Two endpoints on one connection: neither speaks for the other, both are over with it */
ZTEST(bluetooth_pm, test_listeners)
{
	static uintptr_t id;
	struct bt_conn *conn = (struct bt_conn *)&id;
	struct link_snapshot seen;

	/* Nobody to listen without a connection */
	peer_subscribed(LINK_COMPANION, true);
	zassert_equal(peer_snapshot().listening, 0);
	zassert_true(peer_attach(conn));
	zassert_equal(peer_snapshot().listening, 0);
	peer_subscribed(LINK_COMPANION, true);
	zassert_equal(peer_snapshot().listening, LINK_COMPANION);
	seen = peer_snapshot();
	zassert_is_null(peer_ref(seen.generation, LINK_SERIAL));
	zassert_is_null(peer_ref(seen.generation, LINK_SERIAL | LINK_COMPANION));
	peer_subscribed(LINK_SERIAL, true);
	zassert_equal(peer_snapshot().listening, LINK_SERIAL | LINK_COMPANION);
	/* Each change makes a quiet decision taken before it void */
	zassert_not_equal(peer_snapshot().revision, seen.revision);
	peer_subscribed(LINK_COMPANION, false);
	zassert_equal(peer_snapshot().listening, LINK_SERIAL);
	zassert_is_null(peer_ref(seen.generation, LINK_COMPANION));
	zassert_true(peer_detach(conn));
	zassert_equal(peer_snapshot().listening, 0);
	zassert_is_null(peer_ref(peer_snapshot().generation, 0));
	zassert_true(peer_attach(conn));
	zassert_equal(peer_snapshot().listening, 0);
	zassert_true(peer_detach(conn));
}

ZTEST_SUITE(bluetooth_pm, NULL, NULL, NULL, NULL, NULL);

/*
 * The end of a connection by a thread that the host's own interrupt, as the link's is: whenever
 * the disconnection completes, the object is free again. One that is not keeps a watch with one
 * connection from ever advertising again. The virtual controller has both of its answers ready at
 * once; here the second waits for an interrupt, which QEMU's count of instructions has come at the
 * same place each time. Each turn leaves it to come a few instructions further on.
 */
static const struct device *const hci = DEVICE_DT_GET(DT_CHOSEN(zephyr_bt_hci));
static bt_hci_recv_t host;
static struct bt_conn *ending;
static struct net_buf *complete;
static volatile bool over;
static uint32_t turns, waited;
static K_SEM_DEFINE(there, 0, 1);
static K_SEM_DEFINE(recycled, 0, 1);

static void on_there(struct bt_conn *conn, uint8_t err)
{
	ARG_UNUSED(err);
	ending = conn;
	k_sem_give(&there);
}

static void on_recycled(void)
{
	k_sem_give(&recycled);
}

BT_CONN_CB_DEFINE(ends) = {
	.connected = on_there,
	.recycled = on_recycled,
};

static void tell(struct k_work *work)
{
	ARG_UNUSED(work);
	over = true;
	(void)host(hci, net_buf_take(&complete));
}

static K_WORK_DEFINE(telling, tell);

static void on_time(struct k_timer *timer)
{
	ARG_UNUSED(timer);
	k_work_submit(&telling);
}

static K_TIMER_DEFINE(moment, on_time, NULL);

static int hold(const struct device *dev, struct net_buf *buf)
{
	if (buf->data[0] != BT_HCI_H4_EVT || buf->data[1] != BT_HCI_EVT_DISCONN_COMPLETE)
		return host(dev, buf);
	complete = buf;
	return 0;
}

int __real_bt_hci_disconnect(uint16_t handle, uint8_t reason);
int __wrap_bt_hci_disconnect(uint16_t handle, uint8_t reason);

/* The command is answered. The disconnection completes on the tick after next */
int __wrap_bt_hci_disconnect(uint16_t handle, uint8_t reason)
{
	int rc = __real_bt_hci_disconnect(handle, reason);

	if (turns == 0)
		return rc;
	k_sleep(K_TICKS(1));
	k_timer_start(&moment, K_TICKS(1), K_NO_WAIT);
	for (waited = 0; waited < turns && !over; waited++)
		;
	return rc;
}

static void connect(void)
{
	struct bt_hci_evt_le_conn_complete *evt;
	struct net_buf *buf = bt_buf_get_evt(BT_HCI_EVT_LE_META_EVENT, false, K_FOREVER);
	struct bt_hci_evt_hdr *hdr = net_buf_add(buf, sizeof(*hdr));

	hdr->evt = BT_HCI_EVT_LE_META_EVENT;
	hdr->len = 1 + sizeof(*evt);
	net_buf_add_u8(buf, BT_HCI_EVT_LE_CONN_COMPLETE);
	evt = net_buf_add(buf, sizeof(*evt));
	memset(evt, 0, sizeof(*evt));
	evt->handle = sys_cpu_to_le16(1);
	evt->role = BT_HCI_ROLE_PERIPHERAL;
	evt->peer_addr = (bt_addr_le_t){ BT_ADDR_LE_RANDOM, { { 1, 2, 3, 4, 5, 0xc6 } } };
	evt->interval = sys_cpu_to_le16(24);
	evt->supv_timeout = sys_cpu_to_le16(400);
	zassert_ok(bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, NULL, 0, NULL, 0));
	bt_hci_recv(hci, buf);
	zassert_ok(k_sem_take(&there, K_SECONDS(1)));
}

/* Returns whether the disconnection had completed as the call returned */
static bool end(uint32_t after)
{
	bool was;

	connect();
	turns = after;
	over = false;
	k_sem_reset(&recycled);
	zassert_ok(bt_conn_disconnect(ending, BT_HCI_ERR_REMOTE_USER_TERM_CONN));
	was = over;
	turns = 0;
	/* The reference that the virtual controller's tests take of each connection */
	bt_conn_unref(ending);
	zassert_ok(k_sem_take(&recycled, K_SECONDS(1)), "not free after %u of %u", waited, after);
	return was;
}

ZTEST(link_ends, test_disconnected_meanwhile)
{
	struct bt_hci_driver_data *data = hci->data;
	int prio = k_thread_priority_get(k_current_get());
	uint32_t last, n;

	if (IS_ENABLED(CONFIG_TEST_CTLR_STOPS) || IS_ENABLED(CONFIG_TEST_SEND_BLOCKS) ||
	    IS_ENABLED(CONFIG_TEST_DRIVER_NO_CLOSE))
		ztest_test_skip();
	if (!bt_is_ready())
		zassert_ok(bt_enable(NULL));
	host = data->recv;
	data->recv = hold;
	k_thread_priority_set(k_current_get(), K_PRIO_PREEMPT(5));
	zassert_true(end(UINT32_MAX));
	last = waited;
	/* From before the command's return to after the whole call's */
	for (n = last; end(n); n--)
		;
	zassert_true(last - n > 2, "%u moments in the call are too few", last - n);
	k_thread_priority_set(k_current_get(), prio);
	data->recv = host;
	zassert_ok(bt_disable());
}

ZTEST_SUITE(link_ends, NULL, NULL, NULL, NULL, NULL);
