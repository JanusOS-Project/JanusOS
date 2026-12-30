// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A command line on the watch, from the web page, our own messages on the DFU link: a line,
 * run as the program's shell runs it, and what it printed. A development build's only
 * (shell); other programs answer that they have none.
 *
 *   SHELL_RUN        (line)                     -> SHELL_RESULT
 *
 * SHELL_RUN: the command line, its bytes, without a NUL. SHELL_RESULT: result (2), the
 * command's own return (4, signed), whether the output was cut (1), a spare byte, then what it
 * printed. Result DFU_ERR_NOT_READY, with nothing past it, from a program without a shell;
 * DFU_ERR_PARAMETER_INVALID a line empty or longer than DFU_SHELL_LINE.
 */
#include "dfu_internal.h"

#include <string.h>

/* The result's bytes ahead of the output */
#define HEAD 8

static const struct dfu_shell *s_shell;
static uint8_t s_out[HEAD + DFU_SHELL_OUTPUT];

static void on_run(const uint8_t *body, size_t len)
{
	char line[DFU_SHELL_LINE + 1];
	size_t n = 0;
	bool cut = false;
	int ret;

	memset(s_out, 0, HEAD);
	if (s_shell == NULL) {
		put_le16(s_out, DFU_ERR_NOT_READY);
		dfu_send(DFU_MSG_SHELL_RESULT, s_out, 2);
		return;
	}
	if (len == 0 || len > DFU_SHELL_LINE) {
		put_le16(s_out, DFU_ERR_PARAMETER_INVALID);
		dfu_send(DFU_MSG_SHELL_RESULT, s_out, 2);
		return;
	}
	memcpy(line, body, len);
	line[len] = '\0';
	ret = s_shell->run(line, (char *)&s_out[HEAD], DFU_SHELL_OUTPUT, &n, &cut, s_shell->user);
	put_le16(s_out, DFU_ERR_NONE);
	put_le32(&s_out[2], (uint32_t)ret);
	s_out[6] = cut;
	dfu_send(DFU_MSG_SHELL_RESULT, s_out, HEAD + n);
}

bool dfu_shell_handle(uint16_t id, const uint8_t *body, size_t len)
{
	if (id != DFU_MSG_SHELL_RUN)
		return false;
	on_run(body, len);
	return true;
}

void dfu_shell_set(const struct dfu_shell *sh)
{
	s_shell = sh;
}
