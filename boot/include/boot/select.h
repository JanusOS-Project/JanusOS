/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Which JanusOS to start, by the boot record and the boot state.
 *
 * The rule: the recovery menu if JanusOS asked for it; else, of JanusOS's two slots, the image that
 * is in and checked and not given up whose PREPARED is the latest, on trial if it has not confirmed
 * itself; an image on trial that has failed CONFIG_JANUS_BOOT_FAIL_LIMIT starts in a row is given
 * up (ABANDONED, for the caller to write) and the next one is taken; a confirmed one that has
 * failed as many starts opens the menu instead, given up never; with none left, the menu.
 *
 * A start that fails is counted in the boot state (boot/state.h), against the slot it was of:
 * the count of another slot is not this one's.
 *
 * /sys is one partition: the image of it that came with a slot's JanusOS is there only while no
 * later JanusOS brought another. A slot whose JanusOS came with a /sys that a later install
 * overwrote with another image, given up or not, is not started; one whose JanusOS came
 * without one goes with whatever /sys is there. JanusOS's own update records the /sys it runs
 * with as the new slot's, the same image (main/ota.h), as does JBM's install of
 * JanusOS's program alone.
 */
#ifndef BOOT_SELECT_H
#define BOOT_SELECT_H

#include "boot/record.h"
#include "boot/state.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Why the menu, when it is what to do. */
enum boot_menu_why {
	/** JanusOS asked for it (boot/state.h). */
	BOOT_MENU_ASKED = 1,
	/** No image to start: nothing installed, or all given up. */
	BOOT_MENU_NONE,
	/** The confirmed image failed as many starts in a row as it may. */
	BOOT_MENU_FAILING,
};

/** What to do at this boot. */
struct boot_pick {
	/** BOOT_TARGET_JANUS_A or _B to start, BOOT_TARGET_NONE for the menu. */
	uint8_t start;
	/** The one to start has not confirmed itself: a trial, its failures counted. */
	bool trial;
	/** For the menu: why. */
	enum boot_menu_why why;
	/** A slot to write ABANDONED for first, BOOT_TARGET_NONE for none. */
	uint8_t abandon;
};

/**
 * @brief Choose what to start.
 *
 * @param rec The boot record, as boot_rec_scan() read it.
 * @param bs The boot state: the request for the menu, the failures and the slot they are of.
 * @param limit The starts in a row a slot may fail, CONFIG_JANUS_BOOT_FAIL_LIMIT.
 * @param pick Filled in.
 */
void boot_select(const struct boot_rec_state *rec, const struct boot_state *bs, unsigned int limit,
		 struct boot_pick *pick);

/**
 * @brief The slot whose JanusOS brought the /sys there now: the latest in that brought one.
 *
 * @param rec The boot record, as boot_rec_scan() read it.
 * @return BOOT_TARGET_JANUS_A or _B, BOOT_TARGET_NONE if none brought one.
 */
uint8_t boot_sys_owner(const struct boot_rec_state *rec);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_SELECT_H */
