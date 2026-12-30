/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The keys that open the menu at power-on: the crown and the down key held together. They
 * are looked at from JBM's first moments, while what turned the watch on is still being told, to
 * the moment JBM decides what to start: held together at any time in between counts, so that a hand
 * that lets go as the motor runs has still asked for the menu. And, while a client asks to use the
 * watch, the same two held for a second, which let it in.
 */
#ifndef JBM_KEYS_H
#define JBM_KEYS_H

#include <stdbool.h>

/**
 * @brief Whether the crown is pressed now.
 *
 * @return true if it is.
 */
bool keys_crown(void);

/**
 * @brief Whether a client is asked about (link/client.h): while it is, both keys let go and then
 * held together for a second are the user's yes, JBM_ALLOW, which the motor confirms.
 *
 * @param asked Whether one is, from now on.
 */
void keys_client(bool asked);

/** @brief Wait for the keys' first state to come in; it is kept from JBM's start on. */
void keys_watch(void);

/**
 * @brief Whether both were held together since keys_watch(), or are now; no longer looked at after.
 *
 * @return true if they were.
 */
bool keys_menu(void);

#endif /* JBM_KEYS_H */
