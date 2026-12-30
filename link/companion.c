// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The companion's GATT service (docs/architecture/companion-protocol.md, "Bluetooth binding"), as
 * a link_endpoint: Info, which anybody may read, and Inbox and Outbox, which take a phone that
 * has been paired with. Each write and each notification is one packet; what is in it is the
 * owner's business.
 *
 * A session is a phone's subscription to Outbox. Its descriptor is ours and not the host's own,
 * which would keep it for a bonded phone and have it back with the next encryption: a session
 * would then begin that no phone has asked for.
 *
 * The owner is called on Bluetooth's thread, by the link's for what concerns bonds and leaving,
 * and by link_stop()'s, one call at a time under s_calls. Nothing else waits for that lock but
 * link_endpoint_start().
 */

#include "companion.h"
#include "client.h"

#ifdef CONFIG_JANUS_POWER_STATS
#include "trace/power.h"
#endif

#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <errno.h>

LOG_MODULE_DECLARE(link, CONFIG_JANUS_LINK_LOG_LEVEL);

/* Info: the protocol's version, major and minor, and flags */
#define INFO_MAJOR 1
#define INFO_MINOR 0
#define INFO_KNOWN BIT(0)

static const struct bt_uuid_128 s_service_uuid = BT_UUID_INIT_128(LINK_COMPANION_UUID(1));
static const struct bt_uuid_128 s_info_uuid = BT_UUID_INIT_128(LINK_COMPANION_UUID(2));
static const struct bt_uuid_128 s_inbox_uuid = BT_UUID_INIT_128(LINK_COMPANION_UUID(3));
static const struct bt_uuid_128 s_outbox_uuid = BT_UUID_INIT_128(LINK_COMPANION_UUID(4));

/* Held over each call of the owner's, so that none crosses another */
static K_MUTEX_DEFINE(s_calls);
/* Once and for good. There is no session before it */
static const struct link_endpoint_ops *s_ops;
static void *s_user;

static struct k_spinlock s_lock;
/*
 * The one session there can be, and what its connection still has to do. Under s_lock; peer only
 * changes under s_calls as well
 */
static struct {
	/* 0 while nobody listens. The numbers go up from 1 and are not used again */
	uint32_t peer;
	uint32_t last;
	/* The last one's phone, by its identity: kept past the session, for endpoint_forget() */
	bt_addr_le_t phone;
	/* The connection's, in peer.c */
	uint32_t generation;
	uint16_t packet;
	/* Packets given to Bluetooth and not out yet, all of the session numbered out_of */
	uint32_t out_of;
	uint16_t out;
	/* The connection is to end: at once, or when the packets are out, until at the latest */
	bool closing;
	bool now;
	bool ended;
	int64_t until;
} s_session;

/* Whether there is a bond, -1 until they are loaded. Changed under s_calls */
static atomic_t s_known = ATOMIC_INIT(-1);
/* Packets since companion_moved(), from the phone and to it */
static atomic_t s_in, s_sent;

bool link_known(void)
{
	return atomic_get(&s_known) > 0;
}

void companion_known(bool known)
{
	k_mutex_lock(&s_calls, K_FOREVER);
	if (atomic_set(&s_known, known) != known && s_ops != NULL && s_ops->known != NULL)
		s_ops->known(known, s_user);
	k_mutex_unlock(&s_calls);
}

/* ---- the session */

/* From the session's last packet on, or the start of its end: under s_calls */
static void shut(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	uint32_t peer = s_session.peer;

	s_session.peer = 0;
	k_spin_unlock(&s_lock, key);
	if (peer != 0)
		s_ops->closed(peer, s_user);
}

/*
 * Under s_calls, on Bluetooth's thread. Refused without an owner, who could not take the first
 * packet, and while packets of a session before are still on their way: the phone would take them
 * for this one's.
 */
