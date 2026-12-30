// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Playing a recording of a sender, for QEMU, which has no radio. The format is in
 * dfu.h. The recording is read in one pass: a write is fed to the receiver, and every message
 * the receiver sends meanwhile must be the next record, an expected answer; one the recording
 * expects but the receiver did not send shows up as the next record is reached. A recording too
 * large for the RAM, as of a package whole, comes through the caller's read, a record at a time.
 */
#include "dfu_internal.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define REC_HEAD       8
#define REC_WRITE      1
#define REC_EXPECT     2
#define REC_EXPECT_MSG 3
#define REC_DISCONNECT 4

static struct {
	/* The recording in the RAM, or how to read it, and a write and an answer read so */
	const uint8_t *rec;
	dfu_replay_read_fn read;
	void *user;
	uint8_t write[DFU_MSG_MAX], expect[DFU_MSG_MAX];
	size_t len, pos;
	/* The first mismatch: the rest of the recording is only read past */
	int err;
	char *why;
	size_t size;

	/* The answer being put together from notifications */
	uint8_t msg[DFU_MSG_MAX];
	size_t want, have;
} r;

static void fail(const char *what, uint16_t id)
{
	if (r.err)
		return;
	r.err = -EPROTO;
	if (r.why)
		snprintf(r.why, r.size, "record at %zu: %s (message %u)", r.pos, what, id);
}

/*
 * The record at pos: its type, body and length; false past the end, if cut short, or if it does not
 * read. One read goes into buf, DFU_MSG_MAX bytes: a write's stays while the answers to it are
 * looked at
 */
static bool record(size_t pos, uint8_t *type, const uint8_t **body, size_t *len, uint8_t *buf)
{
	uint8_t head[4];

	if (pos + sizeof(head) > r.len)
		return false;
	if (r.rec != NULL)
		memcpy(head, &r.rec[pos], sizeof(head));
	else if (r.read(pos, head, sizeof(head), r.user) != 0)
		return false;
	*type = head[0];
	*len = get_le16(&head[2]);
	pos += sizeof(head);
	if (pos + *len > r.len)
		return false;
	if (r.rec != NULL) {
		*body = &r.rec[pos];
		return true;
	}
	*body = buf;
	return *len <= DFU_MSG_MAX && r.read(pos, buf, *len, r.user) == 0;
}

/* A whole answer from the receiver: it must be the record at pos, which it uses up */
static void answer(const uint8_t *m, size_t len)
{
	uint16_t id = get_le16(m);
	const uint8_t *body;
	uint8_t type;
	size_t blen;

	if (!record(r.pos, &type, &body, &blen, r.expect) ||
	    (type != REC_EXPECT && type != REC_EXPECT_MSG)) {
		fail("an answer the recording does not have", id);
		return;
	}
	if (type == REC_EXPECT_MSG) {
		if (blen != len || memcmp(body, m, len) != 0)
			fail("not the answer recorded", id);
	} else if (blen < 6 || get_le16(body) != id) {
		fail("not the message recorded", id);
	} else if (body[2] == 1 && (len < DFU_MSG_HDR + 1 || m[DFU_MSG_HDR] != body[4])) {
		fail("not the result recorded", id);
	} else if (body[2] == 2 &&
		   (len < DFU_MSG_HDR + 2 || get_le16(&m[DFU_MSG_HDR]) != get_le16(&body[4]))) {
		fail("not the result recorded", id);
	}
	r.pos += 4 + blen;
}

/* The receiver's link: notifications put back together as dfu_rx_input() does */
static int replay_send(const void *buf, size_t len, void *user)
{
	const uint8_t *p = buf;
	size_t n;

	(void)user;
	if (len < 2 || p[0] != DFU_CATE)
		return 0;
	if (p[1] == DFU_FRAG_WHOLE || p[1] == DFU_FRAG_FIRST) {
		if (len < 4)
			return 0;
		r.want = get_le16(&p[2]);
		r.have = 0;
		p += 4;
		n = len - 4;
	} else {
		p += 2;
		n = len - 2;
	}
	if (r.have + n > r.want || r.want > sizeof(r.msg)) {
		fail("a notification that does not add up", 0);
		return 0;
	}
	memcpy(&r.msg[r.have], p, n);
	r.have += n;
	if (r.have == r.want)
		answer(r.msg, r.have);
	return 0;
}

/* The link of the last replay, kept for a receiver dfu_replay_held() left running */
static struct dfu_link s_link = { .send = replay_send, .local = true };
static bool s_held;

/* The recording rec, or the one read gives if rec is NULL */
static int replay(const uint8_t *rec, dfu_replay_read_fn read, void *user, size_t len,
		  const struct dfu_sink *sink, char *why, size_t size, bool hold)
{
	uint8_t head[REC_HEAD];
	int ret;

	if (s_held) {
		s_held = false;
		dfu_rx_stop();
	}
	if (len < REC_HEAD)
		return -EINVAL;
	if (rec != NULL)
		memcpy(head, rec, sizeof(head));
	else if (read(0, head, sizeof(head), user) != 0)
		return -EIO;
	if (memcmp(head, "JDFR", 4) != 0 || head[4] != 1)
		return -EINVAL;
	memset(&r, 0, sizeof(r));
	r.rec = rec;
	r.read = read;
	r.user = user;
	r.len = len;
	r.why = why;
	r.size = size;
	if (why && size)
		why[0] = '\0';
	s_link.mtu = get_le16(&head[6]);
	ret = dfu_rx_start(&s_link, sink);
	if (ret)
		return ret;

	r.pos = REC_HEAD;
	while (r.pos < r.len && !r.err) {
		const uint8_t *body;
		uint8_t type;
		size_t blen;

		if (!record(r.pos, &type, &body, &blen, r.write)) {
			r.err = -EINVAL;
			break;
		}
		if (type == REC_EXPECT || type == REC_EXPECT_MSG) {
			fail("an answer the receiver did not send", blen >= 2 ? get_le16(body) : 0);
			break;
		}
		r.pos += 4 + blen;
		if (type == REC_WRITE) {
			dfu_rx_input(body, blen);
			/*
			 * What the log has for a page subscribed goes out at once, as the model
			 * sends it
			 */
			while (dfu_log_poll() > 0)
				;
		} else if (type == REC_DISCONNECT)
			dfu_rx_disconnected();
	}
	if (hold)
		s_held = true;
	else
		dfu_rx_stop();
	return r.err;
}

int dfu_replay(const uint8_t *rec, size_t len, const struct dfu_sink *sink, char *why, size_t size)
{
	return rec == NULL ? -EINVAL : replay(rec, NULL, NULL, len, sink, why, size, false);
}

int dfu_replay_held(const uint8_t *rec, size_t len, const struct dfu_sink *sink, char *why,
		    size_t size)
{
	return rec == NULL ? -EINVAL : replay(rec, NULL, NULL, len, sink, why, size, true);
}

int dfu_replay_read(dfu_replay_read_fn read, void *user, size_t len, const struct dfu_sink *sink,
		    char *why, size_t size)
{
	return read == NULL ? -EINVAL : replay(NULL, read, user, len, sink, why, size, false);
}
