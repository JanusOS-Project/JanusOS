// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Who may use the link: the client's session, our own messages on the DFU link
 * (docs/architecture/link-session.md has every byte, dfu/session.h what is asked of the program).
 *
 *   PAIR             (version, who, A)          -> PAIR_REPLY (B, commitment)
 *   PAIR_NONCE       (Na)                       -> PAIR_NUMBER (Nb), then SESSION once answered
 *   RESUME           (version, id, Na)          -> RESUME_REPLY (Nb, proof)
 *
 * The gate is dfu_session_admits(), which every message passes before anything else sees it, and
 * dfu_session_open(), which alone turns a sealed message into one. What a client sends without
 * trust is limited in number and in time, for each pairing costs two multiplications on the curve
 * and a question the watch's user has to look at.
 *
 * A secret is wiped when it ends: the exchange's as it leads to a key or to nothing, the sending
 * keys with their connection, the client's key as it is replaced, refused, forgotten or too old.
 */
#include "crypto.h"
#include "dfu/session.h"
#include "dfu_internal.h"
#include "seal.h"

#include <errno.h>
#include <string.h>

#define VERSION	  1
#define NONCE_LEN 16
#define ID_LEN	  8
/* PAIR's body, which the commitment and the transcript take in whole */
#define PAIR_LEN   (2 + DFU_P256_PUBLIC_LEN)
#define RESUME_LEN (1 + ID_LEN + NONCE_LEN)

/* The next step of an exchange */
#define STEP_MS 10000
/* Between the end of a question, or a PAIR, and the next PAIR */
#define REST_MS 3000
/* Questions not allowed one after the other, and how long there is none then */
#define REFUSALS   3
#define SILENCE_MS (10 * 60 * 1000)
/* A client that was refused has this long to end the connection itself */
#define LEAVE_MS 2000
/* A key handed over by the program before: only its client may come */
#define FIRST_MS (2 * 60 * 1000)

#define KEEP_MS (DFU_SESSION_KEEP_S * 1000)

_Static_assert(DFU_SESSION_KEY == DFU_KEY_LEN, "one length of a key");

enum state {
	/* No trust, and nothing under way */
	OPEN,
	/* PAIR answered, PAIR_NONCE next */
	PAIRED,
	/* The user is asked */
	ASKING,
	/* RESUME answered, the first sealed message next */
	RESUMING,
	/* Not allowed: the connection is about to end */
	REFUSED,
	TRUSTED,
};

static struct {
	const struct dfu_session_ops *ops;

	/* The key of the client that was allowed; until INT64_MAX while it is connected */
	struct {
		bool have;
		uint8_t restarts;
		int64_t until;
		uint8_t key[DFU_KEY_LEN];
	} kept;
	/* Only RESUME until then */
	int64_t first;
	/* Questions not allowed, one after the other, and when the next PAIR may come */
	unsigned int refusals;
	int64_t next;

	/* The connection. local: the link says that its other end is on this computer */
	bool local;
	enum state state;
	int64_t until;
	bool done;
	struct dfu_way in, out;

	/* The exchange under way */
	struct {
		uint8_t pair[PAIR_LEN];
		uint8_t public[DFU_P256_PUBLIC_LEN];
		uint8_t secret[DFU_KEY_LEN];
		uint8_t nonce[NONCE_LEN];
		uint8_t key[DFU_KEY_LEN];
		uint32_t number;
	} x;
} s;

static int64_t now(void)
{
	return s.ops->now(s.ops->user);
}

/* Seconds until then, rounded up, 0 if it is past; to fit a message's field */
static uint32_t seconds(int64_t then)
{
	int64_t ms = then - now();

	return ms <= 0 ? 0 : ms > UINT16_MAX * 1000LL ? UINT16_MAX : (uint32_t)((ms + 999) / 1000);
}

/* Whether they are the same, in a time that does not tell where they differ */
static bool same(const uint8_t *a, const uint8_t *b, size_t len)
{
	uint8_t differ = 0;

	while (len--)
		differ |= *a++ ^ *b++;
	return differ == 0;
}

