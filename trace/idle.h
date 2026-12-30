/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Format the power policy snapshot outside interrupt protection.
 */

#ifndef JANUS_IDLE_REPORT_H
#define JANUS_IDLE_REPORT_H

#include <stddef.h>

int pmon_policy_report(char *out, size_t size);

#endif
