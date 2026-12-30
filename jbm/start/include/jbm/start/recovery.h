/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Whether JBM starts JanusOS without a word, or opens its menu: it runs first on every boot,
 * as the watch's second stage, and stays silent, the screen and Bluetooth off, unless one of seven
 * things holds, looked at in this order; then the menu opens:
 *
 *   f  the watch started from its table at 0x0, the backup neither read nor written again
 *      (takeover.h)
 *   d  JanusOS asked for the menu, through the boot state
 *   g  this JBM was loaded into RAM from the web page, by another (jbm/jobs/ram.h): whoever sent it
 *      is there for its menu
 *   a  the crown and the down key were held together at power-on (keys.h)
 *   b  JanusOS did not come up the last CONFIG_JANUS_BOOT_FAIL_LIMIT times it was started: the
 *      confirmed one, or each of those on trial in turn (boot/select.h)
 *   e  there is no JanusOS yet, as on a watch an update of the watch's own firmware just sent it to
 *   c  the JanusOS to start is not what was received
 *
 * What JanusOS asked for and how many starts in a row failed, and of which slot, are in the
 * boot state, which outlasts a reset (boot/state.h): JBM counts a start up before it,
 * JanusOS clears the count once it is up.
 */
#ifndef JBM_RECOVERY_H
#define JBM_RECOVERY_H

#include <stdbool.h>
#include <stdint.h>

/** Why JBM does not start JanusOS: RECOVERY_NONE when it does. */
enum recovery_reason {
	RECOVERY_NONE,
	RECOVERY_TABLES,
	RECOVERY_ASKED,
	RECOVERY_LOADED,
	RECOVERY_KEYS,
	RECOVERY_INSTALL,
	RECOVERY_DAMAGED,
	RECOVERY_FAILED,
};

/** What JBM finds at power-on. */
struct recovery_in {
	/* The takeover's backup table left not reading (f) */
	bool tables;
	/* The boot state's request (d) */
	bool asked;
	/* This JBM loaded into RAM from the web page, by another, for its menu (g) */
	bool loaded;
	/* The crown and the down key held together (a) */
	bool keys;
	/* JanusOS failed as often as it may: none left to start, of those received (b) */
	bool failing;
	/* The boot record has a JanusOS to start, received and read back (e) */
	bool image_ok;
	/* That JanusOS reads back as received; it matters only where nothing before it holds (c) */
	bool intact;
};

/**
 * @brief The first of the seven that holds, or RECOVERY_NONE: see the top of the file.
 *
 * @param in What the start found.
 *
 * @return The reason the menu opens, or RECOVERY_NONE.
 */
enum recovery_reason recovery_decide(const struct recovery_in *in);

/**
 * @brief The reason's word in JBM's lines, "JBM: menu: KEY", for the tests.
 *
 * @param r The reason.
 *
 * @return The word.
 */
const char *recovery_key(enum recovery_reason r);

/**
 * @brief What the menu's first line says, for a reason that opens it.
 *
 * @param r The reason.
 *
 * @return The text.
 */
const char *recovery_why(enum recovery_reason r);

#endif /* JBM_RECOVERY_H */
