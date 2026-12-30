// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link's session (docs/architecture/link-session.md) against a client in memory: the shared
 * vectors, byte for byte; what a client without trust gets of the receiver, which is nothing; the
 * limits, on a clock of the test's own; and that the secrets are gone when they end.
 *
 * The watch's side runs on a thread with the stack of the Bluetooth link's, the client's on
 * main()'s, so what is left on the one's stack is the watch's own.
 */
#include "test_session.h"

#include "common/check.h"
#include "crypto.h"
#include "dfu/dfu.h"
#include "dfu/session.h"
#include "dfu_internal.h"
#include "osal/mem.h"
#include "seal.h"
#include "session_vectors.h"

#include <zephyr/kernel.h>
#include <zephyr/linker/linker-defs.h>

#include <errno.h>

#define S	 1000
#define ARRAY(a) (sizeof(a) / sizeof((a)[0]))

/* What is checked in each of many cases, named when it fails */
#define IN(name, before)                                        \
	do {                                                    \
		if (test_failures != (before))                  \
			printf("  in: %s\n", test_ascii(name)); \
	} while (0)

/* ---------------------------------------------------------------- the watch's thread */

/* CONFIG_JANUS_LINK_STACK_SIZE's, of which the link itself uses some */
#define LINK_STACK 4096

static K_THREAD_STACK_DEFINE(link_stack, LINK_STACK);
static struct k_thread link_thread;
static K_SEM_DEFINE(link_go, 0, 1);
static K_SEM_DEFINE(link_done, 0, 1);

static struct job {
	void (*run)(struct job *j);
	const void *buf;
	size_t len;
	uint32_t number;
	bool yes;
	uint8_t *out;
	int64_t ret;
} job;

static void link_run(void *a, void *b, void *c)
{
	(void)a;
	(void)b;
	(void)c;
	for (;;) {
		(void)k_sem_take(&link_go, K_FOREVER);
		job.run(&job);
		k_sem_give(&link_done);
	}
}

static int64_t on_link(struct job j)
{
	job = j;
	k_sem_give(&link_go);
	(void)k_sem_take(&link_done, K_FOREVER);
	return job.ret;
}

static void do_input(struct job *j)
{
	dfu_rx_input(j->buf, j->len);
	(void)dfu_session_poll();
}

static void do_poll(struct job *j)
{
	j->ret = dfu_session_poll();
}

static void do_answer(struct job *j)
{
	j->ret = dfu_session_answer(j->number, j->yes);
}

static void do_gone(struct job *j)
{
	(void)j;
	dfu_rx_disconnected();
}

static void do_push(struct job *j)
{
	dfu_remote_poll();
	j->ret = dfu_log_poll();
}

static void do_new_key(struct job *j)
{
	j->ret = dfu_session_new_key(j->out);
}

static void do_save(struct job *j)
{
	j->ret = dfu_session_save(j->out, j->yes);
}

static void do_restore(struct job *j)
{
	bool own = false;

	j->ret = dfu_session_restore(j->buf, &own);
	j->ret |= own ? 2 : 0;
}

static void do_forget(struct job *j)
{
	(void)j;
	dfu_session_forget();
}

/* ---------------------------------------------------------------- what the watch has around it */

static int64_t t_now;
static uint32_t t_place;
static int t_ask_ret;
static bool t_moves, t_no_random;

static struct {
	uint32_t number;
	uint8_t who;
	int asks, over, allowed, trusted, lost;
} seen;

/* The random bytes of a vector, one after the other; after them, or without, new ones each time */
static struct {
	struct vector_list list;
	size_t at;
	uint32_t count;
} rnd;

static int64_t w_now(void *user)
{
	(void)user;
	return t_now;
}

static void any_bytes(const char *whose, uint32_t n, void *buf, size_t len)
{
	const struct dfu_piece p[] = { { whose, strlen(whose) }, { &n, sizeof(n) } };
	uint8_t h[DFU_SHA256_LEN];

	CHECK(len <= sizeof(h));
	CHECK_EQ(dfu_hash(p, 2, h), 0);
	memcpy(buf, h, len);
	dfu_wipe(h, sizeof(h));
}

static int w_random(void *buf, size_t len, void *user)
{
	(void)user;
	if (t_no_random)
		return -EIO;
	if (rnd.at < rnd.list.n) {
		const struct vector_bytes *b = &rnd.list.item[rnd.at++];

		CHECK_EQ(len, b->n);
		memcpy(buf, b->p, len < b->n ? len : b->n);
	} else {
		any_bytes("watch", rnd.count++, buf, len);
	}
	return 0;
}

static uint32_t w_wait(void *user)
{
	(void)user;
	return t_place;
}

static int w_ask(uint32_t number, uint8_t who, void *user)
{
	(void)user;
	if (t_ask_ret != 0)
		return t_ask_ret;
	seen.number = number;
	seen.who = who;
	seen.asks++;
	return 0;
}

static void w_over(bool allowed, void *user)
{
	(void)user;
	seen.over++;
	seen.allowed += allowed;
}

static void w_trusted(bool trusted, void *user)
{
	(void)user;
	if (trusted)
		seen.trusted++;
	else
		seen.lost++;
}

static bool w_moves(void *user)
{
	(void)user;
	return t_moves;
}

static const struct dfu_session_ops ops = {
	.now = w_now,
	.random = w_random,
	.wait = w_wait,
	.ask = w_ask,
	.over = w_over,
	.trusted = w_trusted,
	.moves = w_moves,
};

/* Everything behind the gate: how often any of it was reached */
static int touched;

static int g_prepare(const struct dfu_image *imgs, size_t n, void *user)
{
	(void)imgs;
	(void)n;
	(void)user;
	touched++;
	return 0;
}

static int g_begin(uint8_t id, uint32_t size, void *user)
{
	(void)id;
	(void)size;
	(void)user;
	touched++;
	return 0;
}

static int g_write(uint8_t id, uint32_t off, const void *buf, size_t len, void *user)
{
	(void)id;
	(void)off;
	(void)buf;
	(void)len;
	(void)user;
	touched++;
	return 0;
}

static int g_read(uint8_t id, uint32_t off, void *buf, size_t len, void *user)
{
	(void)id;
	(void)off;
	(void)user;
	touched++;
	memset(buf, 0, len);
	return 0;
}

static void g_end(int status, void *user)
{
	(void)status;
	(void)user;
	touched++;
}

static const struct dfu_sink sink = {
	.prepare = g_prepare,
	.begin = g_begin,
	.write = g_write,
	.read = g_read,
	.end = g_end,
};

static int g_read_page(uint32_t block, uint32_t page, void *data, void *spare, void *user)
{
	(void)block;
	(void)page;
	(void)user;
	touched++;
	memset(data, 0x5A, 2048);
	memset(spare, 0xFF, 128);
	return 0;
}

static int g_is_bad(uint32_t block, void *user)
{
	(void)block;
	(void)user;
	return 0;
}

static const struct dfu_backup backup = {
	.page_size = 2048,
	.spare_size = 128,
	.pages_per_block = 64,
	.blocks = 1024,
	.read_page = g_read_page,
	.is_bad = g_is_bad,
	.end = g_end,
};

static uint32_t view_seq = 1;

static void g_view(struct dfu_view *v, void *user)
{
	(void)user;
	touched++;
	memset(v, 0, sizeof(*v));
	v->seq = view_seq;
}

static int g_answer(uint8_t answer, uint8_t screen, void *user)
{
	(void)answer;
	(void)screen;
	(void)user;
	touched++;
	return 0;
}

static const struct dfu_remote remote = { .view = g_view, .answer = g_answer };

static int g_reboot(uint8_t into, void *user)
{
	(void)into;
	(void)user;
	touched++;
	return 0;
}

static int g_resource(const uint8_t *req, size_t len, uint8_t *out, size_t cap)
{
	(void)req;
	(void)len;
	(void)out;
	(void)cap;
	touched++;
	return 0;
}

static const struct dfu_control control = { .resource = g_resource, .reboot = g_reboot };

static uint64_t log_end = 64;

static size_t g_log_read(uint64_t seq, void *buf, size_t len, uint64_t *from, void *user)
{
	size_t n = seq < log_end ? (size_t)(log_end - seq) : 0;

	(void)user;
	touched++;
	*from = seq;
	if (n > len)
		n = len;
	memset(buf, 'l', n);
	return n;
}

static uint64_t g_log_end(uint32_t *session, void *user)
{
	(void)user;
	*session = 1;
	return log_end;
}

static size_t g_crash(void *buf, size_t size, void *user)
{
	(void)user;
	touched++;
	memset(buf, 'c', size < 32 ? size : 32);
	return size < 32 ? size : 32;
}

