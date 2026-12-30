// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Pair each connection constraint with its peer and the last confirmed LE parameters.
 */

#include "peer.h"

#ifdef CONFIG_JANUS_POWER_STATS
#include "trace/power.h"
#endif

#include <zephyr/bluetooth/conn.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/policy.h>

static struct k_spinlock lock;
static struct bt_conn *current;
static struct link_snapshot state;
static bool held;
static bool confirmed;

/* Under lock. No Bluetooth calls or waits in this section. */
static void block(bool busy)
{
	if (held == busy)
		return;
	held = busy;
	if (busy)
		pm_policy_state_lock_get(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
	else
		pm_policy_state_lock_put(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_link(current != NULL, current && !busy);
#endif
}

static void activity(void)
{
	state.revision++;
	block(true);
}

bool peer_attach(struct bt_conn *conn)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	bool accept = conn && !current;

	if (accept) {
		current = conn;
		state.connected = true;
		state.mtu = 20;
		confirmed = false;
		activity();
	}
	k_spin_unlock(&lock, key);
	return accept;
}

bool peer_detach(struct bt_conn *conn)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	bool matched = conn && conn == current;

	if (matched) {
		current = NULL;
		state.connected = false;
		state.listening = 0;
		state.generation++;
		state.revision++;
		confirmed = false;
		block(false);
#ifdef CONFIG_JANUS_POWER_STATS
		/* A quiet peer can disappear without a preceding write. */
		pmon_link(false, false);
#endif
	}
	k_spin_unlock(&lock, key);
	return matched;
}

struct link_snapshot peer_snapshot(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct link_snapshot result = state;

	k_spin_unlock(&lock, key);
	return result;
}

struct bt_conn *peer_ref(uint32_t generation, uint8_t listeners)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	struct bt_conn *conn = NULL;

	if (current && state.generation == generation && (state.listening & listeners) == listeners)
		conn = bt_conn_ref(current);
	k_spin_unlock(&lock, key);
	return conn;
}

void peer_subscribed(enum link_listener listener, bool enabled)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (current) {
		if (enabled)
			state.listening |= listener;
		else
			state.listening &= ~listener;
		activity();
	}
	k_spin_unlock(&lock, key);
}

void peer_mtu(struct bt_conn *conn, uint16_t mtu)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (current == conn && conn) {
		state.mtu = mtu;
		activity();
	}
	k_spin_unlock(&lock, key);
}

bool peer_input(struct bt_conn *conn, uint32_t *generation)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	bool matched = conn && current == conn;

	if (matched) {
		*generation = state.generation;
		activity();
	}
	k_spin_unlock(&lock, key);
	return matched;
}

bool peer_invalidate_interval(struct bt_conn *conn)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	bool matched = conn && conn == current;

	if (matched) {
		confirmed = false;
		activity();
	}
	k_spin_unlock(&lock, key);
	return matched;
}

void peer_report(struct bt_conn *conn, uint32_t interval_us, uint16_t latency, uint16_t timeout)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (current == conn && conn) {
		/* Supervision must cover more than two full event periods
		 * with peripheral latency. The timeout uses 10 ms units. */
		confirmed = interval_us >= 60000 && interval_us <= 4000000 && latency <= 499 &&
			    timeout >= 10 && timeout <= 3200 &&
			    timeout * 10000u > 2u * (latency + 1u) * interval_us;
		activity();
#ifdef CONFIG_JANUS_POWER_STATS
		pmon_interval(interval_us, latency, timeout);
#endif
	}
	k_spin_unlock(&lock, key);
}

void peer_permit(struct link_snapshot seen, bool quiet)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (current && seen.generation == state.generation && seen.revision == state.revision)
		block(!quiet || !confirmed);
	k_spin_unlock(&lock, key);
}
