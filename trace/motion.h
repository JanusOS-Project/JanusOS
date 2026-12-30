/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Format a snapshot outside the collector.
 */

#ifndef JANUS_TRACE_MOTION_H
#define JANUS_TRACE_MOTION_H

#include <stddef.h>

int pmon_motion_report(char *out, size_t size);

#endif
