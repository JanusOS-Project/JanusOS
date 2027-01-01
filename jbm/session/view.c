// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The session's view and answers, see view.h: the screen the session shows, the restore's over
 * it, whether a client may use the watch over both, and the answers the screen and the web page
 * give, for the session's threads to wait on.
 */
#include "session_internal.h"

#include "jbm/guard/battery.h"

#include "link/client.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* How often the battery is read again while a screen waits */
#define BATTERY_POLL_MS 2000u

osal_mutex_t session_lock;
/* The battery not read yet: the screen leaves its line empty, not 0% (ui.c) */
static struct jbm_view s_view = { .battery = -1 };
/* An answer, for the session's thread to wait on */
static osal_sem_t s_answered;
static enum jbm_answer s_answer;
/*
 * The restart, powering off or the menu, asked for on any screen, under session_lock: kept until
 * a wait acts on it (take_control()); 0 for none
 */
static enum jbm_answer s_control;
/* The link erasing where an image goes, before its first packet: JBM_ERASING over the screen */
static bool s_erasing;
/* A watch JBM does not know: no package is taken, whenever it comes */
static bool s_unknown;
/* A client is asked about, with this number, until then: JBM_CLIENT_ASK over the screen */
static bool s_client;
static uint32_t s_client_number, s_client_until;

/*
 * The restore, under session_lock: its screen, and why, shown over the session's while it waits
 * for an answer (to confirm it, or that it was refused) or once it runs, for good. The model,
 * once told, for its checks.
 */
static enum restore_state s_restore;
static enum jbm_screen s_restore_screen;
static char s_restore_why[64];
/* The restore confirmed; and, once it failed, the restart asked for */
static osal_sem_t s_restore_go;
static bool s_detected;
static enum model s_model;

/*
 * The restore's confirm, over the menu, goes once the screen below is not the menu any more
 */
void put_view(enum jbm_screen screen, int percent, const char *why, bool refused)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_view.screen = screen;
	s_view.percent = percent;
	if (!s_erasing) {
		s_view.done = 0;
		s_view.total = 0;
	}
	s_view.started = false;
	s_view.refused = refused;
	snprintf(s_view.why, sizeof(s_view.why), "%s", why ? why : "");
	if (s_restore == RESTORE_ASKED && screen != JBM_MENU) {
		LOG_INF("the restore's question dropped, the menu left");
		s_restore = RESTORE_NONE;
	}
	s_view.seq++;
	osal_mutex_unlock(session_lock);
}

void set_view(enum jbm_screen screen, int percent, const char *why)
{
	put_view(screen, percent, why, false);
}

bool view_linked(void)
{
	bool linked = link_client_trusted();

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	if (s_view.linked != linked) {
		s_view.linked = linked;
		s_view.seq++;
		LOG_INF("the web page is %s", linked ? "connected" : "not connected");
	}
	osal_mutex_unlock(session_lock);
	return linked;
}

void show(enum jbm_screen screen)
{
	set_view(screen, 0, NULL);
}

void session_show(enum jbm_screen screen)
{
	show(screen);
}

void session_ask_page(void)
{
	set_view(JBM_CHECKING, 0, "Connect to the watch from the web page on your phone.");
}

void show_moving(enum jbm_screen screen)
{
	int pct;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	pct = s_view.percent;
	osal_mutex_unlock(session_lock);
	set_view(screen, pct, NULL);
}

void view_percent_locked(int percent)
{
	s_view.percent = percent;
	s_view.seq++;
}

void view_percent(int percent)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	view_percent_locked(percent);
	osal_mutex_unlock(session_lock);
}

void view_erased(uint32_t done, uint32_t total)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_erasing = total != 0;
	s_view.done = done;
	s_view.total = total;
	s_view.seq++;
	osal_mutex_unlock(session_lock);
}

void view_started(void)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_view.started = true;
	s_view.seq++;
	osal_mutex_unlock(session_lock);
}

void view_menu(bool can_install, bool installed, bool taken_over)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_view.can_install = can_install;
	s_view.installed = installed;
	s_view.taken_over = taken_over;
	osal_mutex_unlock(session_lock);
}

void view_look(bool checking, bool can_boot)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	if (s_view.checking != checking || s_view.can_boot != can_boot) {
		s_view.checking = checking;
		s_view.can_boot = can_boot;
		s_view.seq++;
	}
	osal_mutex_unlock(session_lock);
}

void view_backup_only(bool no_backup)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_view.backup_only = true;
	s_view.no_backup = no_backup;
	osal_mutex_unlock(session_lock);
}

bool view_read_only(void)
{
	bool read_only;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	read_only = s_view.backup_only;
	osal_mutex_unlock(session_lock);
	return read_only;
}

