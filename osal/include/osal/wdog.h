/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: the watchdog, and the threads it watches.
 *
 * A program starts it once, first thing (osal_wdog_start()): the board's watchdog, if it has one,
 * and a supervisor thread that feeds it as long as every thread it watches has checked in lately. A
 * thread asks to be watched (osal_wdog_watch()), then checks in (osal_wdog_feed()) at least every
 * CONFIG_JANUS_WDT_CHECK_MS. Before it waits for what may take longer, as an answer of the user's,
 * it says so (osal_wdog_idle()), and is watched again from its next check-in on; before one that
 * takes longer only when something is wrong, it says how long it may take at most
 * (osal_wdog_wait()). A thread that does not check in in time is named in the log and the watchdog
 * is no longer fed, so the board resets; a board without a watchdog the supervisor resets itself.
 *
 * osal's work queues are watched with no calls of their own: as they wait for work they are
 * idle, and each item they run has CONFIG_JANUS_WDT_CHECK_MS to end in. A thread's watch ends
 * with it, when its entry returns.
 */
#ifndef OSAL_WDOG_H
#define OSAL_WDOG_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Start the watchdog and its supervisor.
 *
 * The board's watchdog0 then resets it CONFIG_JANUS_WDT_TIMEOUT_MS after the supervisor last
 * fed it. With an idle timeout enabled the hardware may use that
 * longer limit only between the last client going idle and a client
 * returning to work. Calling threads must be preemptible. A watchdog that the loader
 * started before handing off to JanusOS is set up again.
 *
 * @return #OSAL_OK, also on a board without a watchdog, where the supervisor resets the board
 *         itself; or a negative OSAL_E* code if the supervisor does not start.
 */
int osal_wdog_start(void);

/**
 * @brief Watch the calling thread, as if it had just checked in.
 *
 * @return #OSAL_OK, or #OSAL_ENOMEM with CONFIG_JANUS_WDT_THREADS threads watched already.
 */
int osal_wdog_watch(void);

/** @brief Check the calling thread in; watched again, if it was idle. Nothing if not watched. */
void osal_wdog_feed(void);

/** @brief The calling thread waits for what may take long: not watched until it checks in. */
void osal_wdog_idle(void);

/**
 * @brief The calling thread waits for what takes up to ms: late after that, not after
 *        CONFIG_JANUS_WDT_CHECK_MS, until it checks in. Nothing if not watched.
 *
 * @param ms How long it may wait without checking in, which a hang of what it waits for outlasts.
 */
void osal_wdog_wait(uint32_t ms);

/** @brief Stop watching the calling thread. */
void osal_wdog_unwatch(void);

/**
 * @brief What the supervisor calls once it finds a thread late, before the board resets.
 *
 * @param fn Called on the supervisor's thread with the thread late, its backend's own handle,
 *           and its name; NULL for nothing.
 */
void osal_wdog_on_late(void (*fn)(void *thread, const char *name));

#ifdef CONFIG_JANUS_WDT_STATS
/** Counts since supervisor startup and peak intervals in milliseconds. */
struct osal_wdog_stats {
	uint32_t checks;
	uint32_t signalled;
	uint32_t longest_ms;
	uint32_t idle_entries;
	uint32_t restores;
	uint32_t errors;
	uint32_t timeout_ms;
};

/**
 * @brief Copy a consistent snapshot.
 * @param out Caller-owned statistics storage.
 */
void osal_wdog_stats(struct osal_wdog_stats *out);
#endif

#ifdef __cplusplus
}
#endif

#endif /* OSAL_WDOG_H */