static const struct dfu_log logs = { .read = g_log_read, .end = g_log_end, .crash = g_crash };

static int g_shell(const char *line, char *out, size_t size, size_t *len, bool *cut, void *user)
{
	(void)line;
	(void)out;
	(void)size;
	(void)user;
	touched++;
	*len = 0;
	*cut = false;
	return 0;
}

static const struct dfu_shell shell = { .run = g_shell };

/* As the watch of the vectors' connections: all it tells is its model and its version */
static const struct dfu_device_info device = {
	.model = "hk10promax",
	.version = "JanusOS test",
	.program = DFU_INFO_JANUS,
};

/* ---------------------------------------------------------------- the air between them */

/* The watch's notifications since the last sent(), each a frame */
static uint8_t wire[24 * 1024];
static struct {
	size_t off, len;
} frame[256];
static size_t frames, frames_read, wire_used;

static int air_send(const void *buf, size_t len, void *user)
{
	(void)user;
	CHECK(frames < ARRAY(frame) && wire_used + len <= sizeof(wire));
	if (frames >= ARRAY(frame) || wire_used + len > sizeof(wire))
		return -ENOMEM;
	memcpy(&wire[wire_used], buf, len);
	frame[frames].off = wire_used;
	frame[frames++].len = len;
	wire_used += len;
	return 0;
}

static struct dfu_link air = { .send = air_send, .mtu = 244 };

static void clear_air(void)
{
	frames = frames_read = wire_used = 0;
}

static void write_frame(const uint8_t *buf, size_t len)
{
	(void)on_link((struct job){ .run = do_input, .buf = buf, .len = len });
}

/* One message, of a category, in as many frames as it takes */
static void write_message(uint8_t category, const uint8_t *m, size_t len)
{
	static uint8_t f[512];
	size_t off = 0, head = 4, n;

	do {
		n = len - off < air.mtu - head ? len - off : air.mtu - head;
		f[0] = category;
		if (off == 0) {
			f[1] = n == len ? DFU_FRAG_WHOLE : DFU_FRAG_FIRST;
			put_le16(&f[2], (uint16_t)len);
		} else {
			f[1] = off + n == len ? DFU_FRAG_LAST : DFU_FRAG_MIDDLE;
		}
		memcpy(&f[head], m + off, n);
		write_frame(f, head + n);
		off += n;
		head = 2;
	} while (off < len);
}

/* ---------------------------------------------------------------- the client */

static struct {
	uint8_t pair[2 + DFU_P256_PUBLIC_LEN];
	uint8_t private[DFU_KEY_LEN];
	uint8_t public[DFU_P256_PUBLIC_LEN];
	uint8_t commitment[DFU_SHA256_LEN];
	uint8_t na[16], nb[16];
	uint8_t key[DFU_KEY_LEN];
	uint32_t number;
	/* What a refused PAIR says to wait */
	uint16_t wait;
	struct dfu_way to_watch, to_client;
	uint32_t count;
} c;

struct message {
	/* 0: there is none; DFU_CATE_SEALED only if it opened */
	uint8_t category;
	uint16_t id;
	const uint8_t *body;
	size_t len;
};

/* The next message of the watch's, put together and opened */
static struct message next_message(void)
{
	static uint8_t whole[DFU_MSG_MAX + DFU_SEAL], plain[DFU_MSG_MAX];
	const uint8_t *m = whole;
	struct message r = { 0 };
	size_t want = 0, have = 0;
	uint8_t category = 0;

	while (frames_read < frames) {
		const uint8_t *f = &wire[frame[frames_read].off];
		size_t len = frame[frames_read++].len, head = f[1] <= DFU_FRAG_FIRST ? 4 : 2;

		if (head == 4) {
			category = f[0];
			want = get_le16(&f[2]);
			have = 0;
		}
		CHECK(len >= head && f[0] == category && have + len - head <= want);
		if (len < head || have + len - head > sizeof(whole))
			return r;
		memcpy(&whole[have], &f[head], len - head);
		have += len - head;
		if (have == want)
			break;
	}
	if (want == 0 || have != want)
		return r;
	if (category == DFU_CATE_SEALED) {
		int n = dfu_way_open(&c.to_client, whole, want, plain);

		if (n < 0)
			return r;
		m = plain;
		want = (size_t)n;
	}
	r = (struct message){ category, get_le16(m), m + DFU_MSG_HDR, get_le16(m + 2) };
	CHECK_EQ(r.len + DFU_MSG_HDR, want);
	return r;
}

/* A message to the watch; what it had sent before is dropped, so that what comes is its answer */
static void tell(bool sealed, uint16_t id, const void *body, size_t len)
{
	static uint8_t m[DFU_MSG_MAX], x[DFU_MSG_MAX + DFU_SEAL];

	clear_air();
	put_le16(m, id);
	put_le16(m + 2, (uint16_t)len);
	if (len != 0)
		memcpy(m + DFU_MSG_HDR, body, len);
	if (!sealed) {
		write_message(DFU_CATE, m, DFU_MSG_HDR + len);
		return;
	}
	CHECK_EQ(dfu_way_seal(&c.to_watch, m, DFU_MSG_HDR + len, x), DFU_MSG_HDR + len + DFU_SEAL);
	write_message(DFU_CATE_SEALED, x, DFU_MSG_HDR + len + DFU_SEAL);
}

/* The result of the one message there is, which has this id; -1 if there is none or another */
static int result(uint8_t category, uint16_t id)
{
	struct message m = next_message();

	if (m.category != category || m.id != id || m.len < 1 || frames_read != frames)
		return -1;
	return m.len == 1 ? m.body[0] : get_le16(m.body);
}

static int client_hmac(const uint8_t key[DFU_KEY_LEN], const char *label, uint8_t *out)
{
	const struct dfu_piece p[] = {
		{ label, strlen(label) },
		{ c.na, sizeof(c.na) },
		{ c.nb, sizeof(c.nb) },
	};

	return dfu_hmac(key, p, strcmp(label, "id") == 0 ? 1 : 3, out);
}

/* The two sending keys of c.key and the nonces */
static void client_ways(void)
{
	uint8_t k[DFU_SHA256_LEN];

	CHECK_EQ(client_hmac(c.key, "to watch", k), 0);
	CHECK_EQ(dfu_way_begin(&c.to_watch, k, true), 0);
	CHECK_EQ(client_hmac(c.key, "to client", k), 0);
	CHECK_EQ(dfu_way_begin(&c.to_client, k, false), 0);
}

/* PAIR: its result */
static int pair(uint8_t who)
{
	struct message m;

	any_bytes("client", c.count++, c.private, sizeof(c.private));
	c.pair[0] = 1;
	c.pair[1] = who;
	CHECK_EQ(dfu_p256_public(c.private, &c.pair[2]), 0);
	tell(false, DFU_MSG_PAIR, c.pair, sizeof(c.pair));
	m = next_message();
	CHECK_EQ(m.category, DFU_CATE);
	CHECK_EQ(m.id, DFU_MSG_PAIR_REPLY);
	CHECK(frames_read == frames);
	if (m.len < 6)
		return -1;
	CHECK_EQ(m.body[2], 1);
	c.wait = get_le16(&m.body[4]);
	if (m.len == 6)
		return get_le16(m.body);
	CHECK_EQ(get_le16(m.body), 0);
	CHECK_EQ(m.len, 103);
	memcpy(c.public, &m.body[6], sizeof(c.public));
	memcpy(c.commitment, &m.body[71], sizeof(c.commitment));
	return 0;
}

/* PAIR_NONCE: its result; the number, K and the sending keys are made, the commitment checked */
static int nonce(void)
{
	const struct dfu_piece committed[] = {
		{ "commit", 6 },
		{ c.pair, sizeof(c.pair) },
		{ c.public, sizeof(c.public) },
		{ c.nb, sizeof(c.nb) },
	};
	const struct dfu_piece all[] = {
		{ "janus link 1", 12 }, { c.pair, sizeof(c.pair) }, { c.public, sizeof(c.public) },
		{ c.na, sizeof(c.na) }, { c.nb, sizeof(c.nb) },
	};
	uint8_t t[DFU_SHA256_LEN], h[DFU_SHA256_LEN], z[DFU_KEY_LEN];
	const struct dfu_piece number[] = { { "number", 6 }, { t, sizeof(t) } };
	struct message m;

	any_bytes("client", c.count++, c.na, sizeof(c.na));
	tell(false, DFU_MSG_PAIR_NONCE, c.na, sizeof(c.na));
	m = next_message();
	CHECK_EQ(m.category, DFU_CATE);
	CHECK_EQ(m.id, DFU_MSG_PAIR_NUMBER);
	CHECK(frames_read == frames);
	if (m.len != 20)
		return m.len == 4 ? get_le16(m.body) : -1;
	CHECK_EQ(get_le16(m.body), 0);
	CHECK_EQ(get_le16(&m.body[2]), 29);
	memcpy(c.nb, &m.body[4], sizeof(c.nb));
	CHECK_EQ(dfu_hash(committed, 4, h), 0);
	CHECK(memcmp(h, c.commitment, sizeof(h)) == 0);
	CHECK_EQ(dfu_hash(all, 5, t), 0);
	CHECK_EQ(dfu_hash(number, 2, h), 0);
	c.number = get_le32(h) % 1000000;
	CHECK_EQ(dfu_p256_agree(c.private, c.public, z), 0);
	CHECK_EQ(dfu_hkdf(z, t, "janus link 1 key", c.key), 0);
	client_ways();
	return 0;
}

