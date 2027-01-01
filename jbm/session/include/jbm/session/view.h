/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The session's view and answers: what the screen and the web page show, a snapshot of the
 * menu and of the job under way, and what the user taps or the page answers, back to the session.
 * The front (jbm/front/) only reads the one and gives the other.
 */
#ifndef JBM_SESSION_VIEW_H
#define JBM_SESSION_VIEW_H

#include <stdbool.h>
#include <stdint.h>

/**
 * What the screen shows, one at a time, numbered as the web page has them (remote.h): a number
 * no screen has any more, 1, 2, 4, 8, 12, 20, 23 and 24, is not given again.
 */
enum jbm_screen {
	/* What the start checks; with a why, that it waits for the web page */
	JBM_CHECKING = 0,
	JBM_BACKING_UP = 3,
	JBM_PREPARING = 5,
	JBM_WAITING,
	JBM_RECEIVING,
	JBM_VERIFYING = 9,
	JBM_TRYING,
	/* The menu, why it opened in why (recovery.h) */
	JBM_MENU,
	JBM_POWER_OFF = 13,
	JBM_ERROR,
	/*
	 * Restoring the watch's own firmware (restore.h), over the menu: asked to confirm, under
	 * way, refused for why, failed for why
	 */
	JBM_RESTORE_ASK,
	JBM_RESTORING,
	JBM_RESTORE_REFUSED,
	JBM_RESTORE_FAILED,
	/* Starting JBM's own update (self.h), on trial */
	JBM_TRYING_SELF,
	/* JBM's own update coming in (self.h), from the menu */
	JBM_RECEIVING_SELF = 21,
	/*
	 * Erasing where an image goes, before its first packet, over JBM_RECEIVING and
	 * JBM_RECEIVING_SELF: the blocks erased of all, done of total
	 */
	JBM_ERASING,
	/*
	 * Over any other: whether a client, a web page or an app, may use the watch
	 * (link/client.h), its number and until when
	 */
	JBM_CLIENT_ASK = 25,
};

/**
 * What the user can answer, on the screens that ask, numbered as the web page has them: 0 to 3
 * and 12 are no answer any more.
 */
enum jbm_answer {
	/* On the restore's screens; and Restart on the error screens, the restore's failed too */
	JBM_CANCEL = 4,
	JBM_RESTORE,
	/*
	 * The menu's: start JanusOS, restart, power off; and the web page's from it, installing
	 * JanusOS and backing up
	 */
	JBM_BOOT,
	JBM_INSTALL,
	JBM_BACKUP,
	JBM_REBOOT,
	JBM_SHUT_DOWN,
	/*
	 * The web page's: back to the menu, which stops what is under way, its Stop. It, the
	 * restart and powering off are taken on any screen but the restore's under way, at the
	 * first point it is safe to
	 */
	JBM_TO_MENU,
	/* Not the user's: a new JBM is coming (self.h), for the menu to take it in */
	JBM_SELF = 13,
	/* Nor this: a program is in RAM (ram.h), for the menu to start it */
	JBM_RAM,
	/*
	 * On JBM_CLIENT_ASK, and from the watch itself alone, its buttons or its keys: whoever
	 * could give them for the user from outside would let itself in. remote.c takes none from
	 * here on
	 */
	JBM_ALLOW,
	JBM_REFUSE,
};

/** What JBM's screen shows: the session's, the gui's to draw, the web page's to be sent. */
struct jbm_view {
	enum jbm_screen screen;
	/* Changes each time anything below does */
	uint32_t seq;
	int battery;
	bool charging;
	/* Of the step under way, 0 to 100; and on JBM_ERASING the blocks erased, done of total */
	int percent;
	unsigned int done, total;
	/* The install's screen under the restore's or the client's question, which show over it */
	enum jbm_screen below;
	/* On JBM_CLIENT_ASK: the number to compare, and osal_time_ms() when no answer is a no */
	uint32_t number, until_ms;
	/*
	 * On JBM_MENU: whether JanusOS can be started, whether it can be installed (not on a
	 * watch JBM does not know), and whether one is installed
	 */
	bool can_boot;
	bool can_install;
	bool installed;
	/*
	 * On JBM_MENU: the JanusOS installed is still being read back (session_look()), and whether
	 * it can be started is not known yet
	 */
	bool checking;
	/*
	 * On JBM_MENU: whether the takeover is begun (takeover_begun()), the watch's own firmware
	 * no longer to be restored: the menu has no restore of it
	 */
	bool taken_over;
	/*
	 * The flash is only read, its chip one the raw NAND does not know or with no flash
	 * device over it: the menu has nothing but the backup, the restore, unless the watch is
	 * taken over, the restart and, if can_power_off, powering off
	 */
	bool backup_only;
	/*
	 * Of those, a flash that cannot even be read, its chip's size not known: no backup and no
	 * restore either, the menu has the restart only
	 */
	bool no_backup;
	/*
	 * Whether the watch may be powered off (session_can_power_off()). If not, the menu has no
	 * such item, and session_answer() refuses it, whoever asks and on whatever screen
	 */
	bool can_power_off;
	/*
	 * On JBM_BACKING_UP and JBM_WAITING: whether the web page is connected, a client the user
	 * has allowed (link/client.h); and on JBM_BACKING_UP whether it has begun reading
	 */
	bool linked;
	bool started;
	/* On JBM_WAITING: why says why a package was refused */
	bool refused;
	/* What went wrong, on the screens that say */
	char why[64];
};

/**
 * @brief The view as it is now.
 *
 * @param v Where it goes.
 */
void session_view(struct jbm_view *v);

/**
 * @brief The user's answer to the screen that asks, the restore's, the install's or a client's.
 *
 * @param a The answer.
 */
void session_answer(enum jbm_answer a);

/**
 * @brief The menu's item: ask to confirm restoring the watch's own firmware, over the menu, until
 * it is confirmed or cancelled.
 */
void session_restore_ask(void);

#endif /* JBM_SESSION_VIEW_H */
