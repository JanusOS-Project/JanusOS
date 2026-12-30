/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Zephyr's log for the host: warnings to standard error where they are asked for, see
 * replay_tool.c.
 */
#ifndef REPLAY_ZEPHYR_LOG_H
#define REPLAY_ZEPHYR_LOG_H

__attribute__((format(printf, 1, 2))) void replay_log(const char *fmt, ...);

#define LOG_MODULE_REGISTER(name) _Static_assert(1, #name)
#define LOG_ERR(...)		  replay_log(__VA_ARGS__)
#define LOG_WRN(...)		  replay_log(__VA_ARGS__)

#endif