/* HMAC of a label and, if there are any, two nonces under a client's key */
static int derive(const uint8_t key[DFU_KEY_LEN], const char *label, const uint8_t *client,
		  const uint8_t *watch, uint8_t out[DFU_SHA256_LEN])
{
	const struct dfu_piece p[] = {
		{ label, strlen(label) },
		{ client, NONCE_LEN },
		{ watch, NONCE_LEN },
	};

	return dfu_hmac(key, p, client == NULL ? 1 : 3, out);
}

/* What there is of an exchange or of trust is over, and its secrets with it */
static void clear(void)
{
	dfu_way_end(&s.in);
	dfu_way_end(&s.out);
	dfu_wipe(&s.x, sizeof(s.x));
	s.state = OPEN;
	s.until = INT64_MAX;
}

/* This connection's two keys, from the client's. 0, or <0 */
static int begin_ways(const uint8_t key[DFU_KEY_LEN], const uint8_t *client, const uint8_t *watch)
{
	uint8_t k[DFU_SHA256_LEN];
	int rc;

	rc = derive(key, "to watch", client, watch, k);
	if (rc == 0)
		rc = dfu_way_begin(&s.in, k, false);
	if (rc == 0)
		rc = derive(key, "to client", client, watch, k);
	if (rc == 0)
		rc = dfu_way_begin(&s.out, k, true);
	dfu_wipe(k, sizeof(k));
	return rc;
}

static void forget(void)
{
	dfu_wipe(&s.kept, sizeof(s.kept));
	s.first = 0;
}

/* The exchange's key is the client's now, and the connection its own */
static void trust(void)
{
	memcpy(s.kept.key, s.x.key, sizeof(s.kept.key));
	s.kept.have = true;
	s.kept.restarts = 0;
	s.kept.until = INT64_MAX;
	s.first = 0;
	dfu_wipe(&s.x, sizeof(s.x));
	s.state = TRUSTED;
	s.until = INT64_MAX;
	/* What was said in the plain may have been anybody's */
	dfu_info_reset();
	s.ops->trusted(true, s.ops->user);
}

/* The question is over; the client is told if it is still there */
static void settle(uint16_t result, bool there)
{
	bool allowed = result == DFU_ERR_NONE;
	uint8_t r[4];

	s.next = now() + REST_MS;
	if (allowed) {
		s.refusals = 0;
	} else if (++s.refusals >= REFUSALS) {
		s.refusals = 0;
		s.next = now() + SILENCE_MS;
	}
	s.ops->over(allowed, s.ops->user);
	if (allowed)
		trust();
	put_le16(&r[0], result);
	put_le16(&r[2], allowed ? DFU_SESSION_KEEP_S : 0);
	if (there)
		dfu_send_sealed(DFU_MSG_SESSION, r, sizeof(r));
	if (allowed)
		return;
	clear();
	s.state = REFUSED;
	s.until = now() + LEAVE_MS;
}

/* ---- the messages */

static void refuse_pair(uint16_t result, uint32_t wait)
{
	uint8_t r[6] = { 0 };

	put_le16(&r[0], result);
	r[2] = VERSION;
	put_le16(&r[4], (uint16_t)(wait < UINT16_MAX ? wait : UINT16_MAX));
	dfu_send_plain(DFU_MSG_PAIR_REPLY, r, sizeof(r));
}

/* The seconds until a PAIR can be taken, 0 now */
static uint32_t wait_for_pair(void)
{
	uint32_t ours = seconds(s.next > s.first ? s.next : s.first);
	uint32_t place = s.ops->wait(s.ops->user);

	return ours > place ? ours : place;
}

