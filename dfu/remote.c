// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's screen and buttons on the web page, our own messages on the DFU link: the
 * page asks for the view once, is sent it again whenever it changes, and answers as the
 * watch's buttons do. With the screen still dark, the page is then the watch's only screen.
 *
 *   VIEW_GET         ()                         -> VIEW, then a VIEW at each change
 *   ANSWER           (answer, screen)           -> ANSWER_RSP
 *
 * VIEW, 80 bytes: result (2), version 2 (2), the view's change count (4), the screen (1), the
 * battery's charge in percent, 0xff if not known (1), flags (1: bit 0 charging, bit 1 JanusOS
 * can be started, bit 2 it can be installed, bit 3 one is installed, and so on, DFU_VIEW_*),
 * the step's percent (1), the blocks erased and all to erase, while it erases, and on the menu 0
 * and 1 while the JanusOS installed is read back, bit 1 of the flags not known yet (2 each), why,
 * the screens that say (64, NUL-padded). Version 1 had the seconds left of a wait (4) in place of
 * the blocks. Result 0, or DFU_ERR_NOT_READY with nothing past the version: JBM has no view yet
 * (ask again).
 * Screens and answers are numbered as jbm/session/view.h has them.
 *
 * ANSWER: the answer (1), the screen it was given on (1). ANSWER_RSP: result (2): 0 taken, as
 * a tap would be; DFU_ERR_PARAMETER_INVALID for no answer JBM has, or a message too
 * short; DFU_ERR_UNEXPECT_STATE the screen is not the one shown now, the answer not taken;
 * DFU_ERR_NOT_READY none can be taken yet.
 */
#include "dfu_internal.h"

#include <string.h>

#define VIEW_VERSION 2
#define VIEW_SIZE    (4 + 4 + 4 + 4 + DFU_VIEW_WHY)

static struct {
	const struct dfu_remote *r;
	/* The page has asked for the view since the link came up; the change it was last sent */
	bool asked, sent;
	uint32_t sent_seq;
} s;

/* The view, or that there is none yet if v is NULL */
static void send_view(const struct dfu_view *v)
{
	uint8_t b[VIEW_SIZE] = { 0 };

	put_le16(&b[0], v ? DFU_ERR_NONE : DFU_ERR_NOT_READY);
	put_le16(&b[2], VIEW_VERSION);
	if (v == NULL) {
		dfu_send(DFU_MSG_VIEW, b, 4);
		return;
	}
	put_le32(&b[4], v->seq);
	b[8] = v->screen;
	b[9] = v->battery;
	b[10] = v->flags;
	b[11] = v->percent;
	put_le16(&b[12], v->done);
	put_le16(&b[14], v->total);
	memcpy(&b[16], v->why, DFU_VIEW_WHY - 1);
	/* Sent again at the next poll if it did not go */
	if (dfu_send(DFU_MSG_VIEW, b, sizeof(b)) == 0) {
		s.sent = true;
		s.sent_seq = v->seq;
	}
}

static void on_view_get(void)
{
	struct dfu_view v = { 0 };

	s.asked = true;
	if (s.r == NULL) {
		send_view(NULL);
		return;
	}
	s.r->view(&v, s.r->user);
	send_view(&v);
}

static void on_answer(const uint8_t *body, size_t len)
{
	uint8_t r[2];
	int code;

	if (len < 2)
		code = DFU_ERR_PARAMETER_INVALID;
	else if (s.r == NULL)
		code = DFU_ERR_NOT_READY;
	else
		code = s.r->answer(body[0], body[1], s.r->user);
	put_le16(r, (uint16_t)code);
	dfu_send(DFU_MSG_ANSWER_RSP, r, sizeof(r));
}

bool dfu_remote_handle(uint16_t id, const uint8_t *body, size_t len)
{
	switch (id) {
	case DFU_MSG_VIEW_GET:
		on_view_get();
		return true;
	case DFU_MSG_ANSWER:
		on_answer(body, len);
		return true;
	default:
		return false;
	}
}

bool dfu_remote_subscribed(void)
{
	return s.asked && s.r != NULL;
}

void dfu_remote_reset(void)
{
	s.asked = false;
	s.sent = false;
}

void dfu_remote_set(const struct dfu_remote *r)
{
	s.r = r;
}

void dfu_remote_poll(void)
{
	struct dfu_view v = { 0 };

	if (!dfu_remote_subscribed() || !dfu_rx_started())
		return;
	s.r->view(&v, s.r->user);
	if (!s.sent || v.seq != s.sent_seq)
		send_view(&v);
}
