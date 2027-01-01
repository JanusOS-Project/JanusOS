// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link's side of a client's session (link/client.h): the question and its answer, the one
 * place for questions that a phone's pairing uses too, the end of a client nobody trusts, the key
 * over a restart, and which of its two addresses the watch is at. Bluetooth, the link's thread and
 * dfu's session are below, the log RAM is the real one. Its notifications are in notify.c.
 */
#include "client.h"
#include "common/check.h"
#include "fakes.h"
#include "question.h"

#include "logram/logram.h"

#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <errno.h>
#include <stdlib.h>

LOG_MODULE_REGISTER(link, CONFIG_JANUS_LINK_LOG_LEVEL);

#define JBM	  IS_ENABLED(CONFIG_JANUS_LINK_SECOND_ADDRESS)
#define RAM_IMAGE IS_ENABLED(CONFIG_JANUS_LINK_NEW_ADDRESS)
#define PEER	  (sizeof(CONFIG_JANUS_LINK_TEST_PEER) > 1)
/* The document's */
#define REST_MS 3000
#define STAY_MS 90000

int test_failures;

/* ---- the link's thread and its lock (link_bt.c) */

static bool t_locked;
static unsigned int t_wakes;

void link_lock(void)
{
	CHECK(!t_locked);
	t_locked = true;
}

void link_unlock(void)
{
	CHECK(t_locked);
	t_locked = false;
}

void link_wake(void)
{
	t_wakes++;
}

/* ---- the connection (peer.c) and Zephyr's Bluetooth */

struct bt_conn t_conn;
struct link_snapshot t_seen;
static unsigned int t_ended;

struct bt_conn *peer_ref(uint32_t generation, uint8_t listeners)
{
	if (!t_seen.connected || generation != t_seen.generation ||
	    (t_seen.listening & listeners) != listeners)
		return NULL;
	t_conn.refs++;
	return &t_conn;
}

void bt_conn_unref(struct bt_conn *conn)
{
	conn->refs--;
}

bt_security_t bt_conn_get_security(const struct bt_conn *conn)
{
	return conn->security;
}

const bt_addr_le_t *bt_conn_get_dst(const struct bt_conn *conn)
{
	return &conn->dst;
}

