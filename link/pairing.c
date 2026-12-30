// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Pairing and the bonds (link/pairing.h), with Zephyr's Security Manager. Its callbacks, on
 * Bluetooth's thread, and the user's answers leave their notes in s_pairing; the link's thread does
 * what has to be done with Bluetooth, in pairing_step().
 *
 * A pairing has the watch's one place for a question from the request on (question.h).
 *
 * Zephyr has a slot for a phone's keys taken from the first request on, before anybody is asked.
 * CONFIG_BT_MAX_PAIRED therefore has one slot more than phones are remembered: were the oldest
 * bond given up for the slot instead (CONFIG_BT_KEYS_OVERWRITE_OLDEST), anybody nearby could
 * delete the watch's bonds one by one, just by asking.
 */

#include "companion.h"
#include "link/pairing.h"
#include "question.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(link, CONFIG_JANUS_LINK_LOG_LEVEL);

BUILD_ASSERT(CONFIG_BT_MAX_PAIRED > CONFIG_JANUS_COMPANION_PHONES,
	     "a pairing needs a slot of its own while the bonds before it are kept");
BUILD_ASSERT(LINK_PAIRING_REST_MS == QUESTION_REST_MS, "one rest after every question");
BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_KEYS_OVERWRITE_OLDEST), "a mere request would delete a bond");

/* In a pairing request (Core Specification, volume 3, part H, 3.5.1) */
#define AUTH_BONDING	    BIT(0)
#define AUTH_SC		    BIT(3)
#define IO_DISPLAY_YESNO    1
#define IO_KEYBOARD_DISPLAY 4
/* Past Bluetooth's own 30 s, for the exchange before the number is there */
#define RUNNING_MS 32000

static const struct link_pairing_ops *s_ops;
static void *s_user;

enum step {
	NONE,
	/* Accepted: keys are exchanged, no number yet */
	RUNNING,
	/* The user is asked */
	ASKED,
	/* Answered with yes here; not yet on the phone, or the keys are not all over */
	AGREED,
};

static struct k_spinlock s_lock;
static struct {
	enum step step;
	uint32_t generation;
	uint32_t number;
	/* The user's answer, for the link's thread to give */
	bool answered;
	bool accept;
	/* When this step is given up */
	int64_t until;
	/* There may be other bonds than s_order has */
	bool changed;
	/* link_pairing_forget() was called and is not done */
	bool forget;
	/*
	 * pairing_forget() was, for this phone, which has until then to hear the last words. There
	 * is never a second one: the link's thread sees to this one before anybody else can connect
	 */
	bool forget_one;
	bt_addr_le_t phone;
	int64_t leaves;
	/* pairing_start() is done, and the link's thread there or about to be */
	bool up;
} s_pairing;

/* The link's thread's own, and link_start()'s before it: the bonds, the oldest pairing first */
static bt_addr_le_t s_order[CONFIG_BT_MAX_PAIRED];
static size_t s_count;
/* While forgetting: how long the companion has to say goodbye. 0 if it was not told yet */
static int64_t s_leaving;

void link_pairing_set(const struct link_pairing_ops *ops, void *user)
{
	s_ops = ops;
	s_user = user;
}

bool link_pairing_reply(uint32_t number, bool accept)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool taken = s_pairing.step == ASKED && !s_pairing.answered && s_pairing.number == number;

	if (taken) {
		s_pairing.answered = true;
		s_pairing.accept = accept;
	}
	k_spin_unlock(&s_lock, key);
	if (taken)
		link_wake();
	return taken;
}

bool link_pairing_forget(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool up = s_pairing.up;

	s_pairing.forget = up;
	k_spin_unlock(&s_lock, key);
	if (up)
		link_wake();
	return up;
}

void pairing_forget(const bt_addr_le_t *phone)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	if (!s_pairing.forget_one)
		s_pairing.leaves = k_uptime_get() + LEAVE_MS;
	s_pairing.forget_one = true;
	bt_addr_le_copy(&s_pairing.phone, phone);
	k_spin_unlock(&s_lock, key);
	link_wake();
}

bool pairing_busy(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool busy = s_pairing.step != NONE;

	k_spin_unlock(&s_lock, key);
	return busy;
}

/* The pairing under way is over, if there is one. The first to say so is who counts. */
static void over(bool paired)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	enum step was = s_pairing.step;

	if (was != NONE) {
		s_pairing.step = NONE;
		s_pairing.answered = false;
		question_end(QUESTION_PAIRING);
		s_pairing.changed = true;
	}
	k_spin_unlock(&s_lock, key);
	if (was == NONE)
		return;
	LOG_INF("%s", paired ? "paired with a phone" : "a pairing failed");
	if (was != RUNNING)
		s_ops->over(paired, s_user);
	link_wake();
}

