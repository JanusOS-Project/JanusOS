// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link to the phone over Zephyr's Bluetooth, JBM's and JanusOS's: SiFli's serial
 * transmission service, which the watch's own firmware has and the web page looks for
 * (tools/webota/src/ble.js), one characteristic the page writes to, without response, and that
 * notifies back, the watch advertising as CONFIG_BT_DEVICE_NAME. What comes on it goes to
 * dfu.
 *
 * Writes arrive on Bluetooth's RX thread, which must not wait: they are queued to the link's
 * own thread, which hands them to dfu, and may wait there on the flash or the NAND. Every
 * call into dfu, the program's own as the link's, is made under one lock. The same
 * thread sends the web page JBM's screen again as it changes, if it has one.
 *
 * The link asks for its fastest at once, 251-byte packets and the 2M PHY (phy.c), which neither end
 * asks for by itself: a backup of the NAND reads at about 128 KB/s instead of 40. The watch's
 * address is a static random one made from the chip's unique ID, the same at every start, and
 * not the controller's own, which is the same on every chip. JBM has a second one made from it, for
 * a watch that a phone may be paired with (link/client.h). A program that runs from RAM beside the
 * installed ones has neither, but a random one, another at every start.
 *
 * Stopping, the link ends the connection itself, and only once connection parameters it asked for
 * are settled: a watch that restarts without a word is missed by the phone only after the
 * supervision timeout, and Linux, having begun new parameters, waits some 20 s for their end,
 * whatever becomes of the connection, and connects to nothing meanwhile.
 *
 * Who may use the serial service is dfu's to say (dfu/session.h), and what that needs of the watch
 * is in client.c.
 *
 * With CONFIG_JANUS_COMPANION a companion on a phone has a service of its own beside the serial
 * one, on the same connection (companion.c), and phones are paired with for it (pairing.c). This
 * file stays the only one that advertises, asks for connection parameters and has the thread.
 */

#include "link/link.h"
#include "client.h"
#include "notify.h"
#include "peer.h"
#include "phy.h"
#ifdef CONFIG_JANUS_COMPANION
#include "companion.h"
#else
/* What link_bt.c asks of the companion's parts, where there are none */
static inline bool pairing_busy(void)
{
	return false;
}

static inline bool companion_busy(void)
{
	return false;
}
#endif
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#endif
#ifdef CONFIG_JANUS_USAGE
#include "trace/usage.h"
#endif
#if defined(CONFIG_JANUS_TRACE_REPORT) && !defined(CONFIG_JANUS_SHELL)
#include "trace/report.h"
#endif

#include "dfu/dfu.h"
#include "shell/shell.h"
#include "osal/osal.h"
#include "power/latency.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/policy.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_REGISTER(link, CONFIG_JANUS_LINK_LOG_LEVEL);

/* 00000000-0000-0000-6473-5f696c666973 and its -0200- characteristic, as ble.js has them */
#define SERIAL_UUID(n) BT_UUID_128_ENCODE(0x00000000, 0x0000, (n), 0x6473, 0x5f696c666973)

#define THREAD_PRIO K_PRIO_PREEMPT(5)
#define THREAD_SIZE 4096
/* The longest write: an ATT MTU of 247, less 3 */
#define WRITE_MAX 244
#define QUEUED	  32
/* How often the web page's view of JBM, and its log, are brought up to date */
#define VIEW_MS 100
/*
 * How long link_stop() waits, at most: for new parameters to be settled, six events of the slowest
 * connection asked for after the two ends agree, and for the connection to be gone
 */
#define SETTLE_MS      2500
#define SETTLE_LOOK_MS 20
#define GONE_MS	       1000
/* How long who connects has to ask for some notifications, before the connection is ended */
#define LISTEN_MS 20000
/* How long the host may have no room for a notification, before the connection is ended */
#define ROOM_MS 3000
/* And how long all that one write of a client without trust brings may take */
#define STRANGER_MS 5000
/*
 * Two multiplications on the curve are a tenth of a second's work, and anybody can ask for them:
 * below the GUI's thread (GUI_THREAD_PRIORITY), or its screen would stand still meanwhile
 */
#define STRANGER_PRIO K_PRIO_PREEMPT(18)

static const struct bt_uuid_128 s_svc_uuid = BT_UUID_INIT_128(SERIAL_UUID(0x0000));
static const struct bt_uuid_128 s_data_uuid = BT_UUID_INIT_128(SERIAL_UUID(0x0200));

