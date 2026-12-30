/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Pairing with a phone, the link's side of it: Bluetooth asks, somebody shows the number and
 * answers. The link knows no screen, no topic and no flash: whoever has those gives it the calls
 * below (services/phone). Only with CONFIG_JANUS_COMPANION.
 *
 * Only LE Secure Connections with the numbers compared will do, and only with a bond; a phone that
 * offers less is refused without a word to anybody. The watch never begins a pairing. It
 * remembers CONFIG_JANUS_COMPANION_PHONES phones: one more takes the place of the one paired
 * with longest ago, and only once its own pairing is done.
 */
#ifndef LINK_PAIRING_H
#define LINK_PAIRING_H

#include <stdbool.h>
#include <stdint.h>

/** How long after the number both users have. Bluetooth itself gives up after 30 s, in silence. */
#define LINK_PAIRING_MS 29000
/** How long after a pairing is over no other can begin: for the user to see how it went. */
#define LINK_PAIRING_REST_MS 3000

/** @brief What the link asks for, on its threads and Bluetooth's: return soon, but for restore. */
struct link_pairing_ops {
	/**
	 * Bluetooth is up, and nobody can connect yet: have Zephyr's settings under "bt" loaded,
	 * and wait for it. On link_start()'s thread.
	 */
	void (*restore)(void *user);
	/** Two users compare number, 0 to 999999, with the phone's: link_pairing_reply(). */
	void (*ask)(uint32_t number, void *user);
	/** What was asked about is over, and paired is whether the phone is known now. */
	void (*over)(bool paired, void *user);
	/**
	 * link_pairing_forget() is done: no phone is known, none is connected with a bond, and the
	 * deletion is with Zephyr's settings.
	 */
	void (*forgotten)(void *user);
};

/**
 * @brief Say who is asked, for good. Before link_start(); without it every pairing is refused.
 * @param ops What to call; kept.
 * @param user For ops.
 */
void link_pairing_set(const struct link_pairing_ops *ops, void *user);

/**
 * @brief The answer to ask(number). From any thread; over() follows.
 * @param number What ask() had.
 * @param accept Whether the numbers are the same.
 * @return false, and nothing is done, if this number is not what is asked now: a yes to a question
 *         that is over must not answer the next one.
 */
bool link_pairing_reply(uint32_t number, bool accept);

/**
 * @brief Forget every phone, the connected one told first (LINK_FORGOTTEN, link/endpoint.h), which
 * takes a second at most. From any thread; forgotten() follows, once for all asked meanwhile.
 * @return false, and nothing is done, if the link is not up.
 */
bool link_pairing_forget(void);

#endif /* LINK_PAIRING_H */
