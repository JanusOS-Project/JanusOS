/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Classify CPU waits by actual connection lifetime.
 */

#ifndef JANUS_TRACE_LINK_H
#define JANUS_TRACE_LINK_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef CONFIG_JANUS_POWER_STATS
/* Called from the recorder under its IRQ lock. */
void pmon_link_wait(bool deep, uint64_t us);
int pmon_link_report(char *out, size_t size);
#endif

#endif