struct write {
	uint32_t generation;
	uint16_t len;
	uint8_t buf[WRITE_MAX];
};

/* Or Bluetooth's receive thread waits for a buffer that only it can set free (Kconfig) */
BUILD_ASSERT(CONFIG_BT_BUF_CMD_TX_COUNT >= 6, "a buffer for every command there may be at a time");
BUILD_ASSERT(IS_ENABLED(CONFIG_BT_PERIPHERAL_PREFER_L2CAP_CPUP), "the interval without a command");

K_MSGQ_DEFINE(s_writes, sizeof(struct write), QUEUED, 4);
static K_MUTEX_DEFINE(s_lock);
/* A coalesced notification. The queue and generation retain the actual work. */
static K_SEM_DEFINE(s_ready, 0, 1);
/* The session whose data the worker is currently handling, under s_lock. */
static uint32_t dispatch;
K_THREAD_STACK_DEFINE(s_stack, THREAD_SIZE);
static struct k_thread s_thread;

static bool s_started;
static bool s_stopped;
/* The program is about to stop the link, link_stopping(): no new parameters asked for */
static bool s_stopping;
/* The connection gone, for link_stop() */
static K_SEM_DEFINE(s_gone, 0, 1);
static atomic_t s_dropped;
/*
 * Under s_lock: until when all that a write of a client without trust brings has to be out, and
 * whether this connection took nothing for too long
 */
static int64_t s_patience;
static bool s_stuck;
/*
 * New parameters under way, for link_stop(): asked for by parameters(); or by Zephyr itself,
 * CONFIG_BT_CONN_PARAM_UPDATE_TIMEOUT after the connection came up at s_since. It does not tell,
 * nor does the controller where they stay what they were: taken as under way for SETTLE_MS then,
 * unless their end is heard of
 */
static atomic_t s_asked, s_agreed;
static volatile uint32_t s_since;

#ifdef CONFIG_BT_GAP_AUTO_UPDATE_CONN_PARAMS
#define AUTO_MS CONFIG_BT_CONN_PARAM_UPDATE_TIMEOUT
#else
#define AUTO_MS UINT32_MAX
#endif

static void settled(void)
{
	atomic_clear(&s_asked);
	if (k_uptime_get_32() - s_since >= AUTO_MS)
		atomic_set(&s_agreed, 1);
}

static bool settling(void)
{
	uint32_t age = k_uptime_get_32() - s_since;

	return atomic_get(&s_asked) ||
	       (!atomic_get(&s_agreed) && age >= AUTO_MS && age - AUTO_MS < SETTLE_MS);
}

#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
/* Only the link thread requests parameters. Controller and host
 * queues hold their own device power constraints. */
#ifdef CONFIG_JANUS_WEBLINK_RETAINED_CONN
BUILD_ASSERT(DT_NODE_HAS_PROP(DT_CHOSEN(zephyr_bt_hci), zephyr_disabling_power_states),
	     "retention needs controller device constraints");
#endif
static bool quiet;
static int64_t quiet_at;
static atomic_t attached;
static struct pm_policy_latency_request radio, transfer;
static bool radio_busy, transfer_busy;

static void traffic(bool active)
{
	if (active == transfer_busy)
		return;
	transfer_busy = active;
	if (active)
		pm_policy_latency_request_add(&transfer, POWER_TRANSFER_LATENCY_US);
	else
		pm_policy_latency_request_remove(&transfer);
}

/* Whether the connection has what is asked for, as one of a client that remembers the last one's */
static bool in_force(struct bt_conn *conn, const struct bt_le_conn_param *want)
{
	struct bt_conn_info info;
	uint32_t interval;

	if (bt_conn_get_info(conn, &info) || info.type != BT_CONN_TYPE_LE)
		return false;
	interval = info.le.interval_us / 1250u;
	return interval >= want->interval_min && interval <= want->interval_max &&
	       info.le.latency == want->latency && info.le.timeout == want->timeout;
}