static bool open(struct bt_conn *conn)
{
	struct link_snapshot seen = peer_snapshot();
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool ok = s_ops != NULL && seen.connected && !s_session.closing && s_session.out == 0;

	if (ok) {
		s_session.peer = ++s_session.last;
		bt_addr_le_copy(&s_session.phone, bt_conn_get_dst(conn));
		s_session.out_of = s_session.peer;
		s_session.generation = seen.generation;
		s_session.packet = seen.mtu;
	}
	k_spin_unlock(&s_lock, key);
	if (ok)
		s_ops->opened(s_session.peer, seen.mtu, s_user);
	return ok;
}

/* The connection is to end: at once, or once what was sent is out */
static void end(uint32_t peer, bool now)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool asked = peer != 0 && peer == s_session.peer;

	if (asked) {
		if (!s_session.closing)
			s_session.until = k_uptime_get() + LEAVE_MS;
		s_session.closing = true;
		s_session.now |= now;
	}
	k_spin_unlock(&s_lock, key);
	if (asked)
		link_wake();
}

int64_t companion_step(struct link_snapshot seen)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int64_t until = 0;
	bool over = false;
	struct bt_conn *conn;

	if (seen.connected && s_session.closing && !s_session.ended &&
	    s_session.generation == seen.generation) {
		over = s_session.now || s_session.out == 0 || k_uptime_get() >= s_session.until;
		s_session.ended = over;
		until = over ? 0 : s_session.until;
	}
	k_spin_unlock(&s_lock, key);
	if (over) {
		conn = peer_ref(seen.generation, 0);
		if (conn != NULL) {
			bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
			bt_conn_unref(conn);
		}
	}
	return until;
}

bool companion_moved(bool quiet)
{
	bool in = atomic_clear(&s_in) != 0;
	bool sent = atomic_clear(&s_sent) != 0;

	return in || (sent && !quiet);
}

bool companion_busy(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool busy = s_session.out != 0;

	k_spin_unlock(&s_lock, key);
	return busy;
}

bool companion_leave(enum link_leaving why)
{
	bool told;

	k_mutex_lock(&s_calls, K_FOREVER);
	told = s_session.peer != 0 && s_ops->leaving != NULL;
	if (told)
		s_ops->leaving(s_session.peer, why, s_user);
	k_mutex_unlock(&s_calls);
	return told;
}

bool companion_left(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool left = s_session.peer == 0 || (s_session.closing && s_session.out == 0);

	k_spin_unlock(&s_lock, key);
	return left;
}

void companion_resized(uint16_t packet)
{
	k_spinlock_key_t key;
	uint32_t peer;

	k_mutex_lock(&s_calls, K_FOREVER);
	key = k_spin_lock(&s_lock);
	peer = s_session.packet != packet ? s_session.peer : 0;
	s_session.packet = packet;
	k_spin_unlock(&s_lock, key);
	if (peer != 0)
		s_ops->resized(peer, packet, s_user);
	k_mutex_unlock(&s_calls);
}

void companion_disconnected(void)
{
	k_spinlock_key_t key;

	k_mutex_lock(&s_calls, K_FOREVER);
	shut();
	key = k_spin_lock(&s_lock);
	/* Those on their way are lost with the connection, and their callbacks with them */
	s_session.out_of = 0;
	s_session.out = 0;
	s_session.closing = false;
	s_session.now = false;
	s_session.ended = false;
	k_spin_unlock(&s_lock, key);
	k_mutex_unlock(&s_calls);
}

/* ---- the GATT service, on Bluetooth's thread */

static ssize_t on_info(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
		       uint16_t len, uint16_t offset)
{
	const uint8_t info[] = { INFO_MAJOR, INFO_MINOR, link_known() ? INFO_KNOWN : 0, 0 };

	return bt_gatt_attr_read(conn, attr, buf, len, offset, info, sizeof(info));
}

