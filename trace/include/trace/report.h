/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The commands of a development image: one entry for the link and for a QEMU script.
 */
#ifndef TRACE_REPORT_H
#define TRACE_REPORT_H

#include <stddef.h>

#ifdef CONFIG_JANUS_TRACE_REPORT
#ifdef CONFIG_JANUS_TRACE_COMMANDS
/** A command of a layer that this one does not know. Whoever adds it keeps it for good. */
struct trace_command {
	/** Its first word. */
	const char *name;
	/** Answers the whole line, as trace_report() does, on the thread of that call. */
	int (*run)(const char *line, char *out, size_t size);
	/** The next one, trace_command_add()'s. */
	struct trace_command *next;
};

/**
 * @brief Have trace_report() pass a command on.
 *
 * @param command Not added yet, @c next aside filled in.
 */
void trace_command_add(struct trace_command *command);
#endif

/**
 * @brief Answer a request from thread context.
 *
 * "power" and what follows goes to the power recorder (trace/power.h), "usage" to the power diary
 * (trace/usage.h) and "perf" to the performance monitor (trace/ui.h), each when it is built. These
 * only read. Any other goes to whoever added it with trace_command_add().
 *
 * @param line The command, NUL-terminated.
 * @param out  The answer, NUL-terminated.
 * @param size Its size, the NUL included.
 * @return Bytes without the NUL, or a negative errno; -EINVAL for a command nobody takes.
 */
int trace_report(const char *line, char *out, size_t size);
#endif
#endif