static void parameters(uint32_t generation)
{
	static const struct bt_le_conn_param slow = BT_LE_CONN_PARAM_INIT(48, 72, 4, 400);
	static const struct bt_le_conn_param fast = BT_LE_CONN_PARAM_INIT(6, 12, 0, 400);
	const struct bt_le_conn_param *want = quiet ? &slow : &fast;
	struct bt_conn *conn = peer_ref(generation, 0);
	int rc;

	if (!conn)
		return;
	if (!peer_invalidate_interval(conn)) {
		bt_conn_unref(conn);
		return;
	}
	atomic_set(&s_asked, 1);
	rc = bt_conn_le_param_update(conn, want);
	/* Zephyr keeps what is asked for in a connection's first seconds, and says nothing when it
	 * finds nothing to change then: without an answer the watch would not sleep deeply */
	if (!rc && in_force(conn, want))
		rc = -EALREADY;
	if (rc)
		atomic_clear(&s_asked);
	if (rc == -EALREADY) {
		struct bt_conn_info info;

		if (!bt_conn_get_info(conn, &info) && info.type == BT_CONN_TYPE_LE) {
			peer_report(conn, info.le.interval_us, info.le.latency, info.le.timeout);
			k_sem_give(&s_ready);
		}
	} else if (rc && rc != -ENOTCONN) {
		LOG_WRN("connection update declined (%d)", rc);
	}
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_request(quiet, rc && rc != -EALREADY);
#endif
	bt_conn_unref(conn);
}

static void rejected(struct bt_conn *conn, uint8_t reason)
{
	settled();
	if (!peer_invalidate_interval(conn))
		return;
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_rejected();
#endif
	k_sem_give(&s_ready);
	LOG_INF("LE parameters rejected (0x%02x)", reason);
}
#endif

static void negotiated(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout)
{
	settled();
	peer_report(conn, interval * 1250u, latency, timeout);
	k_sem_give(&s_ready);
	LOG_INF("LE interval=%u latency=%u timeout=%u", interval, latency, timeout);
}

static int send(const void *buf, size_t len, void *user);

static struct dfu_link s_link = {
	.send = send,
	.mtu = 20,
};

/* ---- the GATT service */

static ssize_t on_write(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			uint16_t len, uint16_t offset, uint8_t flags)
{
	struct write w;

	ARG_UNUSED(attr);
	ARG_UNUSED(flags);
	if (offset != 0 || len > WRITE_MAX)
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	if (!peer_input(conn, &w.generation))
		return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
	w.len = len;
	memcpy(w.buf, buf, len);
	/* A write that does not fit is lost; the page's timeout deals with it */
	if (k_msgq_put(&s_writes, &w, K_NO_WAIT) != 0) {
		atomic_inc(&s_dropped);
#ifdef CONFIG_JANUS_POWER_STATS
		pmon_packet(false, false);
#endif
		k_sem_give(&s_ready);
		return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
	}
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_packet(false, true);
#endif
	k_sem_give(&s_ready);
	return len;
}

static void on_ccc(const struct bt_gatt_attr *attr, uint16_t value)
{
	ARG_UNUSED(attr);
	peer_subscribed(LINK_SERIAL, value == BT_GATT_CCC_NOTIFY);
	k_sem_give(&s_ready);
}

#ifdef CONFIG_JANUS_COMPANION
/*
 * The descriptor, not left to the host: it would keep a bonded phone's and have it back with each
 * encryption, and a phone whose browser has once shown the web page would look like that page
 */
static ssize_t on_ccc_read(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			   uint16_t len, uint16_t offset)
{
	bool on = peer_snapshot().listening & LINK_SERIAL;
	uint16_t value = sys_cpu_to_le16(on ? BT_GATT_CCC_NOTIFY : 0);

	return bt_gatt_attr_read(conn, attr, buf, len, offset, &value, sizeof(value));
}

static ssize_t on_ccc_write(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			    uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *value = buf;

	ARG_UNUSED(conn);
	ARG_UNUSED(flags);
	if (offset != 0)
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	if (len == 0 || len > sizeof(uint16_t))
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	if ((value[0] & ~BT_GATT_CCC_NOTIFY) != 0 || (len > 1 && value[1] != 0))
		return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);
	on_ccc(attr, value[0]);
	return len;
}

#define SERIAL_CCC                                                                               \
	BT_GATT_ATTRIBUTE(BT_UUID_GATT_CCC, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE, on_ccc_read, \
			  on_ccc_write, NULL)
#else
#define SERIAL_CCC BT_GATT_CCC(on_ccc, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE)
#endif

BT_GATT_SERVICE_DEFINE(s_serial, BT_GATT_PRIMARY_SERVICE(&s_svc_uuid),
		       BT_GATT_CHARACTERISTIC(&s_data_uuid.uuid,
					      BT_GATT_CHRC_WRITE_WITHOUT_RESP | BT_GATT_CHRC_WRITE |
						      BT_GATT_CHRC_NOTIFY,
					      BT_GATT_PERM_WRITE, NULL, on_write, NULL),
		       SERIAL_CCC);

