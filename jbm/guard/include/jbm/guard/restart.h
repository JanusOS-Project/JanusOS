/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Restarting the watch, from any of JBM's layers: the log out first, then a cold restart.
 */
#ifndef JBM_GUARD_RESTART_H
#define JBM_GUARD_RESTART_H

/** @brief Restart the watch, its boot loader going by the tables as they are now. */
_Noreturn void power_restart(void);

#endif /* JBM_GUARD_RESTART_H */