static bool answer(bool allow)
{
	clear_air();
	return on_link((struct job){ .run = do_answer, .number = c.number, .yes = allow }) != 0;
}

/* RESUME with c.key: its result; the proof is checked and the sending keys are made */
static int resume(void)
{
	uint8_t body[1 + 8 + 16], h[DFU_SHA256_LEN];
	struct message m;

	any_bytes("client", c.count++, c.na, sizeof(c.na));
	CHECK_EQ(client_hmac(c.key, "id", h), 0);
	body[0] = 1;
	memcpy(&body[1], h, 8);
	memcpy(&body[9], c.na, sizeof(c.na));
	tell(false, DFU_MSG_RESUME, body, sizeof(body));
	m = next_message();
	CHECK_EQ(m.category, DFU_CATE);
	CHECK_EQ(m.id, DFU_MSG_RESUME_REPLY);
	CHECK(frames_read == frames);
	if (m.len != 52)
		return m.len == 4 ? get_le16(m.body) : -1;
	CHECK_EQ(get_le16(m.body), 0);
	memcpy(c.nb, &m.body[4], sizeof(c.nb));
	CHECK_EQ(client_hmac(c.key, "proof", h), 0);
	CHECK(memcmp(h, &m.body[20], sizeof(h)) == 0);
	client_ways();
	return 0;
}

static void gone(void)
{
	(void)on_link((struct job){ .run = do_gone });
}

static int64_t poll(void)
{
	return on_link((struct job){ .run = do_poll });
}

static void pass(int64_t ms)
{
	t_now += ms;
	(void)poll();
}

static bool restore(const uint8_t record[DFU_SESSION_RECORD], bool *own)
{
	int64_t r = on_link((struct job){ .run = do_restore, .buf = record });

	if (own != NULL)
		*own = r & 2;
	return r & 1;
}

static bool save(uint8_t record[DFU_SESSION_RECORD], bool own)
{
	return on_link((struct job){ .run = do_save, .out = record, .yes = own }) != 0;
}

/* A watch that has just started, and a client that has just connected */
static void start(void)
{
	dfu_rx_stop();
	CHECK_EQ(dfu_session_set(NULL), 0);
	memset(&seen, 0, sizeof(seen));
	memset(&rnd.list, 0, sizeof(rnd.list));
	rnd.at = 0;
	t_place = 0;
	t_ask_ret = 0;
	t_moves = t_no_random = false;
	dfu_way_end(&c.to_watch);
	dfu_way_end(&c.to_client);
	CHECK_EQ(dfu_session_set(&ops), 0);
	CHECK_EQ(dfu_set_device_info(&device), 0);
	dfu_control_set(&control);
	dfu_remote_set(&remote);
	dfu_log_set(&logs);
	dfu_shell_set(&shell);
	CHECK_EQ(dfu_backup_offer(&backup), 0);
	clear_air();
	CHECK_EQ(dfu_rx_start(&air, &sink), 0);
	touched = 0;
}

/* The same, and the client allowed */
static void start_trusted(void)
{
	start();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	CHECK_EQ(nonce(), 0);
	CHECK(answer(true));
	CHECK_EQ(result(DFU_CATE_SEALED, DFU_MSG_SESSION), 0);
	CHECK(dfu_session_trusted());
}

/* A sealed REBOOT is taken: this connection is trusted, by the keys the client has */
static bool works(void)
{
	static const uint8_t into = 1;
	int before = touched;

	tell(true, DFU_MSG_REBOOT, &into, 1);
	return result(DFU_CATE_SEALED, DFU_MSG_REBOOT_RSP) == 0 && touched == before + 1;
}

/* ---------------------------------------------------------------- the shared vectors */

static bool equals(struct vector_bytes a, const void *b, size_t len)
{
	return a.n == len && memcmp(a.p, b, len) == 0;
}

/* The receiver's calls of the gate, seen, and answered for: the linker's --wrap, CMakeLists.txt */
static struct {
	bool on;
	uint8_t category;
	uint8_t bytes[64];
	size_t len;
	int n;
	const struct vector_bytes *sealed;
} spy;

bool __real_dfu_session_admits(bool sealed, uint16_t id, const uint8_t *body, size_t len);
bool __wrap_dfu_session_admits(bool sealed, uint16_t id, const uint8_t *body, size_t len);
int __real_dfu_session_open(const uint8_t *in, size_t len, uint8_t *out);
int __wrap_dfu_session_open(const uint8_t *in, size_t len, uint8_t *out);
int __real_dfu_session_seal(const uint8_t *in, size_t len, uint8_t *out);
int __wrap_dfu_session_seal(const uint8_t *in, size_t len, uint8_t *out);

static void spied(uint8_t category, const uint8_t *m, size_t len)
{
	spy.n++;
	spy.category = category;
	spy.len = len;
	memcpy(spy.bytes, m, len < sizeof(spy.bytes) ? len : sizeof(spy.bytes));
}

bool __wrap_dfu_session_admits(bool sealed, uint16_t id, const uint8_t *body, size_t len)
{
	if (!spy.on)
		return __real_dfu_session_admits(sealed, id, body, len);
	/* The head is right before the body */
	spied(DFU_CATE, body - DFU_MSG_HDR, len + DFU_MSG_HDR);
	return false;
}

int __wrap_dfu_session_open(const uint8_t *in, size_t len, uint8_t *out)
{
	if (!spy.on)
		return __real_dfu_session_open(in, len, out);
	spied(DFU_CATE_SEALED, in, len);
	return -1;
}

int __wrap_dfu_session_seal(const uint8_t *in, size_t len, uint8_t *out)
{
	if (spy.sealed == NULL)
		return __real_dfu_session_seal(in, len, out);
	memcpy(out, spy.sealed->p, spy.sealed->n);
	return (int)spy.sealed->n;
}

static void vector_keys(const struct vector_pair *v)
{
	uint8_t public[DFU_P256_PUBLIC_LEN], out[DFU_KEY_LEN];

	CHECK_EQ(dfu_p256_public(v->client_private.p, public), 0);
	CHECK(memcmp(public, &v->pair.p[2], sizeof(public)) == 0);
	CHECK_EQ(dfu_p256_public(v->watch_private.p, public), 0);
	CHECK(equals(v->watch_public, public, sizeof(public)));
	CHECK_EQ(dfu_p256_agree(v->client_private.p, v->watch_public.p, out), 0);
	CHECK(equals(v->secret, out, sizeof(out)));
	CHECK_EQ(dfu_p256_agree(v->watch_private.p, &v->pair.p[2], out), 0);
	CHECK(equals(v->secret, out, sizeof(out)));
	CHECK_EQ(dfu_hkdf(v->secret.p, v->transcript.p, "janus link 1 key", out), 0);
	CHECK(equals(v->key, out, sizeof(out)));
}

/* A pairing of the vectors, up to the question */
static void vector_question(const struct vector_pair *v)
{
	const struct vector_bytes random[] = { v->watch_private, v->watch_nonce };
	struct message m;

	rnd.list = (struct vector_list){ random, 2 };
	rnd.at = 0;
	tell(false, DFU_MSG_PAIR, v->pair.p, v->pair.n);
	m = next_message();
	CHECK_EQ(m.id, DFU_MSG_PAIR_REPLY);
	CHECK_EQ(m.len, 103);
	CHECK(m.len == 103 && equals(v->watch_public, &m.body[6], 65));
	CHECK(m.len == 103 && equals(v->commitment, &m.body[71], 32));
	tell(false, DFU_MSG_PAIR_NONCE, v->client_nonce.p, v->client_nonce.n);
	m = next_message();
	CHECK_EQ(m.id, DFU_MSG_PAIR_NUMBER);
	CHECK(m.len == 20 && equals(v->watch_nonce, &m.body[4], 16));
	CHECK_EQ(seen.number, v->number);
	CHECK_EQ(seen.who, v->pair.p[1]);
	rnd.list.n = 0;
	c.number = v->number;
	CHECK_EQ(dfu_way_begin(&c.to_watch, v->to_watch.p, true), 0);
	CHECK_EQ(dfu_way_begin(&c.to_client, v->to_client.p, false), 0);
}