/* dfu's answers, as notifications of the characteristic's value (its third attribute) */
static int send(const void *buf, size_t len, void *user)
{
	int64_t until = k_uptime_get() + ROOM_MS;
	int rc;

	ARG_UNUSED(user);
	if (s_stuck)
		return -ETIMEDOUT;
	/* A message may take many of them, on a slow connection longer than the watchdog waits */
	osal_wdog_feed();
	if (!dfu_session_trusted())
		until = MIN(until, s_patience);
	rc = notify_send(dispatch, &s_serial.attrs[2], buf, len, until);
	if (rc == -ETIMEDOUT) {
		LOG_WRN("the client takes nothing");
		s_stuck = true;
	}
#ifdef CONFIG_JANUS_POWER_STATS
	if (rc != -ENOTCONN)
		pmon_packet(true, rc == 0);
#endif
	return rc;
}

/* ---- advertising and the connection */

static const struct bt_data s_ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, SERIAL_UUID(0x0000)),
};

#ifdef CONFIG_JANUS_COMPANION
/*
 * A phone looks for the companion's service here, and the web page for the serial one's in s_ad,
 * which stays as it is. Of the 31 bytes the UUID has 18, and the name's own header 2.
 */
#define NAME_LEN     (sizeof(CONFIG_BT_DEVICE_NAME) - 1)
#define NAME_MAX_LEN (31 - 18 - 2)

static const struct bt_data s_sd[] = {
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, LINK_COMPANION_UUID(1)),
	BT_DATA(NAME_LEN > NAME_MAX_LEN ? BT_DATA_NAME_SHORTENED : BT_DATA_NAME_COMPLETE,
		CONFIG_BT_DEVICE_NAME, MIN(NAME_LEN, NAME_MAX_LEN)),
};
#else
static const struct bt_data s_sd[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};
#endif

#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
/* Only the link thread issues advertising commands. The RX and recycle
 * callbacks can run while a synchronous command is waiting for HCI. */
enum adv_state {
	ADV_READY,
	ADV_FAST,
	ADV_SLOW,
	ADV_HELD
};
static atomic_t s_adv;
enum {
	DISPLAY_IDLE = BIT(0),
	SLOW_DISCOVERY = BIT(1),
};
static atomic_t s_idle;
#endif

/* Tell the power diary how the link advertises now */
static void tell_advertising(void)
{
#ifdef CONFIG_JANUS_USAGE
	unsigned int key = irq_lock();
	unsigned int level = 0;

	if (!s_stopped) {
#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
		int state = atomic_get(&s_adv);

		level = state == ADV_FAST ? 2 : state == ADV_SLOW;
#else
		level = peer_snapshot().connected ? 0 : 2;
#endif
	}
	usage_set(USAGE_ADVERTISING, level);
	irq_unlock(key);
#endif
}

#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
void link_idle_advertising(bool idle, bool saving)
{
	int flags = (idle ? DISPLAY_IDLE : 0) | (saving ? SLOW_DISCOVERY : 0);

	if (atomic_set(&s_idle, flags) != flags)
		k_sem_give(&s_ready);
}

