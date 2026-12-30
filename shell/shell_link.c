// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The web page's command line, Zephyr's shell through its dummy backend: a line run, and what
 * the backend caught of its output given back.
 */
#include "shell/shell.h"

#include <zephyr/shell/shell.h>
#include <zephyr/shell/shell_dummy.h>
#include <zephyr/sys/util.h>

static int run(const char *line, char *out, size_t size, size_t *len, bool *cut, void *user)
{
	const struct shell *sh = shell_backend_dummy_get_ptr();
	const char *o;
	size_t n;
	int ret;

	ARG_UNUSED(user);
	/* Until its thread has started it, the shell drops what its commands print */
	if (sh->ctx->state != SHELL_STATE_ACTIVE) {
		*len = 0;
		*cut = false;
		return -EAGAIN;
	}
	shell_backend_dummy_clear_output(sh);
	ret = shell_execute_cmd(sh, line);
	o = shell_backend_dummy_get_output(sh, &n);
	/* The backend keeps what fits, one byte for the NUL: a full buffer may have lost more */
	*cut = n >= CONFIG_SHELL_BACKEND_DUMMY_BUF_SIZE - 1;
	/* Lines end in "\n" alone, and the one the shell starts each command with is left out */
	*len = 0;
	for (size_t i = 0; i < n; i++) {
		if (o[i] == '\r' || (o[i] == '\n' && *len == 0 && i < 2))
			continue;
		if (*len == size) {
			*cut = true;
			break;
		}
		out[(*len)++] = o[i];
	}
	shell_backend_dummy_clear_output(sh);
	return ret;
}

static const struct dfu_shell s_shell = {
	.run = run,
};

const struct dfu_shell *janus_shell(void)
{
	return &s_shell;
}
