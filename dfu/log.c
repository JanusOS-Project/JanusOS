// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The program's log and its last crash on the web page, our own messages on the DFU link: the
 * page subscribes, from a byte of the log on, and is sent what the log holds from there, then
 * each line as it is logged; and asks for the crash record.
 *
 *   LOG_SUBSCRIBE    (on, from)                 -> LOG_SUBSCRIBE_RSP, then LOG_DATA as logged
 *   CRASH_GET        ()                         -> CRASH
 *
 * A byte of the log is numbered from the first logged since the log RAM last lost power
 * (logram): the number goes on across restarts, and the oldest ones are lost as the ring
 * goes round.
 *
 * LOG_SUBSCRIBE: on (1): 0 to stop, else to start; from (8): the first byte wanted,
 * DFU_LOG_NEW for only what is logged from now on; one past the last logged, or one older than
 * the oldest held, gets the oldest held. LOG_SUBSCRIBE_RSP: result (2), version 1 (2), the
 * session (4), the oldest byte held (8), the next byte to be logged (8); result
 * DFU_ERR_NOT_READY, with nothing past the version, for a program with no log RAM;
 * DFU_ERR_PARAMETER_INVALID a message too short.
 *
 * LOG_DATA: the number of its first byte (8), then the bytes, cut anywhere. One that starts
 * past where the last ended tells the page that many bytes were lost, gone round the ring
 * before they were sent; one that starts before it, that the log started over.
 *
 * CRASH: result (2), version 1 (2), then the record as dfu_log's crash() lays it out, nothing
 * if there is none; result DFU_ERR_NOT_READY, with nothing past the version, as above.
 */
#include "dfu_internal.h"

#include <string.h>

#define VERSION 1
/* LOG_DATA messages a poll sends at most: the link has other things to send too */
#define POLL_MESSAGES 4
/* A LOG_DATA's bytes, at most: one notification's worth at the largest mtu */
#define DATA_MAX 480

static struct {
	const struct dfu_log *l;
	bool on;
	/* The next byte the page is to be sent */
	uint64_t next;
} s;

static uint8_t s_buf[8 + DATA_MAX];

static void put_le64(uint8_t *p, uint64_t v)
{
	put_le32(p, (uint32_t)v);
	put_le32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t get_le64(const uint8_t *p)
{
	return get_le32(p) | (uint64_t)get_le32(p + 4) << 32;
}

static void on_subscribe(const uint8_t *body, size_t len)
{
	uint8_t r[24] = { 0 };
	uint32_t session = 0;
	uint64_t end, oldest, from;

	put_le16(&r[2], VERSION);
	if (len < 9) {
		put_le16(r, DFU_ERR_PARAMETER_INVALID);
		dfu_send(DFU_MSG_LOG_SUBSCRIBE_RSP, r, 4);
		return;
	}
	if (s.l == NULL) {
		s.on = false;
		put_le16(r, DFU_ERR_NOT_READY);
		dfu_send(DFU_MSG_LOG_SUBSCRIBE_RSP, r, 4);
		return;
	}
	end = s.l->end(&session, s.l->user);
	/* A read of nothing says where the oldest byte held is */
	s.l->read(0, s_buf, 0, &oldest, s.l->user);
	from = get_le64(&body[1]);
	if (from == DFU_LOG_NEW)
		from = end;
	else if (from > end || from < oldest)
		from = oldest;
	s.on = body[0] != 0;
	s.next = from;
	put_le16(r, DFU_ERR_NONE);
	put_le32(&r[4], session);
	put_le64(&r[8], oldest);
	put_le64(&r[16], end);
	dfu_send(DFU_MSG_LOG_SUBSCRIBE_RSP, r, sizeof(r));
}

static void on_crash_get(void)
{
	static uint8_t r[4 + DFU_LOG_CRASH_MAX];
	size_t n = 0;

	put_le16(&r[0], s.l ? DFU_ERR_NONE : DFU_ERR_NOT_READY);
	put_le16(&r[2], VERSION);
	if (s.l != NULL)
		n = s.l->crash(&r[4], DFU_LOG_CRASH_MAX, s.l->user);
	dfu_send(DFU_MSG_CRASH, r, 4 + n);
}

bool dfu_log_handle(uint16_t id, const uint8_t *body, size_t len)
{
	switch (id) {
	case DFU_MSG_LOG_SUBSCRIBE:
		on_subscribe(body, len);
		return true;
	case DFU_MSG_CRASH_GET:
		on_crash_get();
		return true;
	default:
		return false;
	}
}

bool dfu_log_subscribed(void)
{
	return s.on && s.l != NULL;
}

void dfu_log_reset(void)
{
	s.on = false;
}

void dfu_log_set(const struct dfu_log *l)
{
	s.l = l;
	if (l == NULL)
		s.on = false;
}

int dfu_log_poll(void)
{
	size_t room = DATA_MAX;
	int sent = 0;

	if (!dfu_log_subscribed() || !dfu_rx_started())
		return 0;
	/* One notification each, the number and some of the log in it */
	if (dfu_link_room() < 8 + 1)
		return 0;
	if (room > dfu_link_room() - 8)
		room = dfu_link_room() - 8;
	while (sent < POLL_MESSAGES) {
		uint64_t from;
		size_t n = s.l->read(s.next, &s_buf[8], room, &from, s.l->user);

		if (n == 0)
			break;
		put_le64(s_buf, from);
		/* Sent again from the same byte at the next poll if it did not go */
		if (dfu_send(DFU_MSG_LOG_DATA, s_buf, 8 + n) != 0)
			break;
		s.next = from + n;
		sent++;
	}
	return sent;
}