static void update_advertising(void)
{
	static const struct bt_le_adv_param slow = BT_LE_ADV_PARAM_INIT(
		BT_LE_ADV_OPT_CONN, BT_GAP_ADV_SLOW_INT_MIN, BT_GAP_ADV_SLOW_INT_MAX, NULL);
	struct pm_policy_latency_request setup;
	int want = atomic_get(&s_idle) ? ADV_SLOW : ADV_FAST;
	int old = atomic_get(&s_adv);
	int rc = 0;

	if (old == ADV_HELD || old == want || s_stopped)
		return;
	pm_policy_latency_request_add(&setup, POWER_RADIO_LATENCY_US);
	pm_policy_state_lock_get(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
	if (old != ADV_READY) {
		rc = bt_le_adv_stop();
		if (!rc)
			atomic_cas(&s_adv, old, ADV_READY);
	}
	if (!rc && atomic_get(&s_adv) == ADV_READY) {
		rc = bt_le_adv_start(want == ADV_SLOW ? &slow : BT_LE_ADV_CONN_FAST_1, s_ad,
				     ARRAY_SIZE(s_ad), s_sd, ARRAY_SIZE(s_sd));
		if (rc && want == ADV_SLOW && atomic_get(&s_adv) == ADV_READY) {
			LOG_WRN("slow advertising unavailable (%d)", rc);
			want = ADV_FAST;
			rc = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, s_ad, ARRAY_SIZE(s_ad), s_sd,
					     ARRAY_SIZE(s_sd));
		}
		if (!rc && atomic_cas(&s_adv, ADV_READY, want))
			LOG_INF("advertising %s", want == ADV_SLOW ? "slow" : "fast");
	}
	tell_advertising();
	pm_policy_state_lock_put(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
	pm_policy_latency_request_remove(&setup);
	if (rc)
		LOG_ERR("advertising change failed (%d)", rc);
}
#else
static void advertise(void)
{
	int rc;

	/* Restarting after disconnect sends several synchronous HCI
	 * commands. Keep the mailbox live through the last reply. */
	pm_policy_state_lock_get(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
	rc = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, s_ad, ARRAY_SIZE(s_ad), s_sd, ARRAY_SIZE(s_sd));
	pm_policy_state_lock_put(PM_STATE_SUSPEND_TO_IDLE, PM_ALL_SUBSTATES);
	if (rc != 0 && rc != -EALREADY)
		LOG_ERR("advertising failed (%d)", rc);
	else
		tell_advertising();
}

#endif

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	if (err)
		return;
	if (!peer_attach(bt_conn_ref(conn))) {
		bt_conn_unref(conn);
		return;
	}
#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
	atomic_set(&s_adv, ADV_HELD);
#endif
	tell_advertising();
	s_since = k_uptime_get_32();
	atomic_clear(&s_asked);
	atomic_clear(&s_agreed);
	LOG_INF("connected");
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
	atomic_set(&attached, 1);
#endif
	phy_connected(peer_snapshot().generation);
	k_sem_give(&s_ready);
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	if (!peer_detach(conn))
		return;
	LOG_INF("disconnected (0x%02x)", reason);
#ifdef CONFIG_JANUS_COMPANION
	pairing_disconnected();
	companion_disconnected();
#endif
	bt_conn_unref(conn);
	atomic_clear(&s_asked);
	notify_gone();
	k_sem_give(&s_gone);
	k_sem_give(&s_ready);
}

/* Advertising again once the connection's object is free, which it is not in disconnected() */
static void on_recycled(void)
{
#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
	if (atomic_cas(&s_adv, ADV_HELD, ADV_READY))
		k_sem_give(&s_ready);
#else
	if (!s_stopped)
		advertise();
#endif
}

BT_CONN_CB_DEFINE(s_conn_cb) = {
	.connected = on_connected,
	.le_param_updated = negotiated,
	.le_phy_updated = phy_updated,
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
	.le_param_update_rejected = rejected,
#endif
	.disconnected = on_disconnected,
	.recycled = on_recycled,
};

/* A notification carries the ATT MTU less 3, the smaller of the two ends' */
static void on_mtu(struct bt_conn *conn, uint16_t tx, uint16_t rx)
{
	ARG_UNUSED(tx);
	ARG_UNUSED(rx);
	peer_mtu(conn, MIN(bt_gatt_get_mtu(conn) - 3, 512));
#ifdef CONFIG_JANUS_COMPANION
	companion_resized(peer_snapshot().mtu);
#endif
	k_sem_give(&s_ready);
}

static struct bt_gatt_cb s_gatt_cb = {
	.att_mtu_updated = on_mtu,
};

#ifndef CONFIG_BT_HOST_CRYPTO
/*
 * The host's random numbers, which it takes from PSA crypto when it has its own crypto: without
 * it (CONFIG_BT_HOST_CRYPTO=n, the controller's AES over HCI) from the SoC's TRNG, through
 * Zephyr's entropy driver, rather than from the controller over HCI
 */
int bt_rand(void *buf, size_t len)
{
	if (buf == NULL || len == 0)
		return -EINVAL;
	return sys_csrand_get(buf, len);
}
#endif

/* ---- the link's thread */

