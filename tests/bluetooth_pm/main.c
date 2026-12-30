// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Observe the native host command lifetime and transport deferrals.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/pm.h>
#include <zephyr/random/random.h>
#include <zephyr/pm/policy.h>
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
