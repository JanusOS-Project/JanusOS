/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM as the web page sees and answers it, over dfu's VIEW and ANSWER: the session's view
 * (jbm/session/view.h), and its answers, numbered as it has them, and one more,
 * REMOTE_RESTORE_ITEM, the menu's "Restore vendor firmware", which asks to confirm first.
 */
#ifndef JBM_REMOTE_H
#define JBM_REMOTE_H

#include "dfu/dfu.h"

/** The menu's restore item, not an answer of the session's: session_restore_ask() */
#define REMOTE_RESTORE_ITEM 0x80

/* For dfu_remote_set(), through link_remote() */
extern const struct dfu_remote remote_jbm;

#endif /* JBM_REMOTE_H */