static ssize_t on_inbox(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			uint16_t len, uint16_t offset, uint8_t flags)
{
	k_spinlock_key_t key;
	uint32_t generation, peer;
	bool took;

	ARG_UNUSED(attr);
	/* A packet is one write, never one put together */
	if (offset != 0 || (flags & BT_GATT_WRITE_FLAG_PREPARE))
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	if (!peer_input(conn, &generation))
		return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
	k_mutex_lock(&s_calls, K_FOREVER);
	key = k_spin_lock(&s_lock);
	peer = s_session.closing ? 0 : s_session.peer;
	k_spin_unlock(&s_lock, key);
	took = peer != 0 && s_ops->input(peer, buf, len, s_user);
	k_mutex_unlock(&s_calls);
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_packet(false, took);
#endif
	atomic_set(&s_in, 1);
	/* Always: peer_input() keeps the watch from sleeping until the link's thread has looked */
	link_wake();
	if (peer == 0)
		return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);
	if (!took) {
		LOG_WRN("no room for a packet of the companion's, ending the connection");
		end(peer, true);
		return BT_GATT_ERR(BT_ATT_ERR_INSUFFICIENT_RESOURCES);
	}
	return len;
}

static ssize_t on_listening(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			    uint16_t len, uint16_t offset)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	uint16_t value = sys_cpu_to_le16(s_session.peer != 0 ? BT_GATT_CCC_NOTIFY : 0);

	k_spin_unlock(&s_lock, key);
	return bt_gatt_attr_read(conn, attr, buf, len, offset, &value, sizeof(value));
}

static ssize_t on_listen(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			 uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *value = buf;
	ssize_t rc = len;

	ARG_UNUSED(attr);
	ARG_UNUSED(flags);
	if (offset != 0)
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	/* One byte will do, as with the host's own descriptors */
	if (len == 0 || len > sizeof(uint16_t))
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	if ((value[0] & ~BT_GATT_CCC_NOTIFY) != 0 || (len > 1 && value[1] != 0))
		return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);
	/* The attribute asks for as much: looked at again here, where a session begins */
	if (bt_conn_get_security(conn) < BT_SECURITY_L4)
		return BT_GATT_ERR(BT_ATT_ERR_AUTHENTICATION);
	k_mutex_lock(&s_calls, K_FOREVER);
	if (value[0] == 0) {
		peer_subscribed(LINK_COMPANION, false);
		shut();
	} else if (s_session.peer == 0) {
		if (open(conn))
			peer_subscribed(LINK_COMPANION, true);
		else
			rc = BT_GATT_ERR(BT_ATT_ERR_PROCEDURE_IN_PROGRESS);
	}
	k_mutex_unlock(&s_calls);
	link_wake();
	return rc;
}

/*
 * Named to come after link_bt.c's s_serial, whose place among the attributes the watch's JBM has
 * as well: the linker puts services in the order of their names, and a browser may remember them.
 */
BT_GATT_SERVICE_DEFINE(s_service, BT_GATT_PRIMARY_SERVICE(&s_service_uuid),
		       BT_GATT_CHARACTERISTIC(&s_info_uuid.uuid, BT_GATT_CHRC_READ,
					      BT_GATT_PERM_READ, on_info, NULL, NULL),
		       BT_GATT_CHARACTERISTIC(&s_inbox_uuid.uuid,
					      BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
					      BT_GATT_PERM_WRITE_AUTHEN | BT_GATT_PERM_WRITE_LESC,
					      NULL, on_inbox, NULL),
		       BT_GATT_CHARACTERISTIC(&s_outbox_uuid.uuid, BT_GATT_CHRC_NOTIFY,
					      BT_GATT_PERM_NONE, NULL, NULL, NULL),
		       BT_GATT_ATTRIBUTE(BT_UUID_GATT_CCC,
					 BT_GATT_PERM_READ | BT_GATT_PERM_WRITE_AUTHEN |
						 BT_GATT_PERM_WRITE_LESC,
					 on_listening, on_listen, NULL));

/* Outbox's value among them */
#define OUTBOX 6

/* ---- the endpoint */