#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
static void update_connection(struct link_snapshot seen, bool input, bool changed)
{
	int64_t now = k_uptime_get();
	bool connected = seen.connected && !s_stopped;
	bool live = dfu_rx_busy();
	bool idle;

	if (changed) {
		quiet = false;
		quiet_at = now;
	}
	if (atomic_clear(&attached))
		quiet_at = now + 3000;
#ifdef CONFIG_JANUS_COMPANION
	/* Two users are waiting for a pairing: it is traffic from its request to its end */
	input |= companion_moved(quiet) || pairing_busy();
#endif
	if (input && quiet_at < now + 2000)
		quiet_at = now + 2000;
	idle = connected && (atomic_get(&s_idle) & DISPLAY_IDLE) && !live && now >= quiet_at;
	traffic(connected && live);
	if (radio_busy != (connected && !idle)) {
		radio_busy = connected && !idle;
		if (radio_busy)
			pm_policy_latency_request_add(&radio, POWER_RADIO_LATENCY_US);
		else
			pm_policy_latency_request_remove(&radio);
	}
	if (idle != quiet) {
		quiet = idle;
		if (connected && !s_stopping)
			parameters(seen.generation);
	}
	peer_permit(seen, IS_ENABLED(CONFIG_JANUS_WEBLINK_RETAINED_CONN) && idle &&
				  !dfu_rx_poll_needed() && !k_msgq_num_used_get(&s_writes) &&
				  !companion_busy());
}
#endif

/*
 * A connection nobody listens on, on any endpoint: Linux makes one for a page that had given up
 * waiting by then, and leaves it. The watch, which takes one at a time, cannot be found meanwhile,
 * so it ends such a connection itself. The time begins again after a pairing, which comes before
 * the phone may listen and takes its users longer. Returns when to look again, 0 for not at all.
 */
static int64_t unheard(struct link_snapshot seen)
{
	static uint32_t generation;
	static int64_t until;
	struct bt_conn *conn;

	if (!seen.connected || seen.listening != 0 || s_stopped || pairing_busy()) {
		until = 0;
		return 0;
	}
	if (until == 0 || seen.generation != generation) {
		generation = seen.generation;
		until = k_uptime_get() + LISTEN_MS;
	}
	if (k_uptime_get() < until)
		return until;
	until = k_uptime_get() + LISTEN_MS;
	conn = peer_ref(seen.generation, 0);
	if (conn) {
		LOG_WRN("nobody listens on the connection, ending it");
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		bt_conn_unref(conn);
	}
	return until;
}

void link_wake(void)
{
	k_sem_give(&s_ready);
}

void link_lock(void)
{
	k_mutex_lock(&s_lock, K_FOREVER);
}

void link_unlock(void)
{
	k_mutex_unlock(&s_lock);
}

/* The sooner of wait and at, an uptime in ms, 0 for never */
static k_timeout_t sooner(k_timeout_t wait, int64_t at)
{
	k_timeout_t then = K_TIMEOUT_ABS_MS(at);

	if (at == 0 || sys_timepoint_cmp(sys_timepoint_calc(wait), sys_timepoint_calc(then)) <= 0)
		return wait;
	return then;
}

static k_timeout_t view_wait(int64_t *next)
{
	int64_t now = k_uptime_get();

	if (s_stopped || !dfu_rx_poll_needed())
		return K_FOREVER;
	if (now >= *next) {
		int sent;

		dfu_remote_poll();
		sent = dfu_log_poll();

		*next = now + VIEW_MS;
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
		if (quiet && sent == 0)
			*next = now + 1000;
#else
		ARG_UNUSED(sent);
#endif
	}
	return K_TIMEOUT_ABS_MS(*next);
}

static void input(const struct write *w)
{
	bool stranger = !dfu_session_trusted();

	if (stranger)
		k_thread_priority_set(k_current_get(), STRANGER_PRIO);
	s_patience = k_uptime_get() + STRANGER_MS;
	dfu_rx_input(w->buf, w->len);
	if (stranger)
		k_thread_priority_set(k_current_get(), THREAD_PRIO);
}

