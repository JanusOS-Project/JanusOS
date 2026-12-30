/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The boot state: what JBM and JanusOS tell each other across a reset.
 *
 * JBM runs at every boot, as the second stage after the boot loader, and
 * starts JanusOS from RAM unless something is wrong; then it shows its recovery menu instead.
 * Two things it goes by do not belong in the flash, as they change at every boot: how many
 * boots in a row it started JanusOS without JanusOS saying it came up, and whether JanusOS
 * asked for the menu. They are one 32-bit word of retained memory, an RTC backup register on
 * the watch, which outlives a watchdog or a software reset but not a flat battery; then it
 * reads as nothing, no failures and no request, which is harmless:
 *
 *   bits 31..16  BOOT_STATE_MAGIC; any other value is a word nobody wrote, read as nothing
 *   bit  15      stay: a client was allowed into JBM here, on a watch JBM installs nothing on, so
 *                that JBM waits for the next one without an end (jbm/start/fallback.h). A JBM or
 *                JanusOS from before it writes 0 and does not look at it, which is harmless: JBM
 *                then waits for its time again, until a client is allowed once more
 *   bits 14..12  boots in a row the boot loader started from the table at 0x0, up to 7;
 *                before the takeover, JBM's starts in a row that did not come up; past the
 *                limit JBM goes back to what ran before it, which JBM itself asks for so too,
 *                where nothing else can write the flash (boot_state_set_from0())
 *   bits 11..9   trying: the slot fails are of (boot/record.h's enum boot_target), 7 for none
 *   bit  8       recovery: JanusOS asked for the recovery menu
 *   bits 7..0    fails, up to 255
 * A word of the first JBMs, bits 15..9 0, reads as trying JanusOS A: their only slot.
 *
 * The word is the devicetree's boot_state, a zephyr,retention area of 4 bytes in
 * a retained memory: the RTC backup registers on the watch.
 * Without one, as on mps2 but for the boot chain's tests, the calls return -ENODEV and nothing
 * counts.
 *
 * JBM, at every boot: a request is cleared and opens the menu; a slot whose
 * failures reached CONFIG_JANUS_BOOT_FAIL_LIMIT is given up, or the menu opened (boot/select.h);
 * otherwise one more failure of the slot it starts is counted before JanusOS starts, the count
 * of another slot dropped. JanusOS clears the failures once it is up (boot_state_up()), and sets
 * the request to reboot into the menu (boot_state_reboot_recovery()).
 */
#ifndef BOOT_STATE_H
#define BOOT_STATE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The high half of a boot state word somebody wrote. */
#define BOOT_STATE_MAGIC 0x4A53
/** The most fails the word keeps. */
#define BOOT_STATE_FAILS_MAX 255

/** The boot state. */
struct boot_state {
	/** Boots in a row JBM started JanusOS without it coming up. */
	uint8_t fails;
	/** JanusOS asked for the recovery menu. */
	bool recovery;
	/** The slot the fails are of, an enum boot_target; BOOT_TARGET_NONE (0xff) for none. */
	uint8_t trying;
	/** JBM's starts in a row that did not come up, up to 7, whatever table started them. */
	uint8_t from0;
	/** A client was allowed into JBM here, on a watch JBM installs nothing on: it stays. */
	bool stay;
};

/**
 * @brief Read the boot state.
 *
 * @param st Set to the state; to nothing when the word was never written.
 * @return 0, -ENODEV without the retained memory, or its error.
 */
int boot_state_get(struct boot_state *st);

/**
 * @brief Write the boot state.
 *
 * @param st The state.
 *
 * @return 0, -ENODEV without the retained memory, or its error.
 */
int boot_state_set(const struct boot_state *st);

/**
 * @brief Count one more start in from0, in the retained memory itself: for JBM, as soon as the
 * retained memory is up (PRE_KERNEL_1), before the retention area over it is. A word nobody
 * wrote is taken as nothing, as boot_state_get() takes it.
 *
 * @return from0 as counted, up to 7; -ENODEV without the retained memory, or its error.
 */
int boot_state_count_start(void);

/**
 * @brief Set from0, in the retained memory itself, as boot_state_count_start() counts it: 0 for
 * JBM up or leaving for what it starts; as many as the limit for JBM to go back at its next start,
 * as after so many that did not come up. The rest of the word is kept.
 *
 * @param count The count, up to 7.
 *
 * @return 0, -ENODEV without the retained memory, or its error.
 */
int boot_state_set_from0(uint8_t count);

/**
 * @brief from0 0 and stay as given, in one write, as boot_state_set_from0() makes it: for a client
 * allowed into JBM, and with false for JBM giving the watch back, in PRE_KERNEL_1 too.
 *
 * @param stay Whether JBM stays here from now on.
 *
 * @return 0, -ENODEV without the retained memory, or its error.
 */
int boot_state_clear_from0(bool stay);

/**
 * @brief Say JanusOS came up: no failures any more.
 *
 * @return How many failures were cleared, 0 for none, or as boot_state_set().
 */
int boot_state_up(void);

/**
 * @brief Ask JBM for its recovery menu, and reset the board.
 *
 * Returns only when the request could not be written, with the error; the board does not
 * reset then.
 *
 * @return boot_state_get()'s or boot_state_set()'s error.
 */
int boot_state_reboot_recovery(void);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_STATE_H */
