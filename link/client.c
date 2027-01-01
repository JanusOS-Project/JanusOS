// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The serial service's session on the watch (link/client.h): what dfu's asks of the link, the
 * time, random bytes, the question and the end of a connection. dfu calls from under the link's
 * lock, and the program is told without it: the calls leave their notes in s_client, as the user's
 * answer does, and the link's thread does the rest.
 *
 * Over a planned restart the client's key goes through the last bytes of the log RAM
 * (logram_leave()), which the next program that has a link takes and wipes as it starts.
 */

#include "client.h"
#include "question.h"

#include "dfu/session.h"
#include "logram/logram.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <errno.h>

LOG_MODULE_DECLARE(link, CONFIG_JANUS_LINK_LOG_LEVEL);

BUILD_ASSERT(DFU_SESSION_RECORD == LOGRAM_LEFT, "the record is all that is left");
/* The keys are as good as the numbers. QEMU has only its clock for them, which is no secret */
BUILD_ASSERT(IS_ENABLED(CONFIG_CSPRNG_ENABLED) || IS_ENABLED(CONFIG_QEMU_TARGET),
	     "a watch needs a source of random numbers for keys");
BUILD_ASSERT(!IS_ENABLED(CONFIG_TEST_CSPRNG_GENERATOR) || IS_ENABLED(CONFIG_QEMU_TARGET),
	     "the random numbers of a test are for QEMU");

/* Between two tries to end a connection */
#define END_MS 1000
/*
 * How long a client may stay without the user's trust. The watch takes one connection at a time,
 * so whoever has it keeps all others out
 */
#define STAY_MS 90000
/* Whether a build for tests has a client that it lets in by itself: it has no name in any other */
#define TEST_PEER (sizeof(CONFIG_JANUS_LINK_TEST_PEER) > 1)

static const struct link_client_ops *s_ops;
static void *s_user;

static struct k_spinlock s_lock;
static struct client {
	/* The question there is, and the user's answer, for the link's thread to give */
	bool asked;
	uint32_t number;
	uint8_t who;
	bool answered;
	bool allow;
	/* How the last one ended */
	bool allowed;
	bool trusted;
} s_client;

/* The link's thread's own: what of it the program has been told */
static bool s_told_asked, s_told_trusted;

/* Whether the watch's two programs are at two addresses: JanusOS is told, and JBM is at one */
static bool (*s_moves)(void);
static bool s_second;

void link_moves_set(bool (*moves)(void))
{
	s_moves = moves;
}

#ifdef CONFIG_JANUS_LINK_SECOND_ADDRESS
void link_second_address(bool second)
{
	s_second = second;
}
#endif

void link_client_set(const struct link_client_ops *ops, void *user)
{
	s_ops = ops;
	s_user = user;
}

bool link_client_reply(uint32_t number, bool allow)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	bool taken = s_client.asked && !s_client.answered && s_client.number == number;

	if (taken) {
		s_client.answered = true;
		s_client.allow = allow;
	}
	k_spin_unlock(&s_lock, key);
	if (taken)
		link_wake();
	return taken;
}

/* volatile, or the last write to something nobody reads again could be left out */
static void wipe(void *p, size_t len)
{
	volatile uint8_t *b = p;

	while (len--)
		*b++ = 0;
}

static struct client look(void)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	struct client now = s_client;

	k_spin_unlock(&s_lock, key);
	return now;
}

bool link_client_trusted(void)
{
	return look().trusted;
}

/* ---- what the session asks for, under the link's lock */

static int64_t on_now(void *user)
{
	ARG_UNUSED(user);
	return k_uptime_get();
}

static int on_random(void *buf, size_t len, void *user)
{
	ARG_UNUSED(user);
	/* Not bt_rand(): some of its variants ask the controller, and wait for it */
	return sys_csrand_get(buf, len);
}

static uint32_t on_wait(void *user)
{
	ARG_UNUSED(user);
	return DIV_ROUND_UP(question_wait(), MSEC_PER_SEC);
}

static bool on_moves(void *user)
{
	ARG_UNUSED(user);
	/* At an address of its own, whatever JBM's is, and JBM is to keep off the first after it */
	if (IS_ENABLED(CONFIG_JANUS_LINK_NEW_ADDRESS))
		return true;
	return IS_ENABLED(CONFIG_JANUS_LINK_SECOND_ADDRESS) ? s_second :
							      s_moves != NULL && s_moves();
}

static int on_ask(uint32_t number, uint8_t who, void *user)
{
	k_spinlock_key_t key;

	ARG_UNUSED(user);
	/* Nobody who would show it */
	if (s_ops == NULL && !IS_ENABLED(CONFIG_JANUS_LINK_TEST_ANSWER))
		return -ENOTSUP;
	if (!question_take(QUESTION_CLIENT, LINK_CLIENT_MS))
		return -EBUSY;
	key = k_spin_lock(&s_lock);
	s_client.asked = true;
	s_client.answered = false;
	s_client.number = number;
	s_client.who = who;
	k_spin_unlock(&s_lock, key);
	LOG_INF("a client asks to be let in");
	return 0;
}

static void on_over(bool allowed, void *user)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	ARG_UNUSED(user);
	s_client.asked = false;
	s_client.answered = false;
	s_client.number = 0;
	s_client.allowed = allowed;
	k_spin_unlock(&s_lock, key);
	question_end(QUESTION_CLIENT);
	LOG_INF("%s", allowed ? "the client is allowed" : "the client is not allowed");
}

static void on_trusted(bool trusted, void *user)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);

	ARG_UNUSED(user);
	s_client.trusted = trusted;
	k_spin_unlock(&s_lock, key);
	if (trusted)
		LOG_INF("a trusted client is connected");
}

