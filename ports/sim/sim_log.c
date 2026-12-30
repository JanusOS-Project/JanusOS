// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's "log" and "logram" commands, JanusOS's and JBM's: a module's level,
 * changed while the program runs (LOG_RUNTIME_FILTERING), and what the log RAM holds, see
 * sim_cmd.h.
 */
#include "sim_cmd.h"

#include "logram/crash.h"
#include "logram/logram.h"

#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>

#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(sim, CONFIG_JANUS_SIM_LOG_LEVEL);

int sim_cmd_log(const char *args)
{
	char name[32];
	unsigned int level;
	int id;

	if (sscanf(args, "%31s %u", name, &level) != 2 || level > LOG_LEVEL_DBG) {
		sim_echo_error("log: expected MODULE LEVEL (0 to 4)\n");
		return -1;
	}
	id = log_source_id_get(name);
	if (id < 0) {
		sim_echo_error("log: no module %s\n", name);
		return -1;
	}
	/* No higher than the level the module was built with */
	level = log_filter_set(NULL, Z_LOG_LOCAL_DOMAIN_ID, (int16_t)id, level);
	sim_echo("log: %s at %u\n", name, level);
	return 0;
}

/*
 * Every line the ring holds, each after "ram| ", the oldest first; once the ring has gone
 * round, the line its oldest byte is in the middle of is left out
 */
static void say_ring(void)
{
	static char buf[512];
	uint64_t seq = 0, from;
	size_t n;
	bool line_start = true, skip = false;

	while ((n = logram_read(seq, buf, sizeof(buf), &from)) > 0) {
		if (seq == 0 && from > 0)
			skip = true;
		for (size_t i = 0; i < n; i++) {
			if (skip) {
				skip = buf[i] != '\n';
				continue;
			}
			if (line_start)
				sim_echo("ram| ");
			sim_echo("%c", buf[i]);
			line_start = buf[i] == '\n';
		}
		seq = from + n;
	}
	if (!line_start)
		sim_echo("\n");
}

int sim_cmd_logram(const char *args)
{
	/* 3.6 KB, the most of a crash's stack it keeps: not on the command's */
	static struct crash_rec rec;

	if (!logram_present()) {
		sim_echo_error("logram: no log RAM\n");
		return -1;
	}
	if (*args == '\0') {
		say_ring();
		sim_echo("logram: session %u, %llu bytes logged\n", (unsigned int)logram_session(),
			 (unsigned long long)logram_seq());
		return 0;
	}
	if (strncmp(args, "fill ", 5) == 0) {
		unsigned long lines = strtoul(args + 5, NULL, 0);

		for (unsigned long i = 1; i <= lines; i++)
			LOG_INF("fill: line %lu of %lu", i, lines);
		sim_echo("logram: %lu lines logged\n", lines);
		return 0;
	}
	if (strcmp(args, "crash") != 0) {
		sim_echo_error("logram: expected nothing, crash or fill LINES\n");
		return -1;
	}
	if (!crash_get(&rec)) {
		sim_echo("logram: no crash\n");
		return 0;
	}
	sim_echo("logram: crash of session %u, %s, kind %u, thread %s, reason %u, %s\n",
		 (unsigned int)rec.session, rec.program, (unsigned int)rec.kind, rec.thread,
		 (unsigned int)rec.reason, rec.flags & CRASH_SAID ? "said" : "not said");
	return 0;
}