static void test_vector_pairs(void)
{
	for (size_t i = 0; i < vector_pair_count; i++) {
		const struct vector_pair *v = &vector_pair[i];
		uint8_t body[25] = { 1 }, record[DFU_SESSION_RECORD];
		int before = test_failures;
		struct message m;

		vector_keys(v);
		start();
		vector_question(v);
		CHECK(answer(true));
		CHECK_EQ(result(DFU_CATE_SEALED, DFU_MSG_SESSION), 0);
		CHECK(works());
		CHECK(save(record, false));
		CHECK(equals(v->key, &record[4], DFU_KEY_LEN));

		gone();
		rnd.list = (struct vector_list){ &v->watch_nonce, 1 };
		rnd.at = 0;
		memcpy(&body[1], v->id.p, 8);
		memcpy(&body[9], v->client_nonce.p, 16);
		tell(false, DFU_MSG_RESUME, body, sizeof(body));
		m = next_message();
		CHECK_EQ(m.id, DFU_MSG_RESUME_REPLY);
		CHECK(m.len == 52 && equals(v->proof, &m.body[20], 32));
		rnd.list.n = 0;
		IN(v->name, before);
	}
}

/* A record of a restart, as link-session.md has it */
static void make_record(uint8_t r[DFU_SESSION_RECORD], const uint8_t *key, uint16_t left,
			uint8_t restarts, uint8_t flags)
{
	memset(r, 0, DFU_SESSION_RECORD);
	memcpy(r, "JLK1", 4);
	memcpy(&r[4], key, DFU_KEY_LEN);
	put_le16(&r[36], left);
	r[38] = restarts;
	r[39] = flags;
	put_le32(&r[44], dfu_crc32(0, r, 44));
}

static void test_vector_resumes(void)
{
	for (size_t i = 0; i < vector_resume_count; i++) {
		const struct vector_resume *v = &vector_resume[i];
		uint8_t body[25] = { 1 }, record[DFU_SESSION_RECORD];
		int before = test_failures;
		struct message m;

		start();
		make_record(record, v->key.p, 600, 1, 0);
		CHECK(restore(record, NULL));
		rnd.list = (struct vector_list){ &v->watch_nonce, 1 };
		memcpy(&body[1], v->id.p, 8);
		memcpy(&body[9], v->client_nonce.p, 16);
		tell(false, DFU_MSG_RESUME, body, sizeof(body));
		m = next_message();
		CHECK_EQ(m.id, DFU_MSG_RESUME_REPLY);
		CHECK(m.len == 52 && get_le16(m.body) == 0 &&
		      equals(v->watch_nonce, &m.body[4], 16) && equals(v->proof, &m.body[20], 32));
		CHECK(!dfu_session_trusted());
		CHECK_EQ(dfu_way_begin(&c.to_watch, v->to_watch.p, true), 0);
		CHECK_EQ(dfu_way_begin(&c.to_client, v->to_client.p, false), 0);
		CHECK(works());
		IN(v->name, before);
	}
}

static void test_vector_seals(void)
{
	static uint8_t out[DFU_MSG_MAX + DFU_SEAL];

	for (size_t i = 0; i < vector_seal_count; i++) {
		const struct vector_seal *v = &vector_seal[i];
		struct dfu_way w = { 0 };
		int before = test_failures;

		CHECK_EQ(dfu_way_begin(&w, v->key.p, true), 0);
		w.last = v->sequence - 1;
		CHECK_EQ(dfu_way_seal(&w, v->message.p, v->message.n, out), v->sealed.n);
		CHECK(equals(v->sealed, out, v->sealed.n));
		CHECK(w.last == v->sequence);
		dfu_way_end(&w);

		dfu_rx_stop();
		air.mtu = v->mtu;
		start();
		spy.sealed = &v->sealed;
		CHECK_EQ(dfu_send_sealed(get_le16(v->message.p), v->message.p + DFU_MSG_HDR,
					 v->message.n - DFU_MSG_HDR),
			 0);
		spy.sealed = NULL;
		CHECK_EQ(frames, v->frames.n);
		for (size_t f = 0; f < frames && f < v->frames.n; f++)
			CHECK(equals(v->frames.item[f], &wire[frame[f].off], frame[f].len));
		air.mtu = 244;
		IN(v->name, before);
	}
}

static void test_vector_receivers(void)
{
	static uint8_t out[DFU_MSG_MAX];

	for (size_t i = 0; i < vector_receive_count; i++) {
		const struct vector_receive *v = &vector_receive[i];
		struct dfu_way w = { 0 };
		int before = test_failures;

		CHECK_EQ(dfu_way_begin(&w, v->key.p, false), 0);
		for (size_t n = 0; n < v->sealed.n; n++) {
			const struct vector_bytes *taken = &v->taken.item[n];
			int len = dfu_way_open(&w, v->sealed.item[n].p, v->sealed.item[n].n, out);

			if (taken->p == NULL)
				CHECK_EQ(len, -EBADMSG);
			else
				CHECK(len >= 0 && equals(*taken, out, (size_t)len));
		}
		CHECK_EQ(w.failures >= DFU_WAY_FAILURES, v->ends);
		dfu_way_end(&w);
		IN(v->name, before);
	}
}

static void test_vector_frames(void)
{
	for (size_t i = 0; i < vector_frames_count; i++) {
		const struct vector_frames *v = &vector_frames[i];
		int before = test_failures;

		start();
		memset(&spy, 0, sizeof(spy));
		spy.on = true;
		for (size_t f = 0; f < v->frames.n; f++) {
			const struct vector_bytes *whole = &v->whole.item[f];
			int n = spy.n;

			write_frame(v->frames.item[f].p, v->frames.item[f].n);
			CHECK_EQ(spy.n - n, whole->p != NULL);
			if (whole->p == NULL || spy.n == n)
				continue;
			CHECK_EQ(spy.category, whole->p[0]);
			CHECK_EQ(spy.len, whole->n - 1);
			CHECK(memcmp(spy.bytes, &whole->p[1], whole->n - 1) == 0);
		}
		spy.on = false;
		IN(v->name, before);
	}
}

static void test_vector_connections(void)
{
	for (size_t i = 0; i < vector_connections_count; i++) {
		const struct vector_connection *v = &vector_connections[i];
		uint8_t record[DFU_SESSION_RECORD];
		int before = test_failures;

		dfu_rx_stop();
		air.mtu = v->mtu;
		start();
		if (v->key.p != NULL && i != vector_connections_count - 1) {
			make_record(record, v->key.p, 600, 1, 0);
			CHECK(restore(record, NULL));
		}
		rnd.list = v->watch_random;
		for (size_t n = 0; n < v->n_steps; n++) {
			const struct vector_step *s = &v->steps[n];

			switch (s->from) {
			case VECTOR_CLIENT:
				CHECK_EQ(frames_read, frames);
				clear_air();
				for (size_t f = 0; f < s->frames.n; f++)
					write_frame(s->frames.item[f].p, s->frames.item[f].n);
				break;
			case VECTOR_WATCH:
				for (size_t f = 0; f < s->frames.n; f++, frames_read++) {
					CHECK(frames_read < frames);
					if (frames_read < frames)
						CHECK(equals(s->frames.item[f],
							     &wire[frame[frames_read].off],
							     frame[frames_read].len));
				}
				break;
			case VECTOR_NOTHING:
				clear_air();
				pass(DFU_SESSION_ASK_MS);
				break;
			default:
				c.number = seen.number;
				CHECK(answer(s->from == VECTOR_ALLOWS));
				break;
			}
		}
		CHECK_EQ(frames_read, frames);
		CHECK_EQ(rnd.at, rnd.list.n);
		air.mtu = 244;
		IN(v->name, before);
	}
}

/* No key that is not a point of the curve gets as far as a question */
static void test_vector_bad_keys(void)
{
	for (size_t i = 0; i < vector_keys_refused_count; i++) {
		const struct vector_named *v = &vector_keys_refused[i];
		uint8_t body[2 + 80] = { 1, DFU_SESSION_PAGE };
		int before = test_failures;

		start();
		memcpy(&body[2], v->bytes.p, v->bytes.n);
		tell(false, DFU_MSG_PAIR, body, 2 + v->bytes.n);
		CHECK_EQ(frames, 1);
		CHECK_EQ(result(DFU_CATE, DFU_MSG_PAIR_REPLY), DFU_ERR_PARAMETER_INVALID);
		CHECK_EQ(nonce(), DFU_ERR_UNEXPECT_STATE);
		CHECK_EQ(seen.asks, 0);
		IN(v->name, before);
	}
}