/* One packet of the session numbered so is out, or was not taken */
static void sent(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool wake = false;

	if (peer == s_session.out_of && s_session.out > 0) {
		s_session.out--;
		wake = s_session.out == 0;
	}
	k_spin_unlock(&s_lock, key);
	if (wake)
		link_wake();
}

static void on_sent(struct bt_conn *conn, void *user)
{
	ARG_UNUSED(conn);
	sent(POINTER_TO_UINT(user));
}

static int endpoint_start(const struct link_endpoint *e, const struct link_endpoint_ops *ops,
			  void *user)
{
	ARG_UNUSED(e);
	if (ops == NULL || ops->opened == NULL || ops->resized == NULL || ops->input == NULL ||
	    ops->closed == NULL)
		return -EINVAL;
	k_mutex_lock(&s_calls, K_FOREVER);
	if (s_ops != NULL) {
		k_mutex_unlock(&s_calls);
		return -EALREADY;
	}
	s_ops = ops;
	s_user = user;
	/* One that comes after the bonds has missed the call */
	if (atomic_get(&s_known) >= 0 && ops->known != NULL)
		ops->known(link_known(), user);
	k_mutex_unlock(&s_calls);
	return 0;
}

static int endpoint_send(const struct link_endpoint *e, uint32_t peer, const void *packet,
			 size_t len)
{
	struct bt_gatt_notify_params params = {
		.attr = &s_service.attrs[OUTBOX],
		.data = packet,
		.len = len,
		.func = on_sent,
		.user_data = UINT_TO_POINTER(peer),
	};
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	uint32_t generation = s_session.generation;
	struct bt_conn *conn;
	int rc = 0;

	ARG_UNUSED(e);
	if (peer == 0 || peer != s_session.peer || s_session.closing)
		rc = -ENOTCONN;
	else if (len == 0 || len > s_session.packet)
		rc = -EMSGSIZE;
	else
		s_session.out++;
	k_spin_unlock(&s_lock, key);
	if (rc != 0)
		return rc;
	conn = peer_ref(generation, LINK_COMPANION);
	/* Waits for a buffer, which a connection that is lost gives back too */
	rc = conn != NULL ? bt_gatt_notify_cb(conn, &params) : -ENOTCONN;
	if (conn != NULL)
		bt_conn_unref(conn);
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_packet(true, rc == 0);
#endif
	if (rc != 0) {
		sent(peer);
		return peer == s_session.peer ? rc : -ENOTCONN;
	}
	atomic_set(&s_sent, 1);
	link_wake();
	return 0;
}

static void endpoint_close(const struct link_endpoint *e, uint32_t peer)
{
	ARG_UNUSED(e);
	end(peer, false);
}

static void endpoint_forget(const struct link_endpoint *e, uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool last = peer != 0 && peer == s_session.last;
	bt_addr_le_t phone = s_session.phone;

	ARG_UNUSED(e);
	k_spin_unlock(&s_lock, key);
	if (!last)
		return;
	/*
	 * In this order: the link's thread comes in between, and must not end the connection and
	 * let the phone back in while it does not know that the bond is to go. The bond waits for
	 * companion_left(), so for end() if the phone is still there
	 */
	pairing_forget(&phone);
	end(peer, false);
}

/* A session is a phone that was paired with, on an encrypted link: on_listen() */
static int endpoint_key(const struct link_endpoint *e, uint32_t peer, uint8_t key[LINK_KEY],
			uint8_t boot[LINK_ADDRESS])
{
	k_spinlock_key_t lock = k_spin_lock(&s_lock);
	bool here = peer != 0 && peer == s_session.peer && !s_session.closing;

	ARG_UNUSED(e);
	k_spin_unlock(&s_lock, lock);
	return here ? client_new_key(key, boot) : -ENOTCONN;
}

const struct link_endpoint link_companion = {
	.name = "companion",
	.start = endpoint_start,
	.send = endpoint_send,
	.close = endpoint_close,
	.forget = endpoint_forget,
	.key = endpoint_key,
};