enum jbm_screen view_screen_locked(void)
{
	return s_view.screen;
}

void view_battery_locked(int *pct, bool *plugged)
{
	*pct = s_view.battery;
	*plugged = s_view.charging;
}

void session_view(struct jbm_view *v)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	*v = s_view;
	v->below = s_view.screen;
	if (s_restore != RESTORE_NONE) {
		v->screen = s_restore_screen;
		v->percent = 0;
		snprintf(v->why, sizeof(v->why), "%s", s_restore_why);
	} else if (s_erasing &&
		   (s_view.screen == JBM_RECEIVING || s_view.screen == JBM_RECEIVING_SELF)) {
		v->screen = JBM_ERASING;
	}
	if (s_client) {
		v->screen = JBM_CLIENT_ASK;
		v->number = s_client_number;
		v->until_ms = s_client_until;
	}
	osal_mutex_unlock(session_lock);
}

void session_client_ask(uint32_t number, uint32_t ms)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_client = true;
	s_client_number = number;
	s_client_until = osal_time_ms() + ms;
	s_view.seq++;
	osal_mutex_unlock(session_lock);
}

void session_client_over(void)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_client = false;
	s_view.seq++;
	osal_mutex_unlock(session_lock);
}

/* The link has the last word: an answer to a question that is over is none */
static void answer_client(bool allow)
{
	bool asked;
	uint32_t number;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	asked = s_client;
	number = s_client_number;
	osal_mutex_unlock(session_lock);
	if (asked && link_client_reply(number, allow))
		LOG_INF("the client is %s on the watch", allow ? "allowed" : "refused");
}

/* The restore's screen, under session_lock */
static void restore_view(enum restore_state st, enum jbm_screen screen, const char *why)
{
	s_restore = st;
	s_restore_screen = screen;
	snprintf(s_restore_why, sizeof(s_restore_why), "%s", why ? why : "");
	s_view.seq++;
}

void view_restore(enum restore_state st, enum jbm_screen screen, const char *why)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	restore_view(st, screen, why);
	osal_mutex_unlock(session_lock);
}

enum restore_state view_restore_state_locked(void)
{
	return s_restore;
}

void session_restore_ask(void)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	/* Not of a flash that does not read, nor of a watch taken over: neither has a way back */
	if (s_restore == RESTORE_NONE && !s_view.no_backup && !s_view.taken_over &&
	    s_view.screen == JBM_MENU)
		restore_view(RESTORE_ASKED, JBM_RESTORE_ASK, NULL);
	osal_mutex_unlock(session_lock);
}

/*
 * Powering off asked for on a watch that might not turn on again, under session_lock: why not, in
 * the log and on the menu, as what was tried last. Nothing else changes, a job under way goes on
 */
static void refuse_power_off(void)
{
	LOG_WRN("power off refused: the watch might not turn on again");
	if (s_view.screen != JBM_MENU)
		return;
	snprintf(s_view.why, sizeof(s_view.why),
		 "Not powered off: this watch might not turn on again.");
	s_view.seq++;
}

/*
 * An answer, the screen's or the web page's. A client's question takes its own, the watch's
 * alone, and changes nothing below it. Powering off a watch that may not be is refused here, where
 * every way of asking for it comes through. The restore's screens take their own, Restore
 * and Cancel; any other goes to the screen below, which the restore's question hid, the
 * question dropped. Under way, the restore takes none; failed, only Restart. The restart,
 * powering off and the menu are kept apart, for whichever wait comes first to act on them. Of
 * the others, the first is kept until taken or forgotten, any after it dropped.
 */
void session_answer(enum jbm_answer a)
{
	bool control = a == JBM_REBOOT || a == JBM_SHUT_DOWN || a == JBM_TO_MENU;
	bool go = false, own = false;

	if (a == JBM_ALLOW || a == JBM_REFUSE) {
		answer_client(a == JBM_ALLOW);
		return;
	}
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	if (a == JBM_SHUT_DOWN && !s_view.can_power_off) {
		refuse_power_off();
		osal_mutex_unlock(session_lock);
		return;
	}
	if (s_restore == RESTORE_RUNNING) {
		go = a == JBM_REBOOT && s_restore_screen == JBM_RESTORE_FAILED;
		osal_mutex_unlock(session_lock);
		if (go)
			osal_sem_post(s_restore_go);
		return;
	}
	if (s_restore == RESTORE_ASKED) {
		go = a == JBM_RESTORE && s_restore_screen == JBM_RESTORE_ASK;
		own = a == JBM_RESTORE || a == JBM_CANCEL;
		if (go)
			restore_view(RESTORE_RUNNING, JBM_RESTORING, NULL);
		else
			restore_view(RESTORE_NONE, JBM_RESTORE_ASK, NULL);
	}
	if (!own && control) {
		s_control = a;
	} else if (!own && s_answer != 0) {
		/*
		 * The first one counts: the web page's and a tap in the one look, the later dropped
		 */
		LOG_INF("answer %d dropped: %d came first", (int)a, (int)s_answer);
		own = true;
	} else if (!own) {
		s_answer = a;
	}
	osal_mutex_unlock(session_lock);
	if (go)
		osal_sem_post(s_restore_go);
	if (!own)
		osal_sem_post(s_answered);
}