/* ---------------------------------------------------------------- the gate */

/* The answer of a refused message, as link-session.md lists them; every other id gets none */
static const uint8_t refusals[][2] = {
	{ 6, 7 },	{ 8, 9 },	{ 10, 11 },	{ 12, 13 },
	{ 21, 22 },	{ 32, 33 },	{ 0x80, 0x81 }, { 0x82, 0x84 },
	{ 0x86, 0x87 }, { 0x8a, 0x8b }, { 0x8c, 0x8d }, { 0x8e, 0x8f },
	{ 0x90, 0x91 }, { 0x93, 0x94 }, { 0x95, 0x96 }, { 0x97, 0x98 },
};

static uint8_t refusal_of(uint16_t id)
{
	for (size_t i = 0; i < ARRAY(refusals); i++)
		if (refusals[i][0] == id)
			return refusals[i][1];
	return 0;
}

static bool of_session(uint16_t id)
{
	return id == DFU_MSG_DEVICE_INFO || id == DFU_MSG_PAIR || id == DFU_MSG_PAIR_NONCE ||
	       id == DFU_MSG_RESUME;
}

/* Bodies that make something of every message, were it let through */
static const uint8_t some_body[64] = { 1, 1 };

/*
 * Every id in the plain, with a body and without, at a client that is not trusted: the sixteen
 * with an answer get "not trusted" and all others nothing, and nothing behind the gate is reached
 */
static void refused(const char *when)
{
	int before = test_failures;

	touched = 0;
	for (uint32_t id = 0; id <= 0x1FF; id++) {
		/* Past the first 256, some whose low byte is that of a message */
		uint16_t is = (uint16_t)(id < 0x100 ? id : (id << 8 | (id & 0xFF)));
		uint8_t rsp = is < 0x100 ? refusal_of(is) : 0;

		if (of_session(is))
			continue;
		for (int with = 0; with < 2; with++) {
			tell(false, is, some_body, with ? sizeof(some_body) : 0);
			CHECK_EQ(frames, rsp != 0);
			if (rsp == 0)
				continue;
			CHECK_EQ(frame[0].len, 4 + 4 + (rsp == 13 ? 1 : 2));
			CHECK_EQ(result(DFU_CATE, rsp), DFU_ERR_NOT_TRUSTED);
		}
	}
	(void)on_link((struct job){ .run = do_push });
	CHECK_EQ(touched, 0);
	CHECK(!dfu_session_trusted());
	IN(when, before);
}

/* The same sealed, with a key the client has made up: nothing at all */
static void sealed_ignored(const char *when)
{
	static const uint8_t made_up[DFU_KEY_LEN] = { 1 };
	int before = test_failures;

	CHECK_EQ(dfu_way_begin(&c.to_watch, made_up, true), 0);
	touched = 0;
	for (uint16_t id = 0; id < 0x100; id++) {
		tell(true, id, some_body, sizeof(some_body));
		CHECK_EQ(frames, 0);
	}
	CHECK_EQ(touched, 0);
	CHECK(!dfu_session_trusted());
	IN(when, before);
}

static void test_gate(void)
{
	static struct dfu_link here;
	int answered = 0;

	/* What there is to guard: on a link of this computer's own the same messages do things */
	dfu_rx_stop();
	here = air;
	here.local = true;
	start();
	dfu_rx_stop();
	clear_air();
	CHECK_EQ(dfu_rx_start(&here, &sink), 0);
	touched = 0;
	for (uint16_t id = 0; id < 0x100; id++) {
		if (id == DFU_MSG_DEVICE_INFO)
			continue;
		tell(false, id, some_body, sizeof(some_body));
		if (frames != 0)
			answered++;
		/* None that has an answer is missing from the list of those refused */
		CHECK(frames == 0 || refusal_of(id) != 0);
	}
	CHECK(touched >= 8);
	CHECK(answered >= 10);
	printf("gate: %d ids answered and %d calls made without one\n", answered, touched);
	dfu_rx_stop();

	/* No session at all: closed, not open */
	CHECK_EQ(dfu_session_set(NULL), 0);
	CHECK_EQ(dfu_rx_start(&air, &sink), 0);
	refused("without a session");
	for (uint16_t id = DFU_MSG_PAIR; id <= DFU_MSG_RESUME_REPLY; id++) {
		tell(false, id, some_body, sizeof(some_body));
		CHECK_EQ(frames, 0);
	}

	start();
	refused("connected");
	sealed_ignored("connected");
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	refused("after PAIR");
	sealed_ignored("after PAIR");
	CHECK_EQ(nonce(), 0);
	refused("while the user is asked");
	sealed_ignored("while the user is asked");
	CHECK(answer(false));
	clear_air();
	for (uint16_t id = 0; id < 0x100; id++) {
		tell(false, id, some_body, sizeof(some_body));
		CHECK_EQ(frames, 0);
	}
	sealed_ignored("after the user has refused");

	start_trusted();
	/* In the plain nothing is taken any more, not even what anybody may ask */
	touched = 0;
	for (uint16_t id = 0; id < 0x100; id++) {
		tell(false, id, some_body, sizeof(some_body));
		CHECK_EQ(frames, 0);
	}
	CHECK_EQ(touched, 0);
	/* Nor the messages of the session, sealed */
	for (uint16_t id = DFU_MSG_PAIR; id <= DFU_MSG_RESUME_REPLY; id++) {
		tell(true, id, some_body, sizeof(some_body));
		CHECK_EQ(frames, 0);
	}
	CHECK(works());
	gone();
	refused("the next connection");
	CHECK_EQ(resume(), 0);
	refused("after RESUME, before a sealed message");
	CHECK(works());
	CHECK_EQ(seen.trusted, 2);
	CHECK_EQ(seen.lost, 1);
}

/* What the watch sends by itself: to the client that asked for it and to nobody after it */
static void test_unasked(void)
{
	uint8_t from[9] = { 1 };

	start_trusted();
	tell(true, DFU_MSG_LOG_SUBSCRIBE, from, sizeof(from));
	CHECK_EQ(result(DFU_CATE_SEALED, DFU_MSG_LOG_SUBSCRIBE_RSP), 0);
	tell(true, DFU_MSG_VIEW_GET, NULL, 0);
	CHECK_EQ(next_message().category, DFU_CATE_SEALED);
	clear_air();
	view_seq++;
	log_end += 100;
	(void)on_link((struct job){ .run = do_push });
	CHECK(frames >= 2);
	while (frames_read < frames)
		CHECK_EQ(next_message().category, DFU_CATE_SEALED);
	CHECK(dfu_rx_poll_needed());

	gone();
	clear_air();
	view_seq++;
	log_end += 100;
	(void)on_link((struct job){ .run = do_push });
	CHECK_EQ(frames, 0);
	CHECK_EQ(resume(), 0);
	clear_air();
	(void)on_link((struct job){ .run = do_push });
	CHECK_EQ(dfu_send(DFU_MSG_VIEW, some_body, sizeof(some_body)), -EPERM);
	CHECK_EQ(frames, 0);
	CHECK(!dfu_rx_poll_needed());
}

/* DEVICE_INFO: the flags, and who it was asked by counts anew once the client is trusted */
static void test_info(void)
{
	/* Its length before the name */
	static const char mine[] = "\012hk10promax", other[] = "\005other";
	struct message m;

	start();
	tell(false, DFU_MSG_DEVICE_INFO, other, sizeof(other) - 1);
	m = next_message();
	CHECK_EQ(m.category, DFU_CATE);
	CHECK(m.len > 348 && m.body[348] == DFU_INFO_SESSION);
	CHECK_STR(dfu_peer_model(), "other");
	t_moves = true;
	tell(false, DFU_MSG_DEVICE_INFO, other, sizeof(other) - 1);
	m = next_message();
	CHECK(m.len > 348 && m.body[348] == (DFU_INFO_SESSION | DFU_INFO_MOVES));
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	CHECK_EQ(nonce(), 0);
	CHECK(answer(true));
	CHECK_STR(dfu_peer_model(), "");
	tell(true, DFU_MSG_DEVICE_INFO, mine, sizeof(mine) - 1);
	m = next_message();
	CHECK_EQ(m.category, DFU_CATE_SEALED);
	CHECK_EQ(m.id, DFU_MSG_DEVICE_INFO_RSP);
	CHECK_STR(dfu_peer_model(), "hk10promax");
}

/* ---------------------------------------------------------------- one connection */