static void run(void *a, void *b, void *c)
{
	uint32_t generation = 0;
	int64_t next_view = 0, alone, session, asked, phy;
#ifdef CONFIG_JANUS_COMPANION
	int64_t packets, pairing;
#endif
	struct write w;

	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	(void)osal_wdog_watch();
	for (;;) {
		struct link_snapshot seen;
		k_timeout_t wait;
		bool have;
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
		bool changed;
#endif
		osal_wdog_feed();
		k_mutex_lock(&s_lock, K_FOREVER);
#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
		update_advertising();
#endif
		have = k_msgq_get(&s_writes, &w, K_NO_WAIT) == 0;
		seen = peer_snapshot();
		s_link.mtu = seen.connected ? seen.mtu : 20;
		dispatch = seen.generation;
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
		changed = seen.generation != generation;
		if (have)
			traffic(true);
#endif
		if (seen.generation != generation) {
			/* Discard only writes from the old connection, even on fast reconnect. */
			generation = seen.generation;
			next_view = 0;
			s_stuck = false;
			if (!s_stopped)
				dfu_rx_disconnected();
		}
		if (have && !s_stopped && w.generation == generation)
			input(&w);
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
		update_connection(seen, have, changed);
		if (have)
			next_view = 0;
#endif
		wait = view_wait(&next_view);
#ifdef CONFIG_JANUS_WEBLINK_IDLE_CONN
		if (seen.connected && !have && k_uptime_get() < quiet_at &&
		    (K_TIMEOUT_EQ(wait, K_FOREVER) || quiet_at < next_view))
			wait = K_TIMEOUT_ABS_MS(quiet_at);
#endif
		alone = unheard(seen);
		session = s_stopped ? 0 : client_look(seen, s_stuck);
		phy = s_stopped || s_stopping ? 0 : phy_look(seen);
		k_mutex_unlock(&s_lock);
		asked = client_step();
#ifdef CONFIG_JANUS_COMPANION
		/* Without the lock: these call the endpoint's owner, and who shows the pairing */
		packets = s_stopped ? 0 : companion_step(seen);
		pairing = s_stopped ? 0 : pairing_step(seen);
#endif
		if (atomic_set(&s_dropped, 0) != 0)
			LOG_WRN("writes lost, the queue was full");
		if (!have) {
			if (K_TIMEOUT_EQ(wait, K_FOREVER))
				osal_wdog_idle();
			wait = sooner(sooner(sooner(sooner(wait, alone), session), asked), phy);
#ifdef CONFIG_JANUS_COMPANION
			wait = sooner(sooner(wait, packets), pairing);
#endif
			k_sem_take(&s_ready, wait);
		}
	}
}

/* A static random address from the chip's unique ID: the two top bits are set in one */
bool link_address(bool second, uint8_t addr[LINK_ADDRESS])
{
	uint8_t uid[16];
	ssize_t n = hwinfo_get_device_id(uid, sizeof(uid));
	uint32_t lo, hi;

	if (n <= 0)
		return false;
	lo = crc32_ieee(uid, n);
	hi = crc32_ieee_update(lo, uid, n);
	if (second) {
		lo = crc32_ieee_update(hi, (const uint8_t *)"JBM", 3);
		hi = crc32_ieee_update(lo, uid, n);
	}
	sys_put_le32(lo, &addr[0]);
	sys_put_le16((uint16_t)hi, &addr[4]);
	addr[5] |= 0xc0;
	return true;
}

#ifdef CONFIG_JANUS_LINK_NEW_ADDRESS
/*
 * The identity of this start alone, a random one: a phone may have a key for any that is made from
 * the ID. So without random numbers there is no link
 */
static int identity(void)
{
	bt_addr_le_t addr = { .type = BT_ADDR_LE_RANDOM };
	int rc = sys_csrand_get(addr.a.val, sizeof(addr.a.val));

	if (rc != 0)
		return rc;
	BT_ADDR_SET_STATIC(&addr.a);
	rc = bt_id_create(&addr, NULL);
	return rc < 0 ? rc : 0;
}
#else
/*
 * The watch's identity: one of the two addresses that are made from the ID. Without an ID, the
 * controller's own address stays. Returns whether it is at the second one
 */
static bool identity(bool second)
{
	bt_addr_le_t addr = { .type = BT_ADDR_LE_RANDOM };
	int rc;

	BUILD_ASSERT(sizeof(addr.a.val) == LINK_ADDRESS, "a Bluetooth address");
	if (!link_address(second, addr.a.val)) {
		LOG_INF("no unique ID, the controller's address");
		return false;
	}
	rc = bt_id_create(&addr, NULL);
	if (rc < 0)
		LOG_INF("address not taken (%d)", rc);
	return second && rc >= 0;
}
#endif

#if defined(CONFIG_JANUS_TRACE_REPORT) && !defined(CONFIG_JANUS_SHELL)
/* Only the read-only measurements, without enabling a system shell. */
static int report(const char *line, char *out, size_t size, size_t *len, bool *cut, void *user)
{
	int rc = trace_report(line, out, size);

	ARG_UNUSED(user);
	*cut = rc == -ENOSPC;
	*len = rc < 0 ? 0 : rc;
	return rc < 0 ? rc : 0;
}

