/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The link to the phone's web page, the board's: Bluetooth on the watch (link_bt.c), the
 * JBM's and JanusOS's both; a recording of the web page in QEMU (jbm/sim/link_sim.c).
 * What comes over it is SiFli's DFU protocol (dfu): JanusOS into a sink of the program's, the
 * backup out of the NAND as JBM reads it, the program's log, and the program's own messages.
 */
#ifndef LINK_LINK_H
#define LINK_LINK_H

#include "dfu/dfu.h"

/**
 * @brief Wait for the web page, and give what it sends to sink, whose callbacks run on the link's
 *        thread.
 *
 * @param sink Where the images go; kept.
 *
 * @return 0; -EALREADY if started already; another negative errno if the radio does not start.
 */
int link_start(const struct dfu_sink *sink);

/**
 * @brief The program is about to stop the link: nothing new is agreed on with the other end, which
 * link_stop() would have to wait for. From a callback on the link's thread; link_stop() follows, on
 * another.
 */
void link_stopping(void);

/** What the watch does once the link has stopped */
enum link_next {
	/** It restarts into JBM or JanusOS: a client that is trusted now is known there as well */
	LINK_NEXT_OURS,
	/** It powers off, or starts its own firmware: nothing of the client's stays in the RAM */
	LINK_NEXT_OTHER,
};

/**
 * @brief Stop: no callback of the sink runs once it returns, and the web page is told the link
 * ends, so that it finds the next program at once.
 *
 * Waits for that up to 3.5 s, usually for a tenth of a second; not on the link's thread.
 *
 * @param next What comes then.
 */
void link_stop(enum link_next next);

#ifdef CONFIG_JANUS_WEBLINK_IDLE_ADV
/**
 * @brief Request the advertising interval for the next disconnected period.
 * @param idle The screen is not interactive. A quiet connection may slow down.
 * @param saving Use the slow GAP interval even while the screen is interactive.
 * The link thread applies the latest request asynchronously.
 */
void link_idle_advertising(bool idle, bool saving);
#endif

/**
 * @brief dfu_backup_offer(), on the link's thread, which alone calls into dfu.
 *
 * @param b As dfu_backup_offer().
 *
 * @return As dfu_backup_offer().
 */
int link_backup_offer(const struct dfu_backup *b);
/**
 * @brief dfu_backup_decline(), on the link's thread, which alone calls into dfu.
 */
void link_backup_decline(void);

/**
 * @brief dfu_remote_set(), under the lock the link's thread calls into dfu under: the web page sees
 * JBM's screen and answers it, the view sent again as it changes (dfu_remote_poll(), on the link's
 * thread)
 *
 * @param r As dfu_remote_set().
 */
void link_remote(const struct dfu_remote *r);

/**
 * @brief The program's log RAM and crash slot for dfu_log_set(), which link_start() calls with it
 * (link_log.c): NULL for a program without them.
 *
 * @return The log, or NULL.
 */
const struct dfu_log *link_log(void);

#endif /* LINK_LINK_H */