int bt_conn_disconnect(struct bt_conn *conn, uint8_t reason)
{
	CHECK(conn == &t_conn);
	CHECK_EQ(reason, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	t_ended++;
	return 0;
}

/* ---- the system's random numbers for keys */

static int t_random;

int __wrap_z_impl_sys_csrand_get(void *buf, size_t len);

int __wrap_z_impl_sys_csrand_get(void *buf, size_t len)
{
	if (t_random == 0)
		memset(buf, 4, len);
	return t_random;
}

/* ---- dfu's session */

static struct {
	const struct dfu_session_ops *ops;
	/* What it says when asked */
	int64_t next;
	bool done, trusted, key;
	/* What it was told */
	unsigned int answers, forgotten;
	uint32_t number;
	bool allow, own;
} t_dfu = { .next = INT64_MAX };

int dfu_session_set(const struct dfu_session_ops *ops)
{
	CHECK(t_locked);
	t_dfu.ops = ops;
	return 0;
}

bool dfu_session_answer(uint32_t number, bool allow)
{
	CHECK(t_locked);
	t_dfu.answers++;
	t_dfu.number = number;
	t_dfu.allow = allow;
	return true;
}

int64_t dfu_session_poll(void)
{
	CHECK(t_locked);
	return t_dfu.next;
}

bool dfu_session_done(void)
{
	return t_dfu.done;
}

bool dfu_session_trusted(void)
{
	return t_dfu.trusted;
}

/* A record of its own, which checks itself: 47 bytes and their sum */
static void fill(uint8_t record[DFU_SESSION_RECORD], bool own)
{
	uint8_t sum = 0;

	for (size_t i = 0; i < DFU_SESSION_RECORD - 1; i++) {
		record[i] = i == 0 ? own : (uint8_t)(i * 7 + 3);
		sum += record[i];
	}
	record[DFU_SESSION_RECORD - 1] = sum;
}

bool dfu_session_save(uint8_t record[DFU_SESSION_RECORD], bool own)
{
	CHECK(t_locked);
	memset(record, 0, DFU_SESSION_RECORD);
	if (t_dfu.key)
		fill(record, own);
	return t_dfu.key;
}

bool dfu_session_restore(const uint8_t record[DFU_SESSION_RECORD], bool *own)
{
	uint8_t good[DFU_SESSION_RECORD];

	CHECK(t_locked);
	fill(good, record[0] != 0);
	t_dfu.key = memcmp(record, good, sizeof(good)) == 0;
	*own = t_dfu.key && record[0] != 0;
	return t_dfu.key;
}

void dfu_session_forget(void)
{
	CHECK(t_locked);
	t_dfu.key = false;
	t_dfu.forgotten++;
}

/* ---- who shows the question */

static struct {
	unsigned int asked, over, trusted;
	uint32_t number;
	uint8_t who;
	bool allowed, is_trusted;
} t_shown;

static void show_ask(uint32_t number, uint8_t who, void *user)
{
	CHECK(!t_locked && user == &t_shown);
	t_shown.asked++;
	t_shown.number = number;
	t_shown.who = who;
}

static void show_over(bool allowed, void *user)
{
	CHECK(!t_locked && user == &t_shown);
	t_shown.over++;
	t_shown.allowed = allowed;
}

static void show_trusted(bool trusted, void *user)
{
	CHECK(!t_locked && user == &t_shown);
	t_shown.trusted++;
	t_shown.is_trusted = trusted;
}

static const struct link_client_ops t_ops = {
	.ask = show_ask,
	.over = show_over,
	.trusted = show_trusted,
};

/* ---- one round of the link's thread */

static int64_t t_again;
static bool t_stuck;

static void turn(void)
{
	link_lock();
	t_again = client_look(t_seen, t_stuck);
	link_unlock();
	CHECK_EQ(client_step(), 0);
	CHECK_EQ(t_conn.refs, 0);
}

static int ask(uint32_t number)
{
	int rc;

	link_lock();
	rc = t_dfu.ops->ask(number, DFU_SESSION_PAGE, t_dfu.ops->user);
	link_unlock();
	return rc;
}

static void over(bool allowed)
{
	link_lock();
	t_dfu.ops->over(allowed, t_dfu.ops->user);
	link_unlock();
}

static uint32_t seconds(void)
{
	return t_dfu.ops->wait(t_dfu.ops->user);
}

static void connect(uint8_t listening)
{
	t_seen.generation++;
	t_seen.connected = true;
	t_seen.listening = listening;
	t_conn.security = BT_SECURITY_L1;
	t_ended = 0;
}

static void disconnect(void)
{
	t_seen.connected = false;
	t_seen.listening = 0;
	turn();
}

/* ---- the tests */

static void test_nobody_shows(void)
{
	(void)client_start();
	CHECK_EQ(ask(1), -ENOTSUP);
	CHECK(!question_open());
	link_client_set(&t_ops, &t_shown);
}

/* From the system's source, and none if that has none */
static void test_random(void)
{
	uint32_t n = 7;

	CHECK_EQ(t_dfu.ops->random(&n, sizeof(n), t_dfu.ops->user), 0);
	CHECK_EQ(n, 0x04040404);
	t_random = -EIO;
	CHECK(t_dfu.ops->random(&n, sizeof(n), t_dfu.ops->user) < 0);
	t_random = 0;
}

static void test_question(void)
{
	unsigned int wakes;

	CHECK(!link_client_reply(0, true));
	CHECK_EQ(seconds(), 0);
	CHECK_EQ(ask(123456), 0);
	CHECK_EQ(t_shown.asked, 0);
	turn();
	turn();
	CHECK_EQ(t_shown.asked, 1);
	CHECK_EQ(t_shown.number, 123456);
	CHECK_EQ(t_shown.who, DFU_SESSION_PAGE);

	/* Only an answer to this number, and one */
	wakes = t_wakes;
	CHECK(!link_client_reply(123455, true));
	CHECK_EQ(t_wakes, wakes);
	turn();
	CHECK_EQ(t_dfu.answers, 0);
	CHECK(link_client_reply(123456, true));
	CHECK_EQ(t_wakes, wakes + 1);
	CHECK(!link_client_reply(123456, false));
	turn();
	turn();
	CHECK_EQ(t_dfu.answers, 1);
	CHECK_EQ(t_dfu.number, 123456);
	CHECK(t_dfu.allow);
	CHECK_EQ(t_shown.over, 0);
	over(true);
	turn();
	CHECK_EQ(t_shown.over, 1);
	CHECK(t_shown.allowed);

	/* One that comes too late is no answer to the next question */
	CHECK(!link_client_reply(123456, true));
	k_msleep(REST_MS);
	CHECK_EQ(ask(654321), 0);
	CHECK(!link_client_reply(123456, true));
	turn();
	CHECK_EQ(t_dfu.answers, 1);
	/* Nor is one given just as this one ends */
	CHECK(link_client_reply(654321, true));
	over(false);
	turn();
	CHECK_EQ(t_dfu.answers, 1);
	CHECK_EQ(t_shown.asked, 2);
	CHECK_EQ(t_shown.over, 2);
	CHECK(!t_shown.allowed);
	k_msleep(REST_MS);
}

/* A phone's pairing and a client take the one place in turns */
static void test_one_question(void)
{
	CHECK(question_take(QUESTION_PAIRING, 32000));
	CHECK(!question_take(QUESTION_PAIRING, 32000));
	CHECK_EQ(seconds(), 35);
	CHECK_EQ(ask(1), -EBUSY);
	question_end(QUESTION_CLIENT);
	CHECK(question_open());
	k_msleep(40000);
	/* Its owner's to end, however long it takes */
	CHECK_EQ(ask(1), -EBUSY);
	CHECK_EQ(seconds(), 3);
	question_end(QUESTION_PAIRING);
	CHECK(!question_open());
	CHECK_EQ(seconds(), 3);
	k_msleep(REST_MS - 100);
	CHECK_EQ(seconds(), 1);
	CHECK_EQ(ask(1), -EBUSY);
	k_msleep(100);
	CHECK_EQ(seconds(), 0);

	CHECK_EQ(ask(2), 0);
	CHECK(!question_take(QUESTION_PAIRING, 32000));
	CHECK_EQ(seconds(), 32);
	over(false);
	CHECK(!question_take(QUESTION_PAIRING, 32000));
	k_msleep(REST_MS - 100);
	CHECK(!question_take(QUESTION_PAIRING, 32000));
	k_msleep(100);
	CHECK(question_take(QUESTION_PAIRING, 32000));
	question_end(QUESTION_PAIRING);
	turn();
	k_msleep(REST_MS);
}

static void trust(bool trusted)
{
	t_dfu.trusted = trusted;
	link_lock();
	t_dfu.ops->trusted(trusted, t_dfu.ops->user);
	link_unlock();
}

static void test_trusted(void)
{
	CHECK(!link_client_trusted());
	connect(LINK_SERIAL);
	turn();
	CHECK_EQ(t_shown.trusted, 0);
	trust(true);
	CHECK(link_client_trusted());
	turn();
	turn();
	CHECK_EQ(t_shown.trusted, 1);
	CHECK(t_shown.is_trusted);
	/* It stays as long as it likes */
	CHECK_EQ(t_again, 0);
	k_msleep(2 * STAY_MS);
	turn();
	CHECK_EQ(t_ended, 0);
	trust(false);
	CHECK(!link_client_trusted());
	disconnect();
	CHECK_EQ(t_shown.trusted, 2);
	CHECK(!t_shown.is_trusted);
}

/* dfu has had enough of a client */
static void test_done(void)
{
	int64_t now;

	connect(LINK_SERIAL);
	t_dfu.next = k_uptime_get() + 40;
	turn();
	CHECK_EQ(t_again, t_dfu.next);
	t_dfu.done = true;
	turn();
	now = k_uptime_get();
	CHECK_EQ(t_ended, 1);
	t_dfu.next = INT64_MAX;
	/* Again, if it did not end, but not in a hurry */
	turn();
	CHECK_EQ(t_ended, 1);
	CHECK(t_again > now + 900 && t_again <= now + 1000);
	k_msleep(1000);
	turn();
	CHECK_EQ(t_ended, 2);
	t_dfu.done = false;
	disconnect();
	CHECK_EQ(t_again, 0);
	/* The next one, at once */
	connect(LINK_SERIAL);
	t_dfu.done = true;
	turn();
	CHECK_EQ(t_ended, 1);
	t_dfu.done = false;
	disconnect();
	/* One that takes nothing any more, trusted or not */
	connect(LINK_SERIAL);
	t_dfu.trusted = true;
	turn();
	CHECK_EQ(t_ended, 0);
	t_stuck = true;
	turn();
	CHECK_EQ(t_ended, 1);
	t_stuck = false;
	t_dfu.trusted = false;
	disconnect();
}

/* 90 s without trust, and no more */
static void test_stay(void)
{
	int64_t since;

	/* It counts from when it listens, and goes on whatever it does then */
	connect(0);
	turn();
	CHECK_EQ(t_again, 0);
	k_msleep(5000);
	t_seen.listening = LINK_SERIAL;
	turn();
	since = k_uptime_get();
	CHECK(t_again > since + STAY_MS - 100 && t_again <= since + STAY_MS);
	k_msleep(60000);
	t_seen.listening = 0;
	turn();
	t_seen.listening = LINK_SERIAL;
	turn();
	k_msleep(STAY_MS - 60000 - 100);
	turn();
	CHECK_EQ(t_ended, 0);
	k_msleep(100);
	turn();
	CHECK_EQ(t_ended, 1);
	CHECK(t_again > k_uptime_get());
	disconnect();

	/* The next client has 90 s of its own */
	connect(LINK_SERIAL);
	turn();
	since = k_uptime_get();
	CHECK(t_again > since + STAY_MS - 100 && t_again <= since + STAY_MS);

	/* It is not sent away while it asks: right after */
	k_msleep(STAY_MS - 1000);
	CHECK_EQ(ask(7), 0);
	turn();
	k_msleep(20000);
	turn();
	CHECK_EQ(t_ended, 0);
	CHECK(t_again > k_uptime_get() && t_again <= k_uptime_get() + 1000);
	over(false);
	turn();
	CHECK_EQ(t_ended, 1);
	disconnect();
	k_msleep(REST_MS);

	/* Allowed in that time, it stays */
	connect(LINK_SERIAL);
	turn();
	k_msleep(STAY_MS - 1000);
	CHECK_EQ(ask(8), 0);
	k_msleep(5000);
	over(true);
	trust(true);
	turn();
	k_msleep(STAY_MS);
	turn();
	CHECK_EQ(t_ended, 0);
	trust(false);
	disconnect();
	k_msleep(REST_MS);

	/* A paired phone's connection is its companion's, with the serial service beside it */
	connect(LINK_SERIAL | LINK_COMPANION);
	t_conn.security = BT_SECURITY_L4;
	turn();
	CHECK_EQ(t_again, 0);
	k_msleep(STAY_MS);
	turn();
	CHECK_EQ(t_ended, 0);
	disconnect();
	/* One that is encrypted and no more is not */
	connect(LINK_SERIAL);
	t_conn.security = BT_SECURITY_L2;
	turn();
	k_msleep(STAY_MS);
	turn();
	CHECK_EQ(t_ended, 1);
	disconnect();
	/* A phone whose service is the companion's alone */
	connect(LINK_COMPANION);
	turn();
	k_msleep(STAY_MS);
	turn();
	CHECK_EQ(t_ended, 0);
	disconnect();
}

/* ---- a build for tests with a client of its own, CONFIG_JANUS_LINK_TEST_PEER */

/* CMakeLists.txt's, its first byte last as Bluetooth has it */
static const bt_addr_le_t t_peer = { BT_ADDR_LE_PUBLIC,
				     { { 0xaf, 0x53, 0x00, 0x5e, 0x00, 0x00 } } };

/* One from this address asks. Whether it is let in with nobody answering; if not, it is refused */
static bool let_in(const bt_addr_le_t *from, uint32_t number)
{
	unsigned int answers = t_dfu.answers, asked = t_shown.asked, ended = t_shown.over;
	bool in;

	t_conn.dst = *from;
	connect(LINK_SERIAL);
	CHECK_EQ(ask(number), 0);
	for (int i = 0; i < 5 && t_dfu.answers == answers; i++)
		turn();
	in = t_dfu.answers != answers;
	if (!in) {
		CHECK(link_client_reply(number, false));
		turn();
	}
	/* As dfu does with the answer */
	over(in);
	turn();
	turn();
	/* Answered once, and shown and over as for anybody */
	CHECK_EQ(t_dfu.answers, answers + 1);
	CHECK_EQ(t_dfu.number, number);
	CHECK_EQ(t_dfu.allow, in);
	CHECK_EQ(t_shown.asked, asked + 1);
	CHECK_EQ(t_shown.over, ended + 1);
	CHECK_EQ(t_shown.allowed, in);
	disconnect();
	k_msleep(REST_MS);
	return in;
}

static void test_peer(void)
{
	struct link_snapshot before;
	bt_addr_le_t other = t_peer;
	unsigned int answers;

	CHECK(let_in(&t_peer, 11));
	/* Each byte counts, and so does what kind of address it is */
	for (size_t i = 0; i < sizeof(other.a.val); i++) {
		other.a.val[i] ^= 1;
		CHECK(!let_in(&other, 12 + i));
		other.a.val[i] ^= 1;
	}
	other.type = BT_ADDR_LE_RANDOM;
	CHECK(!let_in(&other, 20));
	CHECK(let_in(&t_peer, 21));

	/*
	 * A stranger asks and goes, and the client is there before the link's thread has seen
	 * either: it is not the one that asked
	 */
	answers = t_dfu.answers;
	t_conn.dst = other;
	connect(LINK_SERIAL);
	before = t_seen;
	CHECK_EQ(ask(22), 0);
	t_conn.dst = t_peer;
	connect(LINK_SERIAL);
	for (int i = 0; i < 2; i++) {
		link_lock();
		(void)client_look(before, false);
		link_unlock();
		CHECK_EQ(client_step(), 0);
	}
	CHECK_EQ(t_dfu.answers, answers);
	CHECK_EQ(t_conn.refs, 0);
	over(false);
	disconnect();
	k_msleep(REST_MS);
}

/* ---- over a restart */

static bool t_bonds;

static bool bonds(void)
{
	return t_bonds;
}

static void leave(enum link_next next)
{
	link_lock();
	client_leave(next);
	link_unlock();
	CHECK(!t_dfu.key);
}

/* What is in the RAM, put back as it was */
static bool something_left(void)
{
	uint8_t record[LOGRAM_LEFT], any = 0;

	CHECK(logram_take(record));
	for (size_t i = 0; i < sizeof(record); i++)
		any |= record[i];
	logram_leave(record);
	return any != 0;
}

static void test_restart(void)
{
	uint8_t record[LOGRAM_LEFT];

	/* The next program, which takes it once */
	t_dfu.key = true;
	leave(LINK_NEXT_OURS);
	CHECK(something_left());
	(void)client_start();
	CHECK(t_dfu.key);
	CHECK(!something_left());
	(void)client_start();
	CHECK(!t_dfu.key);

	/* A program that is not ours, and the watch switched off */
	t_dfu.key = true;
	leave(LINK_NEXT_OURS);
	t_dfu.key = true;
	leave(LINK_NEXT_OTHER);
	CHECK(!something_left());

	/* No key: what is left of an older one goes too */
	t_dfu.key = true;
	leave(LINK_NEXT_OURS);
	leave(LINK_NEXT_OURS);
	CHECK(!something_left());

	/* The RAM lost a bit */
	t_dfu.key = true;
	leave(LINK_NEXT_OURS);
	CHECK(logram_take(record));
	record[20] ^= 0x10;
	logram_leave(record);
	(void)client_start();
	CHECK(!t_dfu.key);
	CHECK(!something_left());

	/* The phones forgotten, and the client with them */
	t_dfu.key = true;
	client_forget();
	CHECK(!t_dfu.key);
}

static bool moves(void)
{
	return t_dfu.ops->moves(t_dfu.ops->user);
}

/* JanusOS is always at the watch's address, and says whether JBM will be */
static void test_address_janus(void)
{
	link_second_address(true);
	CHECK(!client_start());
	CHECK(!moves());
	link_moves_set(bonds);
	for (int i = 0; i < 2; i++) {
		uint8_t record[LOGRAM_LEFT], expected[LOGRAM_LEFT];

		t_bonds = i != 0;
		CHECK(moves() == t_bonds);
		/* What JBM goes by */
		t_dfu.key = true;
		leave(LINK_NEXT_OURS);
		fill(expected, t_bonds);
		CHECK(logram_take(record));
		CHECK(memcmp(record, expected, sizeof(record)) == 0);
		/* JanusOS is at the first one, whatever the program before has said */
		logram_leave(record);
		CHECK(!client_start());
		CHECK(t_dfu.key);
	}
}

/*
 * A RAM image is at an address of its own, which link_bt.c makes: the watch's other program is
 * somewhere else, whatever anybody knows of a bond, and JBM comes back at its second one
 */
static void test_address_ram_image(void)
{
	uint8_t record[LOGRAM_LEFT], expected[LOGRAM_LEFT];

	CHECK(moves());
	t_bonds = false;
	link_moves_set(bonds);
	for (int i = 0; i < 2; i++) {
		/* From a JBM that was at the first one, and from one at the second */
		fill(record, i != 0);
		logram_leave(record);
		CHECK(!client_start());
		CHECK(t_dfu.key);
		CHECK(moves());
		leave(LINK_NEXT_OURS);
		fill(expected, true);
		CHECK(logram_take(record));
		CHECK(memcmp(record, expected, sizeof(record)) == 0);
	}
}

static void test_address_jbm(void)
{
	uint8_t record[LOGRAM_LEFT];

	/* Nobody has said: from what the boot record knows */
	link_second_address(false);
	CHECK(!client_start());
	client_address(false);
	CHECK(!moves());
	link_second_address(true);
	CHECK(client_start());
	client_address(true);
	/* Back in JanusOS the watch is at its first one again */
	CHECK(moves());

	/* JanusOS knew better */
	fill(record, false);
	logram_leave(record);
	CHECK(!client_start());
	client_address(false);
	CHECK(!moves());
	fill(record, true);
	logram_leave(record);
	link_second_address(false);
	CHECK(client_start());
	client_address(true);

	/* The next JBM stays where this one is */
	CHECK(t_dfu.key);
	leave(LINK_NEXT_OURS);
	link_second_address(false);
	CHECK(client_start());

	/* It could not be made: it is at the first, whatever it was told */
	client_address(false);
	CHECK(!moves());
}

int main(void)
{
	test_nobody_shows();
	test_random();
	test_question();
	test_one_question();
	test_trusted();
	test_done();
	test_stay();
	if (PEER)
		test_peer();
	test_restart();
	test_notify();
	if (JBM)
		test_address_jbm();
	else if (RAM_IMAGE)
		test_address_ram_image();
	else
		test_address_janus();
	printf("%d failure(s)\n", test_failures);
	exit(test_failures != 0);
}