/* Keys for one exchange, our own and the secret shared with the client's. 0, or as crypto.h */
static int agree(void)
{
	uint8_t private[DFU_KEY_LEN];
	int rc = -EINVAL;

	/* Random bytes are nearly always a private key */
	for (int i = 0; rc == -EINVAL && i < 4; i++) {
		rc = s.ops->random(private, sizeof(private), s.ops->user) == 0 ?
			     dfu_p256_public(private, s.x.public) :
			     -EIO;
	}
	if (rc == -EINVAL)
		rc = -EIO;
	if (rc == 0)
		rc = dfu_p256_agree(private, &s.x.pair[2], s.x.secret);
	dfu_wipe(private, sizeof(private));
	return rc;
}

static void on_pair(const uint8_t *body, size_t len)
{
	uint8_t r[6 + DFU_P256_PUBLIC_LEN + DFU_SHA256_LEN] = { 0 };
	const struct dfu_piece committed[] = {
		{ "commit", 6 },
		{ s.x.pair, sizeof(s.x.pair) },
		{ s.x.public, sizeof(s.x.public) },
		{ s.x.nonce, sizeof(s.x.nonce) },
	};
	uint32_t wait;
	int rc;

	if (s.state == ASKING) {
		refuse_pair(DFU_ERR_NOT_READY, seconds(s.until + REST_MS));
		return;
	}
	clear();
	if (len < PAIR_LEN || body[0] != VERSION) {
		refuse_pair(DFU_ERR_PARAMETER_INVALID, 0);
		return;
	}
	wait = wait_for_pair();
	if (wait != 0) {
		refuse_pair(DFU_ERR_NOT_READY, wait);
		return;
	}
	s.next = now() + REST_MS;
	memcpy(s.x.pair, body, PAIR_LEN);
	rc = agree();
	if (rc == 0)
		rc = s.ops->random(s.x.nonce, sizeof(s.x.nonce), s.ops->user);
	if (rc == 0)
		rc = dfu_hash(committed, 4, &r[6 + DFU_P256_PUBLIC_LEN]);
	if (rc != 0) {
		clear();
		if (rc == -EINVAL)
			refuse_pair(DFU_ERR_PARAMETER_INVALID, 0);
		else
			refuse_pair(DFU_ERR_NOT_READY, REST_MS / 1000);
		return;
	}
	put_le16(&r[0], DFU_ERR_NONE);
	r[2] = VERSION;
	memcpy(&r[6], s.x.public, DFU_P256_PUBLIC_LEN);
	s.state = PAIRED;
	s.until = now() + STEP_MS;
	dfu_send_plain(DFU_MSG_PAIR_REPLY, r, sizeof(r));
}

/* The number both screens show, and the keys, from what was exchanged. 0, or <0 */
static int conclude(const uint8_t *client)
{
	const struct dfu_piece all[] = {
		{ "janus link 1", 12 },
		{ s.x.pair, sizeof(s.x.pair) },
		{ s.x.public, sizeof(s.x.public) },
		{ client, NONCE_LEN },
		{ s.x.nonce, sizeof(s.x.nonce) },
	};
	uint8_t transcript[DFU_SHA256_LEN], digits[DFU_SHA256_LEN];
	const struct dfu_piece number[] = {
		{ "number", 6 },
		{ transcript, sizeof(transcript) },
	};
	int rc = dfu_hash(all, 5, transcript);

	if (rc == 0)
		rc = dfu_hash(number, 2, digits);
	if (rc == 0)
		rc = dfu_hkdf(s.x.secret, transcript, "janus link 1 key", s.x.key);
	dfu_wipe(s.x.secret, sizeof(s.x.secret));
	if (rc == 0)
		rc = begin_ways(s.x.key, client, s.x.nonce);
	if (rc == 0)
		s.x.number = get_le32(digits) % 1000000;
	return rc;
}