void pairing_disconnected(void)
{
	over(false);
}

/* ---- Zephyr's callbacks, on Bluetooth's thread, or on the one that cancels */

static enum bt_security_err on_accept(struct bt_conn *conn,
				      const struct bt_conn_pairing_feat *const feat)
{
	struct link_snapshot seen = peer_snapshot();
	int64_t now = k_uptime_get();
	k_spinlock_key_t key;
	bool taken;

	ARG_UNUSED(conn);
	if (!(feat->auth_req & AUTH_SC) || !(feat->auth_req & AUTH_BONDING))
		return BT_SECURITY_ERR_AUTH_REQUIREMENT;
	/* With anything else no two numbers are compared: one is typed in, or nobody is asked */
	if (feat->io_capability != IO_DISPLAY_YESNO && feat->io_capability != IO_KEYBOARD_DISPLAY)
		return BT_SECURITY_ERR_AUTH_REQUIREMENT;
	key = k_spin_lock(&s_lock);
	taken = s_ops != NULL && seen.connected && s_pairing.step == NONE && !s_pairing.forget &&
		!s_pairing.forget_one && question_take(QUESTION_PAIRING, RUNNING_MS);
	if (taken) {
		s_pairing.step = RUNNING;
		s_pairing.generation = seen.generation;
		s_pairing.answered = false;
		s_pairing.until = now + RUNNING_MS;
	}
	k_spin_unlock(&s_lock, key);
	if (!taken)
		return BT_SECURITY_ERR_PAIR_NOT_ALLOWED;
	link_wake();
	return BT_SECURITY_ERR_SUCCESS;
}

static void on_confirm(struct bt_conn *conn, unsigned int number)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool ask = s_pairing.step == RUNNING;

	ARG_UNUSED(conn);
	if (ask) {
		s_pairing.step = ASKED;
		s_pairing.number = number;
		s_pairing.until = k_uptime_get() + LINK_PAIRING_MS;
	}
	k_spin_unlock(&s_lock, key);
	if (!ask)
		return;
	LOG_INF("a phone wants to pair");
	s_ops->ask(number, s_user);
	link_wake();
}

/* A number to type in at the phone: on_accept() lets no phone in that would do so */
static void on_display(struct bt_conn *conn, unsigned int number)
{
	ARG_UNUSED(number);
	bt_conn_auth_cancel(conn);
}

static void on_cancel(struct bt_conn *conn)
{
	ARG_UNUSED(conn);
	over(false);
}

static void on_complete(struct bt_conn *conn, bool bonded)
{
	ARG_UNUSED(conn);
	over(bonded);
}

static void on_failed(struct bt_conn *conn, enum bt_security_err reason)
{
	ARG_UNUSED(conn);
	LOG_DBG("pairing: %d", reason);
	over(false);
}

/* Display and yes or no: what makes Zephyr offer the numbers to be compared */
static const struct bt_conn_auth_cb s_auth = {
	.pairing_accept = on_accept,
	.passkey_display = on_display,
	.passkey_confirm = on_confirm,
	.cancel = on_cancel,
};

static struct bt_conn_auth_info_cb s_auth_info = {
	.pairing_complete = on_complete,
	.pairing_failed = on_failed,
};

/* ---- the bonds */

struct bonds {
	bt_addr_le_t addr[CONFIG_BT_MAX_PAIRED];
	size_t n;
};

static void collect(const struct bt_bond_info *info, void *user)
{
	struct bonds *b = user;

	if (b->n < ARRAY_SIZE(b->addr))
		bt_addr_le_copy(&b->addr[b->n++], &info->addr);
}

static bool among(const bt_addr_le_t *addr, const bt_addr_le_t *list, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (bt_addr_le_eq(addr, &list[i]))
			return true;
	}
	return false;
}

/*
 * Bring s_order up to date with Zephyr's bonds, new ones last, and give up the oldest while there
 * are too many. After a start they are in the order the settings file has them: that in which they
 * were stored.
 */
static void sort_bonds(void)
{
	struct bonds have = { .n = 0 };
	size_t kept = 0;

	bt_foreach_bond(BT_ID_DEFAULT, collect, &have);
	for (size_t i = 0; i < s_count; i++) {
		if (among(&s_order[i], have.addr, have.n))
			bt_addr_le_copy(&s_order[kept++], &s_order[i]);
	}
	for (size_t i = 0; i < have.n; i++) {
		if (!among(&have.addr[i], s_order, kept))
			bt_addr_le_copy(&s_order[kept++], &have.addr[i]);
	}
	while (kept > CONFIG_JANUS_COMPANION_PHONES) {
		bt_addr_le_t oldest = s_order[0];

		LOG_INF("one phone too many, forgetting the oldest");
		memmove(&s_order[0], &s_order[1], --kept * sizeof(s_order[0]));
		bt_unpair(BT_ID_DEFAULT, &oldest);
	}
	s_count = kept;
	companion_known(kept > 0);
}