int wait_for(osal_sem_t sem, uint32_t ms)
{
	int rc;

	osal_wdog_idle();
	rc = osal_sem_wait(sem, ms);
	osal_wdog_feed();
	return rc;
}

void forget_answer(void)
{
	while (osal_sem_wait(s_answered, OSAL_NO_WAIT) == OSAL_OK)
		;
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_answer = 0;
	osal_mutex_unlock(session_lock);
}

bool answered(uint32_t ms, enum jbm_answer *a)
{
	if (wait_for(s_answered, ms) != OSAL_OK)
		return false;
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	*a = s_answer;
	s_answer = 0;
	osal_mutex_unlock(session_lock);
	if (*a == 0)
		return false;
	LOG_INF("answered %d", (int)*a);
	return true;
}

void wait_answered(uint32_t ms)
{
	wait_for(s_answered, ms);
}

enum jbm_answer take_control(void)
{
	enum jbm_answer c;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	c = s_control;
	s_control = 0;
	osal_mutex_unlock(session_lock);
	if (c != 0)
		LOG_INF("answered %d", (int)c);
	return c;
}

void restore_wait_go(void)
{
	wait_for(s_restore_go, OSAL_WAIT_FOREVER);
}

bool session_battery(int *pct, bool *plugged)
{
	bool ok = power_ok(pct, plugged);

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	if (s_view.battery != *pct || s_view.charging != *plugged) {
		s_view.battery = *pct;
		s_view.charging = *plugged;
		s_view.seq++;
	}
	osal_mutex_unlock(session_lock);
	return ok;
}

bool poll_battery(int *pct, bool *plugged)
{
	static uint32_t read_at;
	static bool read, ok, last_plugged;
	static int last_pct;

	if (!read || osal_time_ms() - read_at >= BATTERY_POLL_MS) {
		ok = session_battery(&last_pct, &last_plugged);
		read_at = osal_time_ms();
		read = true;
	}
	*pct = last_pct;
	*plugged = last_plugged;
	return ok;
}

const char *power_why(int pct, bool plugged, char *buf, size_t size)
{
	if (plugged && pct >= CONFIG_JBM_BATTERY_MIN)
		return NULL;
	LOG_WRN("battery %d%%, %s: refused, needs the charger and %d%%", pct,
		plugged ? "on the charger" : "off the charger", CONFIG_JBM_BATTERY_MIN);
	if (!plugged)
		snprintf(buf, size, "Put the watch on its charger first.");
	else if (pct < 0)
		snprintf(buf, size, "The battery does not read: nothing begun.");
	else
		snprintf(buf, size, "The battery is at %d%%: let it charge to %d%% first.", pct,
			 CONFIG_JBM_BATTERY_MIN);
	return buf;
}

const char *power_refused(void)
{
	static char why[sizeof(s_view.why)];
	bool plugged;
	int pct;

	session_battery(&pct, &plugged);
	/* On a watch it does not know nothing begun writes the flash, whatever the battery */
	if (view_unknown())
		return NULL;
	return power_why(pct, plugged, why, sizeof(why));
}

void session_unknown(void)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_unknown = true;
	osal_mutex_unlock(session_lock);
}

void session_can_power_off(void)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_view.can_power_off = true;
	osal_mutex_unlock(session_lock);
}

bool view_unknown(void)
{
	bool unknown;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	unknown = s_unknown;
	osal_mutex_unlock(session_lock);
	return unknown;
}

bool view_model(enum model *m)
{
	bool detected;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	detected = s_detected;
	*m = s_model;
	osal_mutex_unlock(session_lock);
	return detected;
}

void view_watch(enum model m)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_model = m;
	s_detected = true;
	osal_mutex_unlock(session_lock);
}

int view_init(void)
{
	session_lock = osal_mutex_create();
	s_answered = osal_sem_create(0, 1);
	s_restore_go = osal_sem_create(0, 1);
	if (session_lock == NULL || s_answered == NULL || s_restore_go == NULL)
		return -ENOMEM;
	return 0;
}
