// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * See phy.h. Only the two controllers have to do with this, so link_stop() need not wait for its
 * end as it does for that of new connection parameters.
 */
#include "phy.h"

#include "client.h"

#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci_types.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <stdbool.h>

LOG_MODULE_DECLARE(link, CONFIG_JANUS_LINK_LOG_LEVEL);

/* How long an answer may take. None is a no */
#define ANSWER_MS 2000
/* How long after a no it is asked for again, each time */
static const uint16_t s_again_ms[] = { 300, 1000, 3000 };

static struct k_spinlock s_lock;
static struct {
	/* The connection it is about */
	uint32_t generation;
	/* Until when to wait for the answer, or when to ask again */
	int64_t at;
	uint8_t asked;
	bool waiting;
	/* Longer packets are still to be asked for, which is once */
	bool shorter;
	/* Not asked for any more, and the log says what the connection has */
	bool over;
	bool told;
	/* 2M both ways */
	bool fast;
} s_phy = { .over = true, .told = true };

/* Under s_lock */
static void refused(void)
{
	s_phy.waiting = false;
	if (s_phy.asked > ARRAY_SIZE(s_again_ms))
		s_phy.over = true;
	else
		s_phy.at = k_uptime_get() + s_again_ms[s_phy.asked - 1];
}

/* The two controllers settle between them how long packets are */
static void ask_length(struct bt_conn *conn)
{
	static const struct bt_conn_le_data_len_param dl = {
		.tx_max_len = BT_GAP_DATA_LEN_MAX,
		.tx_max_time = BT_GAP_DATA_TIME_MAX,
	};
	int rc = bt_conn_le_data_len_update(conn, &dl);

	if (rc != 0)
		LOG_INF("251-byte packets not asked for (%d)", rc);
}

static void ask(struct bt_conn *conn, uint32_t generation)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int rc;

	s_phy.asked++;
	s_phy.waiting = true;
	s_phy.at = k_uptime_get() + ANSWER_MS;
	k_spin_unlock(&s_lock, key);
	rc = bt_conn_le_phy_update(conn, BT_CONN_LE_PHY_PARAM_2M);
	if (rc == 0)
		return;
	LOG_INF("the 2M PHY not asked for (%d)", rc);
	key = k_spin_lock(&s_lock);
	if (s_phy.generation == generation && s_phy.waiting)
		refused();
	k_spin_unlock(&s_lock, key);
}

/* Whether the central has said what it can do without this. All 0 is an exchange that failed */
static bool has_no_2m(struct bt_conn *conn)
{
	struct bt_conn_remote_info info;
	uint64_t has;

	if (bt_conn_get_remote_info(conn, &info) != 0)
		return false;
	has = sys_get_le64(info.le.features);
	return has != 0 && !(has & BIT64(BT_LE_FEAT_BIT_PHY_2M));
}

void phy_connected(uint32_t generation)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	s_phy.generation = generation;
	s_phy.asked = 0;
	s_phy.at = 0;
	s_phy.shorter = true;
	s_phy.waiting = s_phy.over = s_phy.told = s_phy.fast = false;
	k_spin_unlock(&s_lock, key);
}

void phy_updated(struct bt_conn *conn, struct bt_conn_le_phy_info *info)
{
	bool fast = info->tx_phy == BT_GAP_LE_PHY_2M && info->rx_phy == BT_GAP_LE_PHY_2M;
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	/* There is one connection at a time */
	ARG_UNUSED(conn);
	if (fast) {
		s_phy.waiting = false;
		s_phy.over = true;
	} else if (s_phy.waiting) {
		refused();
	}
	/* The central may change it later, which is its own affair */
	if (fast != s_phy.fast)
		s_phy.told = false;
	s_phy.fast = fast;
	k_spin_unlock(&s_lock, key);
	link_wake();
}

int64_t phy_look(struct link_snapshot seen)
{
	struct bt_conn *conn = peer_ref(seen.generation, 0);
	bool longer, due, none = false, tell = false, fast;
	k_spinlock_key_t key;
	unsigned int asked;
	int64_t at = 0;

	if (conn == NULL)
		return 0;
	key = k_spin_lock(&s_lock);
	if (s_phy.waiting && k_uptime_get() >= s_phy.at)
		refused();
	longer = s_phy.generation == seen.generation && s_phy.shorter;
	if (longer)
		s_phy.shorter = false;
	due = s_phy.generation == seen.generation && !s_phy.over && !s_phy.waiting &&
	      k_uptime_get() >= s_phy.at;
	k_spin_unlock(&s_lock, key);
	if (longer || due) {
		/* The mailbox has to live until the controller has replied */
		pm_policy_state_lock_get(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
		if (longer)
			ask_length(conn);
		none = due && has_no_2m(conn);
		if (due && !none)
			ask(conn, seen.generation);
		pm_policy_state_lock_put(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
	}
	key = k_spin_lock(&s_lock);
	if (s_phy.generation == seen.generation) {
		s_phy.over |= none;
		tell = s_phy.over && !s_phy.told;
		s_phy.told |= tell;
		at = s_phy.over ? 0 : s_phy.at;
	}
	fast = s_phy.fast;
	asked = s_phy.asked;
	k_spin_unlock(&s_lock, key);
	if (tell && none)
		LOG_INF("1M PHY, the central has no 2M");
	else if (tell && fast && asked == 1)
		LOG_INF("2M PHY");
	else if (tell)
		LOG_INF("%s PHY, asked %u times", fast ? "2M" : "1M", asked);
	bt_conn_unref(conn);
	return at;
}
