// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Hand a request to what answers it, by the first word of its command: the measurements of this
 * layer, or a command that a layer above has added.
 */
#ifdef CONFIG_JANUS_TRACE_REPORT
#include "trace/report.h"
#include "trace/power.h"
#include "trace/ui.h"
#include "trace/usage.h"

#ifdef CONFIG_JANUS_TRACE_COMMANDS
#include "osal/irq.h"
#endif

#include <errno.h>
#include <string.h>

#ifdef CONFIG_JANUS_TRACE_COMMANDS
static struct trace_command *commands;

void trace_command_add(struct trace_command *command)
{
	osal_irq_state_t lock = osal_irq_lock();

	command->next = commands;
	commands = command;
	osal_irq_unlock(lock);
}
#endif

int trace_report(const char *line, char *out, size_t size)
{
#ifdef CONFIG_JANUS_POWER_MONITOR
	if (!strncmp(line, "power", 5))
		return pmon_report(line, out, size);
#endif
#ifdef CONFIG_JANUS_USAGE
	if (!strncmp(line, "usage", 5))
		return usage_report(line, out, size);
#endif
#ifdef CONFIG_JANUS_GUI_PROFILE
	if (!strncmp(line, "perf", 4))
		return ui_trace_report(line, out, size);
#endif
#ifdef CONFIG_JANUS_TRACE_COMMANDS
	/* They are never taken away */
	for (struct trace_command *c = commands; c; c = c->next) {
		size_t len = strlen(c->name);

		if (!strncmp(line, c->name, len) && (!line[len] || line[len] == ' '))
			return c->run(line, out, size);
	}
#endif
	(void)line;
	(void)out;
	(void)size;
	return -EINVAL;
}
#endif
