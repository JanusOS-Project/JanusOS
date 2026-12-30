/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Between the session's files: the view and the answers (view.c), the menu with the jobs it
 * runs (menu.c) and the restore's thread (restore_thread.c). One lock, the view's, is also the
 * link's side of a package's (menu.c): whether one may come is read with the screen shown.
 */
#ifndef JBM_SESSION_INTERNAL_H
#define JBM_SESSION_INTERNAL_H

#include "jbm/session/session.h"

#include "link/link.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* How often an answer is looked for while the link may also bring something */
#define POLL_MS 200u

extern osal_mutex_t session_lock;

/* The restore's state, under session_lock (view.c) */
enum restore_state {
	RESTORE_NONE,
	RESTORE_ASKED,
	RESTORE_RUNNING,
};

/* The view.c side */

/* The lock and the answers' semaphores: 0, or -ENOMEM */
int view_init(void);

/*
 * A screen of the session's, percent and why, refused whether why says why a package was: the
 * count of its blocks cleared, but while an erase runs, which owns it (view_erased())
 */
void put_view(enum jbm_screen screen, int percent, const char *why, bool refused);
void set_view(enum jbm_screen screen, int percent, const char *why);
void show(enum jbm_screen screen);
/*
 * A screen the link moves the percent of, at the percent it has moved already: the package's
 * start sets it to 0, and its first packets may come in before the screen is up
 */
void show_moving(enum jbm_screen screen);
/*
 * Whether the web page is connected, a client that the user has allowed, into the view; said in
 * the log as it changes
 */
bool view_linked(void);
/* The view's percent, from the link's thread; the same under session_lock */
void view_percent(int percent);
void view_percent_locked(int percent);
/* An erase under way where an image goes, done of total blocks; 0 of 0 once it ended */
void view_erased(uint32_t done, uint32_t total);
/* On JBM_BACKING_UP: the web page has begun reading */
void view_started(void);
/* The menu's items, as struct jbm_view has them */
void view_menu(bool can_install, bool installed, bool taken_over);
/* Of them, starting JanusOS: whether it is still being read back, and whether it can be started */
void view_look(bool checking, bool can_boot);
void view_backup_only(bool no_backup);
/* Whether the flash is only read (session_backup_only()) */
bool view_read_only(void);
/* Under session_lock: the screen shown, the restore's aside */
enum jbm_screen view_screen_locked(void);
/* Under session_lock: the battery as the view last had it */
void view_battery_locked(int *pct, bool *plugged);
/* The restore's screen and why, st its state */
void view_restore(enum restore_state st, enum jbm_screen screen, const char *why);
/* Under session_lock: the restore's state */
enum restore_state view_restore_state_locked(void);

/*
 * The wait of a JBM's thread for what may take long, an answer or the link: idle the
 * while, for the watchdog (osal/wdog.h), and watched again after
 */
int wait_for(osal_sem_t sem, uint32_t ms);
/* Drop an answer given to an earlier screen; the restart, powering off and the menu are kept */
void forget_answer(void);
/*
 * Up to ms for the screen's answer: true with it in *a, false if none came; a restart, powering
 * off or the menu wakes it too, for take_control()
 */
bool answered(uint32_t ms, enum jbm_answer *a);
/* Up to ms for an answer, left for answered() to take */
void wait_answered(uint32_t ms);
/* The restart, powering off or the menu asked for since the last look, taken; 0 for none */
enum jbm_answer take_control(void);
/* The restore's thread's wait for it to be confirmed, or, failed, for the restart */
void restore_wait_go(void);

/* The battery read again, but only if it was a while ago: for the waits that poll */
bool poll_battery(int *pct, bool *plugged);
/*
 * Whether a write or a backup may begin now, as pct and plugged say (power_ok()): NULL, or why
 * not, into buf, for the menu or the restore to say
 */
const char *power_why(int pct, bool plugged, char *buf, size_t size);
/* The same, the battery read now; NULL on a watch JBM does not know, which no write begins on */
const char *power_refused(void);
/* Whether JBM does not know the watch */
bool view_unknown(void);
/* The model, once told: false before; and telling it, session_watch()'s half */
bool view_model(enum model *m);
void view_watch(enum model m);

/* The menu.c side */

/*
 * Restart the watch: the change to the flash under way, the page written or the block erased,
 * done first, and no other begun (region_stop())
 */
_Noreturn void restart(enum link_next next);

#endif /* JBM_SESSION_INTERNAL_H */