static const struct dfu_shell monitor = { .run = report };
#endif

int link_start(const struct dfu_sink *sink)
{
	int rc;

	if (s_started)
		return -EALREADY;
#ifdef CONFIG_JANUS_LINK_NEW_ADDRESS
	(void)client_start();
	rc = identity();
	if (rc != 0) {
		LOG_ERR("no address of its own (%d), no link", rc);
		return rc;
	}
#else
	client_address(identity(client_start()));
#endif
	rc = bt_enable(NULL);
	if (rc != 0)
		return rc;
	bt_gatt_cb_register(&s_gatt_cb);
#ifdef CONFIG_JANUS_COMPANION
	/* The bonds, before a phone that has one can connect */
	rc = pairing_start();
	if (rc != 0)
		return rc;
#endif
	k_mutex_lock(&s_lock, K_FOREVER);
	dfu_log_set(link_log());
#if defined(CONFIG_JANUS_TRACE_REPORT) && !defined(CONFIG_JANUS_SHELL)
	dfu_shell_set(&monitor);
#else
	dfu_shell_set(janus_shell());
#endif
	rc = dfu_rx_start(&s_link, sink);
	k_mutex_unlock(&s_lock);
	if (rc != 0)
		return rc;
	k_thread_create(&s_thread, s_stack, K_THREAD_STACK_SIZEOF(s_stack), run, NULL, NULL, NULL,
			THREAD_PRIO, 0, K_NO_WAIT);
	k_thread_name_set(&s_thread, "link");
	s_started = true;
#ifdef CONFIG_JANUS_USAGE
	/* What the diary hears of from here on, even while there is none of it */
	usage_set(USAGE_ADVERTISING, 0);
	usage_set(USAGE_CONNECTION, 0);
	usage_add(USAGE_SENT, 0);
	usage_add(USAGE_RECEIVED, 0);
#endif
#ifndef CONFIG_JANUS_WEBLINK_IDLE_ADV
	advertise();
#endif
	LOG_INF("advertising as \"%s\"", CONFIG_BT_DEVICE_NAME);
	return 0;
}

void link_stopping(void)
{
	s_stopping = true;
}

/* The connection ended by us, its other end told, or the wait for it over */
static void hang_up(struct bt_conn *conn)
{
	int rc;

	for (int ms = 0; settling() && ms < SETTLE_MS; ms += SETTLE_LOOK_MS)
		k_msleep(SETTLE_LOOK_MS);
	if (atomic_get(&s_asked))
		LOG_WRN("the new parameters are not settled");
	k_sem_reset(&s_gone);
	rc = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	if (rc == 0 && k_sem_take(&s_gone, K_MSEC(GONE_MS)) != 0)
		LOG_WRN("the web page may not know the link ended");
	else if (rc != 0 && rc != -ENOTCONN)
		LOG_WRN("the connection does not end (%d)", rc);
}

void link_stop(enum link_next next)
{
	struct bt_conn *conn;

	if (!s_started)
		return;
	k_mutex_lock(&s_lock, K_FOREVER);
	s_stopped = true;
	dfu_rx_stop();
	client_leave(next);
	k_mutex_unlock(&s_lock);
	k_sem_give(&s_ready);
	bt_le_adv_stop();
	tell_advertising();
	conn = peer_ref(peer_snapshot().generation, 0);
	if (conn) {
#ifdef CONFIG_JANUS_COMPANION
		int64_t until = k_uptime_get() + LEAVE_MS;
		bool told = companion_leave(LINK_STOPPING);

		while (told && !companion_left() && k_uptime_get() < until)
			k_msleep(SETTLE_LOOK_MS);
#endif
		hang_up(conn);
		bt_conn_unref(conn);
	}
}

int link_backup_offer(const struct dfu_backup *b)
{
	int rc;

	k_mutex_lock(&s_lock, K_FOREVER);
	rc = dfu_backup_offer(b);
	k_mutex_unlock(&s_lock);
	return rc;
}

void link_backup_decline(void)
{
	k_mutex_lock(&s_lock, K_FOREVER);
	dfu_backup_decline();
	k_mutex_unlock(&s_lock);
}

void link_remote(const struct dfu_remote *r)
{
	k_mutex_lock(&s_lock, K_FOREVER);
	dfu_remote_set(r);
	k_mutex_unlock(&s_lock);
	k_sem_give(&s_ready);
}
