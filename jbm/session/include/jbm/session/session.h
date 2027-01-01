/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM's session, once the start has decided to open the menu: the user picks what comes
 * next, from it or the web page. Installing JanusOS, updating JBM and backing the flash up come
 * from the web page, whose answers JBM takes as its buttons' (jbm/front/remote.h); their screens
 * have no buttons, the page alone leaves them for the menu, which stops what is under way. Each
 * begins only on the charger with the battery at CONFIG_JBM_BATTERY_MIN, else the menu says why,
 * and goes on to its end, the charger unplugged or not; the web page lost or a package that fails
 * ends it, back in the menu, which says why.
 *
 * An install goes into the JanusOS slot not in use, A or B (jbm/jobs/install.h); where it starts
 * is what the boot record says of that slot (boot/record.h), so that after a power cut at any
 * moment the menu's install goes on from a step before or at the one it was in:
 *
 *   nothing yet    take the watch over if it is not yet, in one go (takeover.h), record the
 *                  slot PREPARED; a takeover cut is finished at the next start, before all
 *                  else, and the install goes on to wait for JanusOS
 *   prepared       wait for JanusOS, for as long as the web page is there; receive it into
 *                  the slot and /sys, read it back, record IMAGE_OK
 *   image ok       start it from RAM, on trial (the start's)
 *
 * The restore of the watch's own firmware runs on a thread of its own (session_restore_run()),
 * the install's waiting in the menu: once confirmed and checked, it stops the install's changes to
 * the flash (region_stop()), writes the backup table and restarts the watch.
 *
 * The restart asked for anywhere but in the menu is done where it is asked, at a point safe to,
 * through the guard (power_restart()); a failure nothing can go on from stays on its screen
 * until then (session_fail()). The menu's own ends come back to the start, which acts on them
 * (session_run()).
 */
#ifndef JBM_SESSION_SESSION_H
#define JBM_SESSION_SESSION_H

#include "jbm/session/view.h"
#include "jbm/watch/model.h"

#include "boot/record.h"
#include "dfu/dfu.h"

#include <stdbool.h>
#include <stdint.h>

/** How the session ended, for the start to act on. */
enum session_end {
	/* Restart the watch: the flash's changes stopped, the link too */
	SESSION_RESTART,
	/* Power it off: the same, JBM_POWER_OFF on the screen */
	SESSION_POWER_OFF,
	/* Start JanusOS of the slot given, the link stopped, JBM_TRYING on the screen */
	SESSION_START_JANUS,
	/* Start the program loaded into RAM (ram.h), the same */
	SESSION_START_RAM,
};

/** How the session ended, and what with: session_run()'s and session_backup_only()'s. */
struct session_result {
	enum session_end end;
	/* For SESSION_START_JANUS: the slot, and its program as the record has it */
	uint8_t slot;
	struct boot_rec_image code;
};

/** What the start found, for the menu. */
struct session_in {
	/* The boot record, as the start last read it */
	const struct boot_rec_state *rec;
	/* Why the menu opens, for it to say */
	const char *why;
	/*
	 * Why the way back was not taken at this start, for it to say instead on a watch not taken
	 * over; NULL if it was not to be
	 */
	const char *not_back;
	/*
	 * Whether JBM knows the watch: on one it does not, neither starting JanusOS nor installing
	 * it is offered
	 */
	bool known;
	/* A takeover cut short at the last start: the install goes on with it first */
	bool resume;
};

/**
 * @brief The session's locks: before anything else of it, the view read by the gui thread among it.
 *
 * @return 0, or a negative errno: out of memory.
 */
int session_init(void);

/**
 * @brief The menu, until the user picks what ends it: restarting, powering off, starting JanusOS or
 * a program in RAM. On a watch still to take over, installing takes it over first. The menu opens
 * at once, and starting JanusOS is offered once it is read back whole: session_find(), before.
 *
 * @param in What the start found.
 *
 * @return How it ended.
 */
struct session_result session_run(const struct session_in *in);

/**
 * @brief The flash is only read, no flash device over it: a menu with the backup, which reads the
 * chip past the flash device (backup.h), the restore of the watch's own firmware, unless the watch
 * is taken over, the restart and, where session_can_power_off() was told, powering off, and nothing
 * else; without the backup and the restore if the chip cannot even be read (readable false). The
 * watch is one JBM does not know: no package is taken. The restore writes nothing here: it asks for
 * JBM's way back at the next start (restore_thread.c).
 *
 * @param readable Whether the chip can be read, for the backup.
 * @param not_back Why the way back was not taken at this start, for the menu to say; NULL if it was
 *                 not to be.
 *
 * @return How it ended: never by starting a program.
 */
struct session_result session_backup_only(bool readable, const char *not_back);

/**
 * @brief Nothing can go on: say so, and stay until the user restarts the watch, from the screen or
 * the web page, whose menu restarts into the menu.
 *
 * @param what What failed, for the screen.
 * @param rc   Its error, for the log.
 */
_Noreturn void session_fail(const char *what, int rc);

/**
 * @brief A screen of the start's, Checking or Starting JanusOS.
 *
 * @param screen The screen.
 */
void session_show(enum jbm_screen screen);

/** @brief The start's again, all it checks done: the web page asked for, which it waits for. */
void session_ask_page(void);

/**
 * @brief Ask whether a client may use the watch, over whatever is shown, until
 * session_client_over(): the user's answer goes to the link (link_client_reply()).
 *
 * @param number What to compare with the other screen's.
 * @param ms     How long there is for an answer.
 */
void session_client_ask(uint32_t number, uint32_t ms);

/** @brief The question is over, however it ended: what was shown before is back. */
void session_client_over(void);

/**
 * @brief Read the battery into the view: whether a write may begin now (power_ok())
 *
 * @param pct     Set to the charge, in percent.
 * @param plugged Set to whether the charger is plugged in.
 *
 * @return true if a write may begin.
 */
bool session_battery(int *pct, bool *plugged);

/**
 * @brief The model told, for the restore's checks, and what the web page is told of the watch, for
 * the packages' (dfu_set_device_info())
 *
 * @param m    The model.
 * @param info What the web page is told; copied.
 */
void session_watch(enum model m, const struct dfu_device_info *info);

/** @brief A watch JBM does not know: no package is taken from now on, whenever it comes. */
void session_unknown(void);

/**
 * @brief The watch may be powered off, as its crown and its charger are known to turn it on again:
 * told before the link starts and the menu opens. Where it is not told, the menu does not offer it
 * and whoever asks is refused (struct jbm_view's can_power_off).
 */
void session_can_power_off(void);

/**
 * @brief The link's sink, for link_start(): JanusOS's, JBM's own and a program for RAM.
 *
 * @return The sink, the session's for as long as JBM runs.
 */
const struct dfu_sink *session_sink(void);

/**
 * @brief Whether a slot's JanusOS, as rec has it, is still in the flash as it came in:
 * JBM_VERIFYING on the screen meanwhile.
 *
 * @param rec  The boot record.
 * @param slot The slot.
 *
 * @return true if it reads back as it came in.
 */
bool session_still_there(const struct boot_rec_state *rec, uint8_t slot);

/**
 * @brief Look for the JanusOS the menu starts: the record's choice, the failed starts of before
 * aside, if it is whole, else the other slot's if that is. Reading them back takes seconds:
 * session_look() does it a piece at a time, called while nothing else is to be done, by the menu
 * itself and by the start as it waits for the web page. Not on a watch JBM does not know, which
 * starts none, nor before an install gone on with (struct session_in's resume), which has the
 * search begun after it.
 *
 * @param rec The boot record.
 */
void session_find(const struct boot_rec_state *rec);

/**
 * @brief The next piece of session_find()'s, some milliseconds of the flash. The caller lets the
 * threads below its own run between two.
 *
 * @return true if there is more to read.
 */
bool session_look(void);

/**
 * @brief The restore's thread, the start's to create, above the session's own.
 *
 * @param arg Not used.
 */
void session_restore_run(void *arg);

#endif /* JBM_SESSION_SESSION_H */
