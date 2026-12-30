/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Letting a client of the serial service in, the link's side of it: a web page or an app
 * asks (docs/architecture/link-session.md), somebody shows the number and answers. As with a
 * phone's pairing (link/pairing.h) the link knows no screen: whoever has one gives it the calls
 * below.
 */
#ifndef LINK_CLIENT_H
#define LINK_CLIENT_H

#include "dfu/session.h"

#include <stdbool.h>
#include <stdint.h>

/** How long after the number the watch's user has to answer, in ms */
#define LINK_CLIENT_MS DFU_SESSION_ASK_MS

/** @brief What the link asks for, on its thread: return soon. */
struct link_client_ops {
	/**
	 * The watch's user compares number, 0 to 999999 and shown in six digits, with the other
	 * screen's: link_client_reply(). who is DFU_SESSION_PAGE, DFU_SESSION_APP or anything
	 * else, as the client says, for the words only.
	 */
	void (*ask)(uint32_t number, uint8_t who, void *user);
	/**
	 * What was asked about is over: allowed, or refused, not answered in time, or the client
	 * has gone.
	 */
	void (*over)(bool allowed, void *user);
	/** The client there is may use the watch from now on, or has gone. May be NULL. */
	void (*trusted)(bool trusted, void *user);
};

/**
 * @brief Say who is asked, for good. Before link_start(); without it no new client is let in.
 * @param ops What to call; kept.
 * @param user For ops.
 */
void link_client_set(const struct link_client_ops *ops, void *user);

/**
 * @brief The answer to ask(number). From any thread; over() follows.
 * @param number What ask() had.
 * @param allow Whether the client may use the watch.
 * @return false, and nothing is done, if this number is not what is asked now: a yes to a question
 *         that is over must not answer the next one.
 */
bool link_client_reply(uint32_t number, bool allow);

/**
 * @brief Whether a client is there that the watch's user has allowed. From any thread.
 * @return true if one is.
 */
bool link_client_trusted(void);

/**
 * @brief Say how the program finds out whether the watch's other one, JBM or JanusOS, is at another
 * Bluetooth address, for a client to know that it has to look for the watch again. Before
 * link_start(); without it the other one is at the same address.
 *
 * A phone that has a bond comes back to an address by itself, and would take JBM, which knows no
 * bond, for a watch that has lost it. So JBM leaves the watch's address alone while there is one.
 * With CONFIG_JANUS_LINK_NEW_ADDRESS the answer is always yes, and nobody is asked.
 *
 * @param moves Whether a phone has a bond with the watch, as far as the program can know. Called
 *              under the link's lock: return at once.
 */
void link_moves_set(bool (*moves)(void));

#ifdef CONFIG_JANUS_LINK_SECOND_ADDRESS
/**
 * @brief JBM's: which of the two addresses to take where JanusOS has not said, as after a crash or
 * with JBM opened by the keys. Before link_start().
 * @param second Whether a phone may have a bond with the watch: the second one then.
 */
void link_second_address(bool second);
#else
static inline void link_second_address(bool second)
{
	(void)second;
}
#endif

#endif /* LINK_CLIENT_H */
