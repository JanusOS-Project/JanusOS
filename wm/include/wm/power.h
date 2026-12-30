/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The power off slider, a modal layer over everything.
 *
 * It only asks the user: the port opens it on a long press of a button, reads the answer and does
 * the shutdown. All of it on the gui thread.
 */
#ifndef WM_POWER_H
#define WM_POWER_H

/**
 * @brief Load the slider ahead, while the press that may open it is still going on.
 *
 * It is loaded in idle turns and nothing is shown. Ignored if the slider is open or about to open,
 * or the battery panel is.
 *
 * @param active Non-zero to load it, 0 to let it go again, the press having ended early.
 */
void wm_power_prepare(int active);

/**
 * @brief Open the slider, once it is loaded; the battery panel is closed for it.
 *
 * It comes in a later turn. If it cannot be shown then, that is logged and it is closed.
 *
 * @retval 0  It is open or will open.
 * @retval -1 It cannot be loaded.
 */
int wm_power_open(void);

/** @brief Close the slider, open or still loading, and drop what it holds and any answer. */
void wm_power_close(void);

/**
 * @brief Take the user's answer.
 *
 * It closes the slider, whose objects are deleted: not for one of its input callbacks.
 *
 * @return 1, once, when the user has slid it all the way; 0 otherwise.
 */
int wm_power_confirmed(void);

#endif