static void on_pair_nonce(const uint8_t *body, size_t len)
{
	uint8_t r[4 + NONCE_LEN] = { 0 };
	uint16_t result = DFU_ERR_NONE;

	if (s.state != PAIRED)
		result = DFU_ERR_UNEXPECT_STATE;
	else if (len < NONCE_LEN)
		result = DFU_ERR_PARAMETER_INVALID;
	else if (conclude(body) != 0 || s.ops->ask(s.x.number, s.x.pair[1], s.ops->user) != 0)
		result = DFU_ERR_NOT_READY;
	put_le16(&r[0], result);
	if (result != DFU_ERR_NONE) {
		if (s.state == PAIRED)
			clear();
		dfu_send_plain(DFU_MSG_PAIR_NUMBER, r, 4);
		return;
	}
	s.state = ASKING;
	s.until = now() + DFU_SESSION_ASK_MS;
	put_le16(&r[2], DFU_SESSION_ASK_MS / 1000);
	memcpy(&r[4], s.x.nonce, NONCE_LEN);
	dfu_send_plain(DFU_MSG_PAIR_NUMBER, r, sizeof(r));
}

/* A build for tests: a key that is always good, CONFIG_JANUS_LINK_TEST_KEY's */
static bool test_key(uint8_t key[DFU_KEY_LEN])
{
#ifdef CONFIG_JANUS_LINK_TEST_KEY
	static const char hex[] = CONFIG_JANUS_LINK_TEST_KEY;

	/* dfu/CMakeLists.txt has looked at the digits */
	if (sizeof(hex) != 2 * DFU_KEY_LEN + 1)
		return false;
	for (size_t i = 0; i < 2 * DFU_KEY_LEN; i++) {
		uint8_t digit = hex[i] <= '9' ? hex[i] - '0' : (hex[i] | 0x20) - 'a' + 10;

		key[i / 2] = (uint8_t)(key[i / 2] << 4 | digit);
	}
	return true;
#else
	(void)key;
	return false;
#endif
}

/* The key of that id into the exchange. 0, or -ENOENT */
static int find_key(const uint8_t id[ID_LEN])
{
	uint8_t have[DFU_SHA256_LEN];

	if (s.kept.have && derive(s.kept.key, "id", NULL, NULL, have) == 0 &&
	    same(have, id, ID_LEN)) {
		memcpy(s.x.key, s.kept.key, sizeof(s.x.key));
		return 0;
	}
	if (test_key(s.x.key) && derive(s.x.key, "id", NULL, NULL, have) == 0 &&
	    same(have, id, ID_LEN))
		return 0;
	dfu_wipe(s.x.key, sizeof(s.x.key));
	return -ENOENT;
}

static void on_resume(const uint8_t *body, size_t len)
{
	uint8_t r[4 + NONCE_LEN + DFU_SHA256_LEN] = { 0 };
	const uint8_t *client = &body[1 + ID_LEN];
	uint16_t result = DFU_ERR_NONE;

	if (s.state != ASKING)
		clear();
	if (len < RESUME_LEN || body[0] != VERSION)
		result = DFU_ERR_PARAMETER_INVALID;
	else if (s.state == ASKING)
		result = DFU_ERR_NOT_READY;
	else if (find_key(&body[1]) != 0)
		result = DFU_ERR_NOT_TRUSTED;
	else if (s.ops->random(s.x.nonce, NONCE_LEN, s.ops->user) != 0 ||
		 derive(s.x.key, "proof", client, s.x.nonce, &r[4 + NONCE_LEN]) != 0 ||
		 begin_ways(s.x.key, client, s.x.nonce) != 0)
		result = DFU_ERR_NOT_READY;
	put_le16(&r[0], result);
	r[2] = VERSION;
	if (result != DFU_ERR_NONE) {
		if (s.state != ASKING)
			clear();
		dfu_send_plain(DFU_MSG_RESUME_REPLY, r, 4);
		return;
	}
	memcpy(&r[4], s.x.nonce, NONCE_LEN);
	s.state = RESUMING;
	s.until = now() + STEP_MS;
	dfu_send_plain(DFU_MSG_RESUME_REPLY, r, sizeof(r));
}