/* What a listener can do with what it has heard, and a client that seals wrong */
static void test_replay(void)
{
	static uint8_t first[256], second[256];
	size_t n_first, n_second;
	static const uint8_t reboot[] = { DFU_MSG_REBOOT, 0, 1, 0, 1 };

	start_trusted();
	first[0] = second[0] = DFU_CATE_SEALED;
	first[1] = second[1] = DFU_FRAG_WHOLE;
	n_first = (size_t)dfu_way_seal(&c.to_watch, reboot, sizeof(reboot), &first[4]);
	n_second = (size_t)dfu_way_seal(&c.to_watch, reboot, sizeof(reboot), &second[4]);
	put_le16(&first[2], (uint16_t)n_first);
	put_le16(&second[2], (uint16_t)n_second);
	touched = 0;
	/* In the other order: the second one counts, the first one no more, and neither twice */
	write_frame(second, 4 + n_second);
	CHECK_EQ(touched, 1);
	write_frame(first, 4 + n_first);
	write_frame(second, 4 + n_second);
	CHECK_EQ(touched, 1);
	CHECK(works());
	/* Nor on the next connection of the same client */
	gone();
	CHECK_EQ(resume(), 0);
	touched = 0;
	write_frame(first, 4 + n_first);
	write_frame(second, 4 + n_second);
	CHECK_EQ(touched, 0);
	CHECK(!dfu_session_trusted());
	CHECK(works());

	/* The watch's own message sent back to it */
	tell(true, DFU_MSG_DEVICE_INFO, NULL, 0);
	touched = 0;
	for (size_t f = 0, n = frames; f < n; f++) {
		static uint8_t copy[512];

		memcpy(copy, &wire[frame[f].off], frame[f].len);
		write_frame(copy, frame[f].len);
	}
	CHECK_EQ(touched, 0);
	CHECK(works());

	/* Eight that do not open end the connection, and nothing is taken until it is over */
	for (int i = 0; i < 8; i++) {
		CHECK(!dfu_session_done());
		write_frame(first, 4 + n_first);
	}
	CHECK(dfu_session_done());
	touched = 0;
	tell(true, DFU_MSG_REBOOT, some_body, 1);
	CHECK_EQ(touched, 0);
	CHECK_EQ(frames, 0);
	gone();
	CHECK(!dfu_session_done());
	CHECK_EQ(resume(), 0);
	CHECK(works());
}

/* Another PAIR or RESUME on the connection: another nonce each time, so other keys */
static void test_again(void)
{
	uint8_t nb[3][16], commitment[32], public[65];
	static uint8_t old[64];
	static const uint8_t reboot[] = { DFU_MSG_REBOOT, 0, 1, 0, 1 };
	struct dfu_way before = { 0 };
	uint8_t k[DFU_SHA256_LEN];

	start();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	memcpy(commitment, c.commitment, sizeof(commitment));
	memcpy(public, c.public, sizeof(public));
	pass(3 * S);
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	CHECK(memcmp(commitment, c.commitment, sizeof(commitment)) != 0);
	CHECK(memcmp(public, c.public, sizeof(public)) != 0);
	CHECK_EQ(nonce(), 0);
	CHECK(answer(true));
	gone();

	CHECK_EQ(resume(), 0);
	memcpy(nb[0], c.nb, 16);
	/* The first one's key and its message with the number 1, for the second */
	CHECK_EQ(client_hmac(c.key, "to watch", k), 0);
	CHECK_EQ(dfu_way_begin(&before, k, true), 0);
	CHECK_EQ(dfu_way_seal(&before, reboot, sizeof(reboot), &old[4]), sizeof(reboot) + DFU_SEAL);
	old[0] = DFU_CATE_SEALED;
	put_le16(&old[2], sizeof(reboot) + DFU_SEAL);
	dfu_way_end(&before);
	CHECK_EQ(resume(), 0);
	memcpy(nb[1], c.nb, 16);
	CHECK_EQ(resume(), 0);
	memcpy(nb[2], c.nb, 16);
	CHECK(memcmp(nb[0], nb[1], 16) != 0 && memcmp(nb[1], nb[2], 16) != 0 &&
	      memcmp(nb[0], nb[2], 16) != 0);
	touched = 0;
	write_frame(old, 4 + sizeof(reboot) + DFU_SEAL);
	CHECK_EQ(touched, 0);
	CHECK(!dfu_session_trusted());
	CHECK(works());
	/* PAIR after RESUME: the watch drops the keys, and still knows the client */
	gone();
	pass(3 * S);
	CHECK_EQ(resume(), 0);
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	touched = 0;
	tell(true, DFU_MSG_REBOOT, some_body, 1);
	CHECK_EQ(touched, 0);
	CHECK_EQ(resume(), 0);
	CHECK(works());
}

/* What is wrong with the messages themselves */
static void test_malformed(void)
{
	uint8_t body[2 + DFU_P256_PUBLIC_LEN];
	uint8_t twice[25] = { 2 };

	start();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	memcpy(body, c.pair, sizeof(body));
	pass(3 * S);
	body[0] = 2;
	tell(false, DFU_MSG_PAIR, body, sizeof(body));
	CHECK_EQ(result(DFU_CATE, DFU_MSG_PAIR_REPLY), DFU_ERR_PARAMETER_INVALID);
	body[0] = 0;
	tell(false, DFU_MSG_PAIR, body, sizeof(body));
	CHECK_EQ(result(DFU_CATE, DFU_MSG_PAIR_REPLY), DFU_ERR_PARAMETER_INVALID);
	tell(false, DFU_MSG_PAIR, NULL, 0);
	CHECK_EQ(result(DFU_CATE, DFU_MSG_PAIR_REPLY), DFU_ERR_PARAMETER_INVALID);
	tell(false, DFU_MSG_RESUME, twice, sizeof(twice));
	CHECK_EQ(result(DFU_CATE, DFU_MSG_RESUME_REPLY), DFU_ERR_PARAMETER_INVALID);
	tell(false, DFU_MSG_RESUME, c.pair, 24);
	CHECK_EQ(result(DFU_CATE, DFU_MSG_RESUME_REPLY), DFU_ERR_PARAMETER_INVALID);
	CHECK_EQ(nonce(), DFU_ERR_UNEXPECT_STATE);
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	tell(false, DFU_MSG_PAIR_NONCE, c.na, 15);
	CHECK_EQ(result(DFU_CATE, DFU_MSG_PAIR_NUMBER), DFU_ERR_PARAMETER_INVALID);
	CHECK_EQ(nonce(), DFU_ERR_UNEXPECT_STATE);
	CHECK_EQ(seen.asks, 0);

	/* Without random bytes there is no key, rather than a weak one */
	pass(3 * S);
	t_no_random = true;
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 3);
	t_no_random = false;
	pass(3 * S);
	CHECK_EQ(pair(9), 0);
	CHECK_EQ(nonce(), 0);
	CHECK_EQ(seen.who, 9);
	CHECK(answer(true));
	gone();
	t_no_random = true;
	CHECK_EQ(resume(), DFU_ERR_NOT_READY);
	t_no_random = false;
	CHECK_EQ(resume(), 0);
}

/* ---------------------------------------------------------------- the limits */

static void ask_again(uint8_t who)
{
	CHECK_EQ(pair(who), 0);
	CHECK_EQ(nonce(), 0);
	CHECK(dfu_session_asking());
}

