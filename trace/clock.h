/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Private clock accounting at the recorder's existing transition points.
 */

#ifndef JANUS_TRACE_CLOCK_H
#define JANUS_TRACE_CLOCK_H

#include <stdint.h>
#include <stddef.h>

#ifdef CONFIG_JANUS_POWER_STATS
void pmon_clock_change(uint32_t hz);
int pmon_rates_report(char *out, size_t size);
int pmon_clock_report(char *out, size_t size);
#endif

#endif