/* The answer a message would have had, 0 for one without */
static uint16_t answer_to(uint16_t id)
{
	switch (id) {
	case DFU_MSG_IMAGE_START:
	case DFU_MSG_IMAGE_END:
	case DFU_MSG_IMAGE_PACKET:
	case DFU_MSG_TRANSMISSION_END:
	case DFU_MSG_FILE_INIT:
	case DFU_MSG_INIT_EXT:
	case DFU_MSG_BACKUP_INFO:
	case DFU_MSG_BACKUP_END:
	case DFU_MSG_VIEW_GET:
	case DFU_MSG_ANSWER:
	case DFU_MSG_REBOOT:
	case DFU_MSG_LOG_SUBSCRIBE:
	case DFU_MSG_CRASH_GET:
	case DFU_MSG_SHELL_RUN:
	case DFU_MSG_RESOURCE:
		return id + 1;
	case DFU_MSG_BACKUP_READ:
		return DFU_MSG_BACKUP_READ_DONE;
	default:
		return 0;
	}
}

static void refuse(uint16_t id)
{
	uint8_t r[2];

	id = answer_to(id);
	put_le16(r, DFU_ERR_NOT_TRUSTED);
	/* END_IND's result has one byte */
	if (id != 0)
		dfu_send_plain(id, r, id == DFU_MSG_END_IND ? 1 : 2);
}

/* ---- the gate */

bool dfu_session_admits(bool sealed, uint16_t id, const uint8_t *body, size_t len)
{
	if (s.local)
		return !sealed;
	if (s.done || s.state == REFUSED)
		return false;
	if (s.state == TRUSTED)
		return sealed && (id < DFU_MSG_PAIR || id > DFU_MSG_RESUME_REPLY);
	if (sealed)
		return false;
	if (id == DFU_MSG_DEVICE_INFO)
		return true;
	if (s.ops != NULL && id == DFU_MSG_PAIR)
		on_pair(body, len);
	else if (s.ops != NULL && id == DFU_MSG_PAIR_NONCE)
		on_pair_nonce(body, len);
	else if (s.ops != NULL && id == DFU_MSG_RESUME)
		on_resume(body, len);
	else
		refuse(id);
	return false;
}

int dfu_session_open(const uint8_t *in, size_t len, uint8_t *out)
{
	int n;

	if (s.done || (s.state != TRUSTED && s.state != RESUMING))
		return -1;
	n = dfu_way_open(&s.in, in, len, out);
	if (n < 0) {
		s.done = s.in.failures >= DFU_WAY_FAILURES;
		return -1;
	}
	if (s.state == RESUMING)
		trust();
	return n;
}

int dfu_session_seal(const uint8_t *in, size_t len, uint8_t *out)
{
	return dfu_way_seal(&s.out, in, len, out);
}

void dfu_session_begin(bool local)
{
	clear();
	s.done = false;
	s.local = local;
}

void dfu_session_end(void)
{
	bool was = s.state == TRUSTED;

	/* Who goes away in the middle of a question could have it asked again and again */
	if (s.state == ASKING)
		settle(DFU_ERR_NOBODY, false);
	clear();
	s.done = false;
	if (!was)
		return;
	if (s.kept.have)
		s.kept.until = now() + KEEP_MS;
	s.ops->trusted(false, s.ops->user);
}

bool dfu_session_local(void)
{
	return s.local;
}

bool dfu_session_busy(void)
{
	return s.state != OPEN && s.state != TRUSTED;
}

uint8_t dfu_session_flags(void)
{
	if (s.ops == NULL || s.local)
		return 0;
	return DFU_INFO_SESSION |
	       (s.ops->moves != NULL && s.ops->moves(s.ops->user) ? DFU_INFO_MOVES : 0);
}

/* ---- the program's calls */

int dfu_session_set(const struct dfu_session_ops *ops)
{
	if (ops != NULL && (ops->now == NULL || ops->random == NULL || ops->wait == NULL ||
			    ops->ask == NULL || ops->over == NULL || ops->trusted == NULL))
		return -EINVAL;
	clear();
	dfu_wipe(&s, sizeof(s));
	s.until = INT64_MAX;
	s.ops = ops;
	return 0;
}

bool dfu_session_answer(uint32_t number, bool allow)
{
	if (s.state != ASKING || number != s.x.number || now() >= s.until)
		return false;
	settle(allow ? DFU_ERR_NONE : DFU_ERR_USER_REJECT, true);
	return true;
}

