// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The program on the watch told what to do, our own message on the DFU link: restarted, into
 * itself again or into JBM's menu, as the web page asks.
 *
 *   REBOOT           (into)                     -> REBOOT_RSP
 *
 * REBOOT: where to (1), DFU_REBOOT_*. REBOOT_RSP: result (2): 0 taken, the watch restarting
 * once the answer is out; DFU_ERR_PARAMETER_INVALID for a place the program does not restart
 * into, or a message too short; DFU_ERR_NOT_READY a program that takes none.
 */
#include "dfu_internal.h"

static const struct dfu_control *s_control;

static void on_reboot(const uint8_t *body, size_t len)
{
	uint8_t r[2];
	int code;

	if (len < 1 || body[0] > DFU_REBOOT_JBM)
		code = DFU_ERR_PARAMETER_INVALID;
	else if (s_control == NULL)
		code = DFU_ERR_NOT_READY;
	else
		code = s_control->reboot(body[0], s_control->user);
	put_le16(r, (uint16_t)code);
	dfu_send(DFU_MSG_REBOOT_RSP, r, sizeof(r));
}

bool dfu_control_handle(uint16_t id, const uint8_t *body, size_t len)
{
	if (id == DFU_MSG_RESOURCE) {
		static uint8_t reply[2 + 1024];
		int n = -1;

		if (s_control && s_control->resource)
			n = s_control->resource(body, len, reply + 2, sizeof(reply) - 2);
		if (n > (int)sizeof(reply) - 2)
			n = -1;
		put_le16(reply, n < 0 ? (uint16_t)-n : 0);
		dfu_send(DFU_MSG_RESOURCE_RSP, reply, n < 0 ? 2 : 2 + n);
		return true;
	}
	if (id != DFU_MSG_REBOOT)
		return false;
	on_reboot(body, len);
	return true;
}

void dfu_control_set(const struct dfu_control *c)
{
	s_control = c;
}