/* ---- the link's thread */

static void disconnect(struct link_snapshot seen)
{
	struct bt_conn *conn = peer_ref(seen.generation, 0);

	if (conn == NULL)
		return;
	bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	bt_conn_unref(conn);
}

/* The user's answer, or none in time, given to Bluetooth. Returns when to look again */
static int64_t answer(struct link_snapshot seen)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	enum step step = s_pairing.step;
	bool late = step != NONE && k_uptime_get() >= s_pairing.until;
	bool yes = step == ASKED && s_pairing.answered && s_pairing.accept && !late;
	bool no = step == ASKED && !yes && (s_pairing.answered || late);
	int64_t until = step == NONE || late ? 0 : s_pairing.until;
	struct bt_conn *conn;
	int rc = 0;

	if (yes)
		s_pairing.step = AGREED;
	k_spin_unlock(&s_lock, key);
	if (!yes && !no && !late)
		return until;
	conn = peer_ref(s_pairing.generation, 0);
	if (conn == NULL) {
		over(false);
		return 0;
	}
	/* Only who is still asked can say no: later, the connection's end tells the phone */
	if (yes)
		rc = bt_conn_auth_passkey_confirm(conn);
	else if (no)
		rc = bt_conn_auth_cancel(conn);
	bt_conn_unref(conn);
	if (rc != 0 || (late && !no)) {
		LOG_WRN("a pairing given up (%d)", rc);
		disconnect(seen);
		over(false);
		return 0;
	}
	return yes ? until : 0;
}

/* The companion first, which may have a second to say goodbye; then the bonds */
static int64_t forget(struct link_snapshot seen)
{
	k_spinlock_key_t key;
	int64_t now = k_uptime_get();

	if (s_leaving == 0) {
		s_leaving = companion_leave(LINK_FORGOTTEN) ? now + LEAVE_MS : now;
	}
	if (!companion_left() && now < s_leaving)
		return s_leaving;
	s_leaving = 0;
	/* Those asked for from here on are another time's */
	key = k_spin_lock(&s_lock);
	s_pairing.forget = false;
	k_spin_unlock(&s_lock, key);
	/* Ends a connection with a bond too, and only this thread has the link advertise again */
	bt_unpair(BT_ID_DEFAULT, NULL);
	/* Or a phone would be known again right away */
	if (pairing_busy())
		disconnect(seen);
	client_forget();
	sort_bonds();
	LOG_INF("no phone is known any more");
	s_ops->forgotten(s_user);
	return 0;
}

/* One phone, whose companion has said its last words already. The others stay as they are */
static int64_t forget_one(void)
{
	bool left = companion_left();
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool now = s_pairing.forget_one && (left || k_uptime_get() >= s_pairing.leaves);
	int64_t until = s_pairing.forget_one && !now ? s_pairing.leaves : 0;
	bt_addr_le_t phone = s_pairing.phone;

	if (now)
		s_pairing.forget_one = false;
	k_spin_unlock(&s_lock, key);
	if (now) {
		/* Ends its connection too */
		bt_unpair(BT_ID_DEFAULT, &phone);
		/* The key may be this phone's. A web page's user compares a number once more */
		client_forget();
		sort_bonds();
		LOG_INF("a phone is forgotten, %zu known", s_count);
	}
	return until;
}

/* The sooner of two uptimes, 0 for never */
static int64_t sooner(int64_t a, int64_t b)
{
	return a == 0 || (b != 0 && b < a) ? b : a;
}

int64_t pairing_step(struct link_snapshot seen)
{
	k_spinlock_key_t key;
	int64_t until = answer(seen);
	bool changed, forgets;

	key = k_spin_lock(&s_lock);
	/* Zephyr lists a phone as bonded before its keys are all there */
	changed = s_pairing.changed && s_pairing.step == NONE;
	if (changed)
		s_pairing.changed = false;
	forgets = s_pairing.forget;
	k_spin_unlock(&s_lock, key);
	if (changed)
		sort_bonds();
	until = sooner(until, forget_one());
	if (forgets && s_ops != NULL)
		until = sooner(until, forget(seen));
	return until;
}

int pairing_start(void)
{
	k_spinlock_key_t key;
	int rc = bt_conn_auth_cb_register(&s_auth);

	if (rc == 0)
		rc = bt_conn_auth_info_cb_register(&s_auth_info);
	if (rc != 0)
		return rc;
	if (s_ops != NULL)
		s_ops->restore(s_user);
	sort_bonds();
	LOG_INF("%zu phone(s) known", s_count);
	key = k_spin_lock(&s_lock);
	s_pairing.up = true;
	k_spin_unlock(&s_lock, key);
	return 0;
}