int64_t dfu_session_poll(void)
{
	int64_t t;

	if (s.ops == NULL)
		return INT64_MAX;
	t = now();
	if (s.kept.have && t >= s.kept.until)
		forget();
	if (t >= s.until) {
		switch (s.state) {
		case PAIRED:
		case RESUMING:
			clear();
			break;
		case ASKING:
			settle(DFU_ERR_NOBODY, true);
			break;
		case REFUSED:
			s.done = true;
			s.until = INT64_MAX;
			break;
		default:
			break;
		}
	}
	return s.kept.have && s.kept.until < s.until ? s.kept.until : s.until;
}

bool dfu_session_done(void)
{
	return s.done;
}

bool dfu_session_trusted(void)
{
	return s.local || s.state == TRUSTED;
}

bool dfu_session_asking(void)
{
	return s.state == ASKING;
}

int dfu_session_new_key(uint8_t key[DFU_SESSION_KEY])
{
	if (s.ops == NULL)
		return -EPERM;
	if (s.ops->random(key, DFU_KEY_LEN, s.ops->user) != 0)
		return -EIO;
	memcpy(s.kept.key, key, sizeof(s.kept.key));
	s.kept.have = true;
	s.kept.restarts = 0;
	s.kept.until = s.state == TRUSTED ? INT64_MAX : now() + KEEP_MS;
	s.first = 0;
	return 0;
}

void dfu_session_forget(void)
{
	forget();
}

/* ---- over a restart: the record's bytes are in link-session.md */

#define REC_KEY	     4
#define REC_LEFT     36
#define REC_RESTARTS 38
#define REC_FLAGS    39
#define REC_CRC	     44
#define REC_OWN	     0x01

_Static_assert(REC_KEY + DFU_KEY_LEN == REC_LEFT && REC_CRC + 4 == DFU_SESSION_RECORD,
	       "the record's fields");

static const char s_magic[4] = { 'J', 'L', 'K', '1' };

bool dfu_session_save(uint8_t record[DFU_SESSION_RECORD], bool own)
{
	int64_t left;

	memset(record, 0, DFU_SESSION_RECORD);
	if (s.ops == NULL || !s.kept.have || s.kept.restarts >= DFU_SESSION_RESTARTS)
		return false;
	left = s.kept.until == INT64_MAX ? DFU_SESSION_KEEP_S : (s.kept.until - now()) / 1000;
	if (left <= 0)
		return false;
	memcpy(record, s_magic, sizeof(s_magic));
	memcpy(&record[REC_KEY], s.kept.key, DFU_KEY_LEN);
	put_le16(&record[REC_LEFT], (uint16_t)left);
	record[REC_RESTARTS] = s.kept.restarts + 1;
	record[REC_FLAGS] = own ? REC_OWN : 0;
	put_le32(&record[REC_CRC], dfu_crc32(0, record, REC_CRC));
	return true;
}

bool dfu_session_restore(const uint8_t record[DFU_SESSION_RECORD], bool *own)
{
	uint16_t left = get_le16(&record[REC_LEFT]);

	if (own != NULL)
		*own = false;
	if (s.ops == NULL || memcmp(record, s_magic, sizeof(s_magic)) != 0 ||
	    get_le32(&record[REC_CRC]) != dfu_crc32(0, record, REC_CRC) || left == 0 ||
	    left > DFU_SESSION_KEEP_S || record[REC_RESTARTS] == 0 ||
	    record[REC_RESTARTS] > DFU_SESSION_RESTARTS)
		return false;
	memcpy(s.kept.key, &record[REC_KEY], DFU_KEY_LEN);
	s.kept.have = true;
	s.kept.restarts = record[REC_RESTARTS];
	s.kept.until = now() + left * 1000;
	s.first = now() + FIRST_MS;
	if (s.first > s.kept.until)
		s.first = s.kept.until;
	if (own != NULL)
		*own = record[REC_FLAGS] & REC_OWN;
	return true;
}
