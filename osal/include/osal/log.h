/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: logging, for the layers above osal.
 *
 * The macros of Zephyr's <zephyr/logging/log.h> that the layers use, into the same logging: a
 * file names its module once, then logs a line a call, with no newline at its end.
 *
 * @code
 * #include "osal/log.h"
 *
 * LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);
 *
 * LOG_ERR("%s is built already", path);
 * @endcode
 *
 * The modules are osal's (osal/zephyr/log.c), their levels in their layers' Kconfig. A message
 * above the module's level is not built in. The line is formatted in the call, its strings read
 * there: every program logs at once (LOG_MODE_IMMEDIATE, Kconfig). Not for threads in user mode.
 */
#ifndef OSAL_LOG_H
#define OSAL_LOG_H

#include "osal/common.h"

#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A module, osal's */
struct osal_log_module;

/**
 * @brief Log a line, its arguments in a va_list.
 *
 * @param module The module.
 * @param level  LOG_LEVEL_ERR to LOG_LEVEL_DBG.
 * @param fmt    printf()'s format, with no newline at its end.
 * @param ap     Its arguments.
 */
void osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
	       va_list ap);

/**
 * @brief Log a line: what the macros below call. Inline, so that every line goes through
 * osal_vlog() from the file that logs it.
 *
 * @param module The module, the file's.
 * @param level  The line's level, LOG_LEVEL_*.
 * @param fmt    printf()'s format, and its arguments after it.
 */
static inline __attribute__((format(printf, 3, 4))) void
osal_log(const struct osal_log_module *module, unsigned int level, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	osal_vlog(module, level, fmt, ap);
	va_end(ap);
}

/* The macros, but not for the backend, which has Zephyr's */
#ifndef OSAL_LOG_BACKEND

#ifdef ZEPHYR_INCLUDE_LOGGING_LOG_H_
#error "osal/log.h and <zephyr/logging/log.h> in one file"
#endif

/** Level: nothing logged. The levels are Zephyr's. */
#define LOG_LEVEL_NONE 0
/** Level: errors. */
#define LOG_LEVEL_ERR 1
/** Level: warnings too. */
#define LOG_LEVEL_WRN 2
/** Level: what goes on too. */
#define LOG_LEVEL_INF 3
/** Level: what helps debug it too. */
#define LOG_LEVEL_DBG 4

/**
 * @brief The module the file logs as, and its level.
 *
 * @param name  The module's name, one of osal/zephyr/log.c's.
 * @param level Its level, CONFIG_JANUS_<NAME>_LOG_LEVEL.
 */
#define LOG_MODULE_DECLARE(name, level)                          \
	extern const struct osal_log_module osal_log_##name;     \
	static const struct osal_log_module *const osal_log_here \
		__attribute__((unused)) = &osal_log_##name;      \
	enum {                                                   \
		osal_log_level_here = (level)                    \
	}

/**
 * Log a line at level, printf()'s format and arguments after it, if the file's module logs at that
 * level.
 */
#define OSAL_LOG(level, ...)                                           \
	do {                                                           \
		if (osal_log_level_here >= (level))                    \
			osal_log(osal_log_here, (level), __VA_ARGS__); \
	} while (0)

/** Log an error, as OSAL_LOG(). */
#define LOG_ERR(...) OSAL_LOG(LOG_LEVEL_ERR, __VA_ARGS__)
/** Log a warning, as OSAL_LOG(). */
#define LOG_WRN(...) OSAL_LOG(LOG_LEVEL_WRN, __VA_ARGS__)
/** Log what goes on, as OSAL_LOG(). */
#define LOG_INF(...) OSAL_LOG(LOG_LEVEL_INF, __VA_ARGS__)
/** Log what helps debug it, as OSAL_LOG(). */
#define LOG_DBG(...) OSAL_LOG(LOG_LEVEL_DBG, __VA_ARGS__)

#endif /* OSAL_LOG_BACKEND */

#ifdef __cplusplus
}
#endif

#endif /* OSAL_LOG_H */