/* One question: its number, its time, and that an answer is its own */
static void test_question(void)
{
	uint32_t number;

	start();
	ask_again(DFU_SESSION_APP);
	CHECK_EQ(seen.number, c.number);
	CHECK_EQ(seen.who, DFU_SESSION_APP);
	CHECK_EQ(seen.asks, 1);
	number = c.number;
	c.number = (number + 1) % 1000000;
	CHECK(!answer(true));
	CHECK(!dfu_session_trusted());
	c.number = number;
	/* What else the client sends does not end it, and does not ask again */
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 32);
	tell(false, DFU_MSG_PAIR_NONCE, c.na, 16);
	CHECK_EQ(result(DFU_CATE, DFU_MSG_PAIR_NUMBER), DFU_ERR_UNEXPECT_STATE);
	CHECK_EQ(resume(), DFU_ERR_NOT_READY);
	tell(false, DFU_MSG_DEVICE_INFO, NULL, 0);
	CHECK_EQ(next_message().id, DFU_MSG_DEVICE_INFO_RSP);
	CHECK_EQ(poll(), t_now + 29 * S);
	pass(29 * S - 1);
	CHECK(dfu_session_asking());
	CHECK_EQ(seen.over, 0);
	CHECK(answer(true));
	CHECK_EQ(seen.over, 1);
	CHECK_EQ(seen.allowed, 1);
	CHECK_EQ(seen.trusted, 1);
	CHECK_EQ(result(DFU_CATE_SEALED, DFU_MSG_SESSION), 0);
	CHECK(!answer(true));
	CHECK(!answer(false));
	CHECK(works());

	/* Nobody answers; the answer that comes then is none, even before anybody has looked */
	start();
	ask_again(DFU_SESSION_PAGE);
	t_now += 29 * S;
	CHECK(!answer(true));
	clear_air();
	pass(0);
	CHECK_EQ(result(DFU_CATE_SEALED, DFU_MSG_SESSION), DFU_ERR_NOBODY);
	CHECK_EQ(seen.over, 1);
	CHECK_EQ(seen.allowed, 0);
	CHECK(!dfu_session_trusted());
	CHECK(!dfu_session_done());
	CHECK_EQ(poll(), t_now + 2 * S);
	pass(2 * S - 1);
	CHECK(!dfu_session_done());
	pass(1);
	CHECK(dfu_session_done());
	gone();
	CHECK(!dfu_session_done());
	CHECK_EQ(seen.over, 1);

	/* Refused: the key of the question is none */
	pass(10 * S);
	ask_again(DFU_SESSION_PAGE);
	CHECK(answer(false));
	CHECK_EQ(result(DFU_CATE_SEALED, DFU_MSG_SESSION), DFU_ERR_USER_REJECT);
	gone();
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);

	/* The watch cannot ask now */
	start();
	t_place = 17;
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 17);
	t_place = 0;
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	t_ask_ret = -EBUSY;
	CHECK_EQ(nonce(), DFU_ERR_NOT_READY);
	CHECK_EQ(seen.asks, 0);
	CHECK_EQ(seen.over, 0);
	t_ask_ret = 0;
	CHECK_EQ(nonce(), DFU_ERR_UNEXPECT_STATE);
}

/* A question that is not allowed, in each of the three ways */
static void not_allowed(int how)
{
	ask_again(DFU_SESSION_PAGE);
	if (how == 0)
		CHECK(answer(false));
	else if (how == 1)
		pass(29 * S);
	gone();
	CHECK_EQ(seen.over, seen.asks);
}

static void test_refusals(void)
{
	/* The rest between questions, and what the client is told of it */
	start();
	not_allowed(0);
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 3);
	pass(3 * S - 1);
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 1);
	pass(1);
	/* Going away counts as well, and three of them in a row are enough */
	not_allowed(2);
	pass(3 * S);
	not_allowed(1);
	CHECK_EQ(seen.asks, 3);
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 600);
	pass(600 * S - 1);
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(seen.asks, 3);
	pass(1);
	/* Then it begins anew; and one allowed in between, too */
	not_allowed(0);
	pass(3 * S);
	not_allowed(0);
	pass(3 * S);
	ask_again(DFU_SESSION_PAGE);
	CHECK(answer(true));
	gone();
	pass(3 * S);
	not_allowed(0);
	pass(3 * S);
	not_allowed(0);
	pass(3 * S);
	ask_again(DFU_SESSION_PAGE);

	/* PAIR alone, which costs the watch time: no sooner than 3 s after the last */
	start();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 3);
	gone();
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	pass(3 * S);
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
}

static void test_steps(void)
{
	/* 10 s for PAIR_NONCE */
	start();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	CHECK(dfu_rx_busy());
	CHECK_EQ(poll(), t_now + 10 * S);
	pass(10 * S - 1);
	CHECK_EQ(nonce(), 0);
	start();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	pass(10 * S);
	CHECK_EQ(nonce(), DFU_ERR_UNEXPECT_STATE);
	CHECK_EQ(seen.asks, 0);
	CHECK(!dfu_rx_busy());
	CHECK(poll() == INT64_MAX);

	/* And for the first sealed message */
	start_trusted();
	CHECK(!dfu_rx_busy());
	gone();
	CHECK_EQ(resume(), 0);
	pass(10 * S - 1);
	CHECK(works());
	gone();
	CHECK_EQ(resume(), 0);
	pass(10 * S);
	touched = 0;
	tell(true, DFU_MSG_REBOOT, some_body, 1);
	CHECK_EQ(touched, 0);
	CHECK(!dfu_session_trusted());
	CHECK_EQ(resume(), 0);
	CHECK(works());
}

/* How long the key is good: 10 min from the end of a connection, not while there is one */
static void test_keep(void)
{
	start_trusted();
	pass(3600 * S);
	CHECK(works());
	gone();
	pass(600 * S - 1);
	CHECK_EQ(resume(), 0);
	/* Not trusted yet: the time goes on */
	pass(1);
	gone();
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);

	start_trusted();
	gone();
	pass(599 * S);
	CHECK_EQ(resume(), 0);
	CHECK(works());
	gone();
	pass(599 * S);
	CHECK_EQ(resume(), 0);
	CHECK(works());

	/* A client that comes and goes without trust gives it no more time */
	gone();
	pass(300 * S);
	CHECK_EQ(resume(), 0);
	gone();
	CHECK_EQ(poll(), t_now + 300 * S);
	pass(300 * S);
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
}

/* Another client that is allowed takes the place of the first */
static void test_two(void)
{
	uint8_t first[DFU_KEY_LEN], key[DFU_KEY_LEN];

	start_trusted();
	memcpy(first, c.key, sizeof(first));
	gone();
	pass(3 * S);
	not_allowed(0);
	memcpy(c.key, first, sizeof(first));
	CHECK_EQ(resume(), 0);
	CHECK(works());
	gone();
	pass(3 * S);
	ask_again(DFU_SESSION_PAGE);
	CHECK(answer(true));
	gone();
	CHECK_EQ(resume(), 0);
	CHECK(works());
	gone();
	memcpy(c.key, first, sizeof(first));
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);

	/* A key made for a client on a link of its own */
	start();
	CHECK_EQ(on_link((struct job){ .run = do_new_key, .out = key }), 0);
	memcpy(c.key, key, sizeof(key));
	pass(600 * S - 1);
	CHECK_EQ(resume(), 0);
	CHECK(works());
	gone();
	(void)on_link((struct job){ .run = do_forget });
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
	t_no_random = true;
	CHECK_EQ(on_link((struct job){ .run = do_new_key, .out = key }), -EIO);
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
	dfu_rx_stop();
	CHECK_EQ(dfu_session_set(NULL), 0);
	CHECK_EQ(on_link((struct job){ .run = do_new_key, .out = key }), -EPERM);
}

/* ---------------------------------------------------------------- over a restart */

/* The watch restarts: what the program leaves is all that is there after */
static bool reboot(uint8_t record[DFU_SESSION_RECORD])
{
	uint8_t key[DFU_KEY_LEN];
	bool left;

	memcpy(key, c.key, sizeof(key));
	(void)save(record, false);
	start();
	left = restore(record, NULL);
	memcpy(c.key, key, sizeof(key));
	return left;
}

static bool all_zeros(const uint8_t *p, size_t len)
{
	while (len--)
		if (*p++ != 0)
			return false;
	return true;
}

static void test_restarts(void)
{
	static const uint8_t key[DFU_KEY_LEN] = { 7, 7, 7 };
	uint8_t r[DFU_SESSION_RECORD], expect[DFU_SESSION_RECORD];
	bool own = true;

	/* The bytes, with both flags */
	start_trusted();
	CHECK(save(r, true));
	make_record(expect, c.key, 600, 1, 1);
	CHECK(memcmp(r, expect, sizeof(r)) == 0);
	CHECK(save(r, false));
	make_record(expect, c.key, 600, 1, 0);
	CHECK(memcmp(r, expect, sizeof(r)) == 0);
	gone();
	pass(100 * S + 500);
	CHECK(save(r, true));
	CHECK_EQ(get_le16(&r[36]), 499);
	start();
	CHECK(restore(r, &own));
	CHECK(own);

	/* Four restarts without the client, not five; the time goes on over them */
	start_trusted();
	gone();
	for (int i = 1; i <= 4; i++) {
		pass(10 * S);
		CHECK(reboot(r));
		CHECK_EQ(r[38], i);
		CHECK_EQ(get_le16(&r[36]), 600 - 10 * i);
	}
	CHECK_EQ(resume(), 0);
	gone();
	CHECK(!reboot(r));
	CHECK(all_zeros(r, sizeof(r)));
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
	/* With the client in between they are counted anew */
	start_trusted();
	gone();
	for (int i = 0; i < 9; i++) {
		CHECK(reboot(r));
		if (i % 3 == 0) {
			CHECK_EQ(resume(), 0);
			CHECK(works());
			gone();
		}
	}
	CHECK_EQ(resume(), 0);

	/* For 2 minutes only that client: no question that somebody else could put in its place */
	start_trusted();
	CHECK(reboot(r));
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 120);
	pass(120 * S - 1);
	CHECK_EQ(pair(DFU_SESSION_PAGE), DFU_ERR_NOT_READY);
	CHECK_EQ(c.wait, 1);
	CHECK_EQ(resume(), 0);
	pass(1);
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
	/* Back sooner, it is over sooner */
	start_trusted();
	CHECK(reboot(r));
	CHECK_EQ(resume(), 0);
	CHECK(works());
	gone();
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);

	/* No key, too old, or one that is not what was left */
	start();
	CHECK(!save(r, true));
	CHECK(all_zeros(r, sizeof(r)));
	start_trusted();
	gone();
	pass(599 * S + 1);
	CHECK(!save(r, false));
	CHECK(all_zeros(r, sizeof(r)));
	start();
	CHECK(!restore(r, &own));
	CHECK(!own);
	for (size_t i = 0; i < sizeof(r) * 8; i++) {
		make_record(r, key, 600, 1, 0);
		r[i / 8] ^= (uint8_t)(1U << (i % 8));
		CHECK(!restore(r, NULL));
	}
	make_record(r, key, 601, 1, 0);
	CHECK(!restore(r, NULL));
	make_record(r, key, 0, 1, 0);
	CHECK(!restore(r, NULL));
	make_record(r, key, 600, 5, 0);
	CHECK(!restore(r, NULL));
	make_record(r, key, 600, 0, 0);
	CHECK(!restore(r, NULL));
	memcpy(c.key, key, sizeof(key));
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
	CHECK_EQ(pair(DFU_SESSION_PAGE), 0);
}

