/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Back to what ran before when JBM does not come up: each start of JBM is counted in the
 * boot state (boot/state.h) as it begins, in PRE_KERNEL_1, before the clocks and every driver
 * (CONFIG_JBM_START_COUNT_INIT_PRIORITY), taken over or not; the count is cleared once the web
 * page has connected to JBM and the user has let it in, and as it starts JanusOS or a program in
 * RAM. Anybody can connect, and would keep the watch here by that alone. A start with no web page
 * let in after CONFIG_JBM_PAGE_WAIT_S is one that failed: the watch is restarted at once, the page
 * having had its time. One whose Bluetooth does not come up is one that failed too: the
 * watch is restarted after CONFIG_JBM_ALONE_RESTART_S, for the next start to be counted. The
 * screen answering is no sign of a screen showing, so a screen does not make a start
 * one that came up, nor one that failed: there is nothing on it to answer. A start that finds
 * CONFIG_JBM_START_LIMIT starts counted that never came up goes back at once, before anything
 * else, the NAND read and written raw (early_back.c): on a watch not taken over to the watch's
 * own firmware, in its other original slot; on one taken over to JBM's other slot, if it holds
 * another JBM. Whatever hangs later, a driver, Bluetooth, the screen, what ran before comes back;
 * where nothing can go back, nothing is written, and the start goes on.
 *
 * On a watch JBM installs nothing on, somebody may work with it for days. Once a client was let in
 * there, the boot state's stay bit says so (fallback_client()), and from then on a start waits for
 * the web page without an end. It is counted all the same, for as long as it waits: a JBM that
 * hangs, crashes, has no Bluetooth or is reset so many times with nobody let in between goes back
 * as ever. Having been up for some time never clears the count: that would hide a JBM that dies
 * each time somebody connects. The bit goes with the way back, and with the watch's power.
 *
 * On a flash that is only read, or with a backup table that does not read or agree, the restore
 * that the user confirms takes the same way, the only one there is: it sets the count to the limit
 * and restarts (jbm/session/restore_thread.c).
 */
#ifndef JBM_START_FALLBACK_H
#define JBM_START_FALLBACK_H

#include <stdbool.h>

/**
 * @brief Why this start, past the limit, did not go back: a few words, for the menu to say.
 *
 * @return NULL where nothing was to go back.
 */
const char *fallback_not_back(void);

/**
 * @brief This start not one at all, its count given back: one woken that turns off again at once
 * (power_on_check())
 */
void fallback_not_a_start(void);

/**
 * @brief The count cleared, why for the log: JBM leaves for JanusOS or a program in RAM. Said if
 * the boot state does not write, where there is one.
 *
 * @param why Why, for the log.
 */
void fallback_clear(const char *why);

/**
 * @brief A client is allowed, JBM is up: the count cleared as by fallback_clear(), and whether JBM
 * stays on this watch from now on.
 *
 * @param only_backed_up Whether JBM installs nothing on this watch, and has not taken it over.
 */
void fallback_client(bool only_backed_up);

/**
 * @brief Whether the wait for the web page has no end: a client was allowed here before, on a watch
 * JBM installs nothing on. On any other a bit that is found is cleared.
 *
 * @param only_backed_up As fallback_client()'s.
 *
 * @return true if it has none.
 */
bool fallback_stays(bool only_backed_up);

/**
 * @brief A start with no web page let in by CONFIG_JBM_PAGE_WAIT_S, or the trial of a JBM for
 * another watch: this start counts as one that failed, and the watch is restarted at once, the page
 * having had its time; waiting longer changes nothing.
 *
 * @param why What was wrong, for the log: no web page in so many seconds.
 */
_Noreturn void fallback_restart(const char *why);

/**
 * @brief A start with nothing to ask JBM anything with, no Bluetooth: this start counts as one
 * that failed, and the watch is restarted after CONFIG_JBM_ALONE_RESTART_S, for what ran before
 * to come back after so many without a hand on it.
 *
 * @param why What was missing, for the log: no Bluetooth.
 */
_Noreturn void fallback_alone(const char *why);

#endif /* JBM_START_FALLBACK_H */
