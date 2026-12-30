// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * "level MODULE [LEVEL]": a module's log level, said, or changed while the program runs, for
 * every backend at once (the console, the log RAM), as the simulator's "log" does; no higher
 * than the level the module was built with. Zephyr's own "log" commands act on a shell's log
 * backend, which the web page's has not.
 */
#include <zephyr/logging/log_backend.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/shell/shell.h>

#include <stdlib.h>

/* The highest a backend takes the module's lines at: the level it logs at */
static uint32_t level_get(int16_t id)
{
	uint32_t level = 0;

	for (int i = 0; i < log_backend_count_get(); i++) {
		const struct log_backend *b = log_backend_get(i);

		if (log_backend_is_active(b))
			level = MAX(level, log_filter_get(b, Z_LOG_LOCAL_DOMAIN_ID, id, true));
	}
	return level;
}

static int cmd_level(const struct shell *sh, size_t argc, char **argv)
{
	int id = log_source_id_get(argv[1]);
	uint32_t level;

	if (id < 0) {
		shell_error(sh, "no module %s", argv[1]);
		return -ENOENT;
	}
	if (argc > 2) {
		level = strtoul(argv[2], NULL, 0);
		if (level > LOG_LEVEL_DBG) {
			shell_error(sh, "LEVEL is 0 to 4");
			return -EINVAL;
		}
		log_filter_set(NULL, Z_LOG_LOCAL_DOMAIN_ID, (int16_t)id, level);
	}
	level = level_get((int16_t)id);
	shell_print(sh, "%s at %u", argv[1], (unsigned int)level);
	return 0;
}

SHELL_CMD_ARG_REGISTER(level, NULL, "MODULE [LEVEL]: a module's log level, 0 off to 4 debug",
		       cmd_level, 2, 1);