/* ---------------------------------------------------------------- the secrets */

/* A secret to look for, inverted, so that the search does not find itself */
struct secret {
	const char *name;
	uint8_t inverted[DFU_KEY_LEN];
};

static size_t count_in(const uint8_t *p, size_t len, const uint8_t inverted[DFU_KEY_LEN])
{
	size_t found = 0, i;

	for (; len >= DFU_KEY_LEN; p++, len--) {
		if (*p != (uint8_t)~inverted[0])
			continue;
		for (i = 1; i < DFU_KEY_LEN && p[i] == (uint8_t)~inverted[i]; i++) {
		}
		found += i == DFU_KEY_LEN;
	}
	return found;
}

/* In all the RAM of the program: its variables, the stack of the watch's side, and the heap */
static size_t count(const struct secret *s)
{
	const uint8_t *from = (const uint8_t *)_image_ram_start;
	uintptr_t heap;
	size_t size;

	CHECK((uintptr_t)from <= (uintptr_t)link_stack && (uintptr_t)link_stack < (uintptr_t)_end);
	osal_heap_region(&heap, &size);
	return count_in(from, (size_t)((const uint8_t *)_end - from), s->inverted) +
	       count_in((const uint8_t *)heap, size, s->inverted);
}

enum {
	PRIVATE,
	Z,
	K,
	TO_WATCH,
	TO_CLIENT,
	SECRETS
};

static struct secret secrets[SECRETS] = {
	[PRIVATE] = { .name = "the watch's private key" },
	[Z] = { .name = "Z" },
	[K] = { .name = "K" },
	[TO_WATCH] = { .name = "the client's sending key" },
	[TO_CLIENT] = { .name = "the watch's sending key" },
};

/* Which of them are there, as bits, and that no other is */
static void expect_secrets(const char *when, unsigned int there)
{
	/* The client's own, on this side of the air */
	dfu_way_end(&c.to_watch);
	dfu_way_end(&c.to_client);
	dfu_wipe(c.key, sizeof(c.key));
	for (int i = 0; i < SECRETS; i++) {
		size_t n = count(&secrets[i]);

		if ((n != 0) == ((there >> i & 1) != 0))
			continue;
		printf("  FAIL %s: %s is there %u times\n", when, secrets[i].name, (unsigned int)n);
		test_failures++;
	}
}

static void vector_start(const struct vector_pair *v)
{
	start();
	vector_question(v);
}

static void test_wiped(void)
{
	const struct vector_pair *v = &vector_pair[0];
	const struct vector_bytes *of[] = {
		&v->watch_private, &v->secret, &v->key, &v->to_watch, &v->to_client,
	};
	const struct vector_bytes random[] = { v->watch_private, v->watch_nonce };
	const unsigned int all = 1U << K | 1U << TO_WATCH | 1U << TO_CLIENT;
	uint8_t r[DFU_SESSION_RECORD];

	for (int i = 0; i < SECRETS; i++)
		for (size_t b = 0; b < DFU_KEY_LEN; b++)
			secrets[i].inverted[b] = (uint8_t)~of[i]->p[b];

	start();
	expect_secrets("before", 0);
	rnd.list = (struct vector_list){ random, 2 };
	tell(false, DFU_MSG_PAIR, v->pair.p, v->pair.n);
	expect_secrets("after PAIR", 1U << Z);
	pass(10 * S);
	expect_secrets("without PAIR_NONCE", 0);

	vector_start(v);
	expect_secrets("while the user is asked", all);
	CHECK(answer(false));
	expect_secrets("refused", 0);

	vector_start(v);
	pass(29 * S);
	expect_secrets("nobody has answered", 0);

	vector_start(v);
	gone();
	expect_secrets("the client has gone away", 0);

	vector_start(v);
	dfu_rx_stop();
	expect_secrets("the link is stopped", 0);

	vector_start(v);
	CHECK(answer(true));
	expect_secrets("allowed", all);
	gone();
	expect_secrets("the connection has ended", 1U << K);
	pass(600 * S);
	expect_secrets("too old", 0);

	vector_start(v);
	CHECK(answer(true));
	(void)on_link((struct job){ .run = do_forget });
	expect_secrets("forgotten", 1U << TO_WATCH | 1U << TO_CLIENT);
	gone();
	expect_secrets("forgotten, and the connection has ended", 0);

	vector_start(v);
	CHECK(answer(true));
	gone();
	pass(3 * S);
	ask_again(DFU_SESSION_PAGE);
	expect_secrets("while another client asks", 1U << K);
	c.number = seen.number;
	CHECK(answer(true));
	expect_secrets("replaced by another client", 0);

	start();
	make_record(r, v->key.p, 600, 1, 0);
	CHECK(restore(r, NULL));
	dfu_wipe(r, sizeof(r));
	memcpy(c.key, v->key.p, sizeof(c.key));
	expect_secrets("handed over", 1U << K);
	dfu_rx_stop();
	CHECK_EQ(dfu_session_set(NULL), 0);
	expect_secrets("no session any more", 0);
}

/* ---------------------------------------------------------------- the key for tests */

static void test_test_key(void)
{
	/* That of janus.dfu.test_key */
	for (size_t i = 0; i < DFU_KEY_LEN; i++)
		c.key[i] = (uint8_t)(0xA0 + i);
	start();
	if (sizeof(CONFIG_JANUS_LINK_TEST_KEY) == 1) {
		CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
		return;
	}
	CHECK_EQ(resume(), 0);
	CHECK(!dfu_session_trusted());
	CHECK(works());
	gone();
	pass(3600 * S);
	CHECK_EQ(resume(), 0);
	CHECK(works());
	c.key[31] ^= 1;
	gone();
	CHECK_EQ(resume(), DFU_ERR_NOT_TRUSTED);
	CHECK_EQ(seen.asks, 0);
}

void test_session(void)
{
	size_t unused = 0;

	k_thread_create(&link_thread, link_stack, K_THREAD_STACK_SIZEOF(link_stack), link_run, NULL,
			NULL, NULL, K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	test_vector_pairs();
	test_vector_resumes();
	test_vector_seals();
	test_vector_receivers();
	test_vector_frames();
	test_vector_connections();
	test_vector_bad_keys();
	test_gate();
	test_unasked();
	test_info();
	test_replay();
	test_again();
	test_malformed();
	test_question();
	test_refusals();
	test_steps();
	test_keep();
	test_two();
	test_restarts();
	test_wiped();
	test_test_key();

	/* The client's own stays, for the link's own calls and Bluetooth's under them */
	CHECK_EQ(k_thread_stack_space_get(&link_thread, &unused), 0);
	printf("session: %u bytes of stack used at most\n", (unsigned int)(LINK_STACK - unused));
	CHECK(LINK_STACK - unused <= LINK_STACK * 3 / 4);

	/* As before for the tests that come after */
	dfu_rx_stop();
	CHECK_EQ(dfu_session_set(NULL), 0);
	CHECK_EQ(dfu_set_device_info(NULL), 0);
	dfu_control_set(NULL);
	dfu_remote_set(NULL);
	dfu_log_set(NULL);
	dfu_shell_set(NULL);
	dfu_backup_decline();
}