static const struct dfu_session_ops s_session = {
	.now = on_now,
	.random = on_random,
	.wait = on_wait,
	.ask = on_ask,
	.over = on_over,
	.trusted = on_trusted,
	.moves = on_moves,
};

/* ---- the link's start and its end */

bool client_start(void)
{
	uint8_t record[DFU_SESSION_RECORD];
	bool second = s_second, own;

	link_lock();
	(void)dfu_session_set(&s_session);
	(void)logram_take(record);
	if (dfu_session_restore(record, &own)) {
		LOG_INF("the client from before the restart is known");
		/* It was told by the program before, which knew the bonds */
		second = own;
	}
	wipe(record, sizeof(record));
	link_unlock();
	return IS_ENABLED(CONFIG_JANUS_LINK_SECOND_ADDRESS) && second;
}

void client_address(bool second)
{
	s_second = second;
}

void client_leave(enum link_next next)
{
	uint8_t record[DFU_SESSION_RECORD];

	if (next == LINK_NEXT_OURS && dfu_session_save(record, on_moves(NULL)))
		logram_leave(record);
	else
		logram_leave(NULL);
	dfu_session_forget();
	wipe(record, sizeof(record));
}

void client_forget(void)
{
	link_lock();
	dfu_session_forget();
	link_unlock();
}

int client_new_key(uint8_t key[LINK_KEY], uint8_t boot[LINK_ADDRESS])
{
	uint8_t second[LINK_ADDRESS] = { 0 };
	int rc;

	BUILD_ASSERT(LINK_KEY == DFU_SESSION_KEY, "one length of a key");
	/* JBM leaves the first one to JanusOS while a phone is paired */
	(void)link_address(true, second);
	sys_memcpy_swap(boot, second, sizeof(second));
	link_lock();
	rc = dfu_session_new_key(key);
	link_unlock();
	if (rc != 0)
		return rc;
	LOG_INF("a key for the paired phone");
	return DFU_SESSION_KEEP_S;
}

/* ---- the link's thread */

/* The connection there is, which dfu wants no more of. Returns when to look again */
static int64_t end(struct link_snapshot seen, bool wanted)
{
	static int64_t again;
	struct bt_conn *conn;
	int64_t now = k_uptime_get();

	if (!wanted || !seen.connected) {
		again = 0;
		return 0;
	}
	if (now < again)
		return again;
	again = now + END_MS;
	conn = peer_ref(seen.generation, 0);
	if (conn != NULL) {
		LOG_WRN("a client that may not use the watch, ending its connection");
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		bt_conn_unref(conn);
	}
	return again;
}

/*
 * When a client's time without trust is over, 0 for never: not for one that is trusted, nor for a
 * phone's companion, which is on an encrypted link of its own beside the serial service. It counts
 * from the first time it listened, whatever it does then.
 */
static int64_t stay(struct link_snapshot seen)
{
	static uint32_t generation;
	static int64_t until;
	struct bt_conn *conn;
	bool encrypted;

	if (!seen.connected || !(seen.listening & LINK_SERIAL) || dfu_session_trusted())
		return 0;
	if (until == 0 || seen.generation != generation) {
		generation = seen.generation;
		until = k_uptime_get() + STAY_MS;
	}
	conn = peer_ref(seen.generation, 0);
	if (conn == NULL)
		return 0;
	encrypted = bt_conn_get_security(conn) >= BT_SECURITY_L4;
	bt_conn_unref(conn);
	return encrypted ? 0 : until;
}

int64_t client_look(struct link_snapshot seen, bool stuck)
{
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	struct client now = s_client;
	int64_t until, ends, over;
	bool late;

	s_client.answered = false;
	k_spin_unlock(&s_lock, key);
	/* One that is too late is none: the look at the time after it says so */
	if (now.asked && now.answered)
		(void)dfu_session_answer(now.number, now.allow);
	/* Asked on the connection seen: a question ends with its own, before the next is heard */
	else if (TEST_PEER && now.asked)
		client_test_peer(seen.generation, now.number);
	until = dfu_session_poll();
	over = stay(seen);
	/* Not in the middle of a question, maybe a phone's: again soon, nobody tells its end */
	late = over != 0 && k_uptime_get() >= over;
	ends = end(seen, (late && !question_open()) || dfu_session_done() || stuck);
	if (ends == 0 && over != 0)
		ends = late ? k_uptime_get() + END_MS : over;
	return ends != 0 && ends < until ? ends : until == INT64_MAX ? 0 : until;
}

int64_t client_step(void)
{
	struct client now = look();

	if (s_told_asked && !now.asked) {
		s_told_asked = false;
		if (IS_ENABLED(CONFIG_JANUS_LINK_TEST_ANSWER))
			client_test_over();
		if (s_ops != NULL)
			s_ops->over(now.allowed, s_user);
	}
	if (!s_told_asked && now.asked) {
		s_told_asked = true;
		if (IS_ENABLED(CONFIG_JANUS_LINK_TEST_ANSWER))
			client_test_ask(now.number);
		if (s_ops != NULL)
			s_ops->ask(now.number, now.who, s_user);
	}
	if (s_told_trusted != now.trusted) {
		s_told_trusted = now.trusted;
		if (s_ops != NULL && s_ops->trusted != NULL)
			s_ops->trusted(now.trusted, s_user);
	}
	return IS_ENABLED(CONFIG_JANUS_LINK_TEST_ANSWER) && now.asked ?
		       client_test_step(now.number) :
		       0;
}
