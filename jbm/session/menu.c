// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The session's menu and the jobs it runs, see session.h: what the user picks, and the order of
 * the jobs it takes, the takeover before the install; the link's side of a package, which is
 * whose of the jobs (jbm/jobs/install.h, self.h, ram.h) and how far it is.
 */
#include "session_internal.h"

#include "jbm/jobs/backup.h"
#include "jbm/jobs/install.h"
#include "jbm/jobs/ram.h"
#include "jbm/jobs/self.h"
#include "jbm/jobs/takeover.h"
#include "jbm/guard/battery.h"
#include "jbm/guard/record.h"
#include "jbm/guard/region.h"
#include "jbm/guard/restart.h"

#include "boot/boot.h"
#include "boot/record.h"
#include "boot/select.h"
#include "boot/state.h"
#include "link/link.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/*
 * How many reads of an image the link's check of it makes before it lets the threads below it
 * run: /sys read whole, 32 MB, is some seconds of the NAND, which the watchdog would take for a
 * hang of the threads kept waiting
 */
#define READS_A_PAUSE 32
/* How long a package asked to stop has to come to its safe point, before the menu all the same */
#define STOP_MS 2000u

/* The link's events, for the session's thread to wait on */
static osal_sem_t s_link;
/*
 * The package under way to stop at its next safe point, the web page having asked for the menu:
 * set by the session's thread, seen by the link's, under session_lock: a page written, a block
 * erased. A new package taken lets go.
 */
static bool s_stop;

/*
 * The link's side, under session_lock: whether a package may come now, and how many came and
 * ended, the last with s_end_status. The session's thread compares the counts with what it has
 * seen.
 */
static bool s_taking;
static unsigned int s_prepares, s_ends;
static int s_end_status;
/*
 * The count of ends as the last package was taken: an end past it is that package's, not one
 * of a package before it that ended late, held or left for the menu
 */
static unsigned int s_prep_ends;
/*
 * The package under way is JBM's own (self.h); whether one may come, from the menu
 * and again while one comes in, its screen up; and how many came and ended, the last with
 * s_self_status, as of JanusOS's. receive_self() takes it in, from the menu.
 */
static bool s_self, s_self_taking;
static unsigned int s_self_prepares, s_self_ends, s_self_prep_ends;
static int s_self_status;
/* How many packages were refused while the install waited for one, and why the last was */
static unsigned int s_refusals;
static char s_refused[64];
/* The same of a program to load into RAM (ram.h) */
static bool s_ram, s_ram_in;
/* What the web page is told of the watch: the model a package is for is checked against it */
static struct dfu_device_info s_info;

/* What the boot record says, as last read, and the JanusOS slot an install goes into */
static struct boot_rec_state s_rec;
static uint8_t s_target = BOOT_TARGET_JANUS_A;
/*
 * The JanusOS the menu's "Start JanusOS" starts, looked for while the menu is up: rec is the
 * record, a slot that did not read back whole given up in it; slot the one being read back,
 * BOOT_TARGET_NONE once the search is over; found the one that is whole, BOOT_TARGET_NONE until
 * then or for none. The session's thread's alone.
 */
static struct {
	struct boot_rec_state rec;
	struct install_look look;
	uint8_t slot, found;
} s_search = { .slot = BOOT_TARGET_NONE, .found = BOOT_TARGET_NONE };
/* A takeover cut at the last start: the install goes on with it at once (takeover.h) */
static bool s_resume_takeover;
/*
 * Powering off asked for away from the menu: every wait goes back to it as for the menu, and
 * the menu ends the session, SESSION_POWER_OFF, before anything else is shown
 */
static bool s_off;
/* The session ended, from deep in a job: how, for the menu to give back */
static bool s_ended;
static struct session_result s_end;

void restart(enum link_next next)
{
	LOG_INF("restarting");
	region_stop();
	link_stop(next);
	power_restart();
}

/*
 * The end the menu gives back, the watch made ready for it as the start acts on it: the
 * restart and powering off past the change to the flash under way (region_stop()), the link
 * stopped for all
 */
static struct session_result end_with(enum session_end end, uint8_t slot)
{
	struct session_result r = { .end = end, .slot = slot };

	if (end == SESSION_RESTART || end == SESSION_POWER_OFF) {
		LOG_INF("%s", end == SESSION_RESTART ? "restarting" : "powering off");
		region_stop();
	} else {
		show(JBM_TRYING);
	}
	link_stop(end == SESSION_POWER_OFF ? LINK_NEXT_OTHER : LINK_NEXT_OURS);
	if (end == SESSION_POWER_OFF)
		show(JBM_POWER_OFF);
	if (end == SESSION_START_JANUS)
		r.code = s_rec.slot[slot].code;
	return r;
}

/* The same, from deep in a job: kept for the menu, which the job goes back to at once */
static void end_later(enum session_end end, uint8_t slot)
{
	s_end = end_with(end, slot);
	s_ended = true;
}

/*
 * Act on the restart asked for on any screen, at a point safe to; powering off is kept for the
 * menu (s_off). True if the menu was asked for, or powering off, which the caller goes back to
 * the menu for.
 */
static bool controlled(void)
{
	enum jbm_answer c = take_control();

	if (c == JBM_REBOOT)
		restart(LINK_NEXT_OURS);
	if (c == JBM_SHUT_DOWN)
		s_off = true;
	return c == JBM_TO_MENU || s_off;
}

/*
 * Once a package is in, before it is checked, recorded or started: the restart asked for
 * meanwhile done, and the menu, or powering off, taken as the package stopped, -EINTR; else 0
 */
static int stop_asked(void)
{
	if (!controlled())
		return 0;
	LOG_INF("the menu asked for as the package came in: stopped");
	return -EINTR;
}

/*
 * The search's next slot to read back: the record's choice with no failures counted, a slot that
 * did not read back whole left out; over once there is none
 */
static void search_next(void)
{
	const struct boot_state bs = { .trying = BOOT_TARGET_NONE };
	struct boot_pick pick;

	boot_select(&s_search.rec, &bs, CONFIG_JANUS_BOOT_FAIL_LIMIT, &pick);
	s_search.slot = pick.start;
	if (pick.start == BOOT_TARGET_NONE)
		return;
	LOG_INF("checking JanusOS %c for the menu", install_slot_name(pick.start));
	install_look_begin(&s_search.look, &s_rec, pick.start);
}

/* Begun, or begun again after the slots or /sys may have changed: s_rec as just read */
static void search_begin(void)
{
	s_search.rec = s_rec;
	s_search.found = BOOT_TARGET_NONE;
	search_next();
	view_look(s_search.slot != BOOT_TARGET_NONE, false);
}

/* Before the slots or /sys change under it */
static void search_drop(void)
{
	s_search.slot = BOOT_TARGET_NONE;
	s_search.found = BOOT_TARGET_NONE;
	view_look(false, false);
}

bool session_look(void)
{
	int rc;

	if (s_search.slot == BOOT_TARGET_NONE)
		return false;
	rc = install_look_more(&s_search.look);
	if (rc > 0)
		return true;
	if (rc == 0) {
		s_search.found = s_search.slot;
		s_search.slot = BOOT_TARGET_NONE;
		LOG_INF("JanusOS %c can be started", install_slot_name(s_search.found));
	} else {
		LOG_WRN("JanusOS %c in the flash is not what came in",
			install_slot_name(s_search.slot));
		/* Not offered, as if given up: the other one is chosen next */
		s_search.rec.slot[s_search.slot].abandoned = true;
		search_next();
	}
	view_look(s_search.slot != BOOT_TARGET_NONE, s_search.found != BOOT_TARGET_NONE);
	return s_search.slot != BOOT_TARGET_NONE;
}

/*
 * The menu's wait for the user's answer, or for a new JBM coming (self.h), JBM_SELF, which the
 * link's thread leaves for whichever menu comes up next; JBM_REBOOT and JBM_SHUT_DOWN for the
 * restart and powering off, asked for here or on the way, which end the session. Once the
 * restore runs, nothing else is done until it restarts the watch. The search for the JanusOS to
 * start goes on between two looks, but not while a program for RAM comes in, which has the
 * memory and the CPU to itself.
 */
static enum jbm_answer ask_menu(const char *why)
{
	enum jbm_answer a, c;

	forget_answer();
	/* Powering off asked for on the way: not the menu again before it */
	if (s_off)
		return JBM_SHUT_DOWN;
	set_view(JBM_MENU, 0, why);
	LOG_INF("menu published");
	/* A restart or powering off asked for on the way ends it; the menu is here already */
	c = take_control();
	if (c == JBM_REBOOT || c == JBM_SHUT_DOWN)
		return c;
	for (;;) {
		bool self, ram, coming, restoring, plugged;
		uint32_t wait;
		int pct;

		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		self = s_self_taking;
		coming = s_ram;
		ram = s_ram_in;
		s_ram_in = false;
		restoring = view_restore_state_locked() == RESTORE_RUNNING;
		osal_mutex_unlock(session_lock);
		if (restoring) {
			wait_answered(POLL_MS);
			continue;
		}
		if (self)
			return JBM_SELF;
		if (ram)
			return JBM_RAM;
		/* While it goes on, only long enough for the threads below this one to run */
		wait = !coming && session_look() ? 1 : POLL_MS;
		if (answered(wait, &a))
			return a;
		c = take_control();
		if (c == JBM_REBOOT || c == JBM_SHUT_DOWN)
			return c;
		poll_battery(&pct, &plugged);
	}
}

void session_fail(const char *what, int rc)
{
	enum jbm_answer a;
	char why[64];

	LOG_ERR("stopped, %s failed (%d)", what, rc);
	snprintf(why, sizeof(why), "%s failed (%d)", what, rc);
	forget_answer();
	set_view(JBM_ERROR, 0, why);
	for (;;) {
		enum jbm_answer c;
		bool plugged;
		int pct;

		poll_battery(&pct, &plugged);
		(void)answered(POLL_MS, &a);
		c = take_control();
		if (c == JBM_TO_MENU) {
			struct boot_state bs;

			LOG_INF("into the menu at the next start");
			if (boot_state_get(&bs) == 0) {
				bs.recovery = true;
				(void)boot_state_set(&bs);
			}
			restart(LINK_NEXT_OURS);
		} else if (c == JBM_REBOOT) {
			restart(LINK_NEXT_OURS);
		} else if (c == JBM_SHUT_DOWN) {
			/* The screen's one button is Restart: powering off is the menu's */
			LOG_INF("powering off from the menu only: restart first");
		}
	}
}

/* The sink's callbacks, on the link's thread */

/* A package refused, err to the link: why, for the waiting screen, if the install waits for one */
static int refuse(int err, const char *why)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	if (s_taking) {
		snprintf(s_refused, sizeof(s_refused), "%s", why);
		s_refusals++;
	}
	osal_mutex_unlock(session_lock);
	osal_sem_post(s_link);
	return err;
}

/*
 * A package checked out: taken if the install waits for one, it is JanusOS and its /sys, and each
 * fits; JBM's own from the menu, on the charger with the battery high enough to write
 * it, as the install checked as it began
 */
static int rx_prepare(const struct dfu_image *imgs, size_t n, void *user)
{
	bool taking, plugged;
	const char *peer, *why;
	int pct, rc;

	(void)user;
	/*
	 * A program to load into RAM, refused unless the build takes one, then as JBM's;
	 * on any watch, one it does not know too: it writes nothing to the flash, and is how a
	 * watch's own drivers are brought up before anything is installed on it
	 */
	if (ram_package(imgs, n)) {
		bool menu;

		rc = ram_prepare(imgs, n);
		if (rc != 0)
			return rc;
		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		menu = view_screen_locked() == JBM_MENU && !s_taking;
		s_ram = menu;
		osal_mutex_unlock(session_lock);
		if (!menu) {
			LOG_INF("a program for RAM, taken only in the menu");
			return DFU_ERR_NOT_READY;
		}
		return 0;
	}
	if (view_unknown()) {
		LOG_WRN("not a watch it knows, the package is refused");
		return DFU_ERR_HW_VERSION;
	}
	/* The web page says which model it was picked for: none from an older one */
	peer = dfu_peer_model();
	if (peer[0] != '\0' && strcmp(peer, s_info.model) != 0 &&
	    strcmp(s_info.model, "dev") != 0) {
		LOG_WRN("the package is for %s, not %s: refused", peer, s_info.model);
		return refuse(DFU_ERR_HW_VERSION, "The package is for another watch.");
	}
	/* From the menu, or again over the one coming */
	if (self_package(imgs, n)) {
		bool menu;

		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		menu = (view_screen_locked() == JBM_MENU && !s_taking) || s_self_taking;
		osal_mutex_unlock(session_lock);
		if (!menu) {
			LOG_INF("a new JBM, taken only in the menu");
			return DFU_ERR_NOT_READY;
		}
		if (!power_ok(&pct, &plugged)) {
			LOG_WRN("battery %d%%, %s: the package is refused", pct,
				plugged ? "on the charger" : "off the charger");
			return DFU_ERR_USER_REJECT;
		}
		rc = self_prepare(imgs, n);
		if (rc == 0) {
			osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
			s_self = true;
			s_self_taking = true;
			s_self_prepares++;
			s_self_prep_ends = s_self_ends;
			s_stop = false;
			view_percent_locked(0);
			osal_mutex_unlock(session_lock);
			osal_sem_post(s_link);
		}
		return rc;
	}
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	taking = s_taking;
	osal_mutex_unlock(session_lock);
	if (!taking) {
		LOG_INF("a package came before it was waited for");
		return DFU_ERR_NOT_READY;
	}
	rc = install_check(imgs, n, &why);
	if (rc != 0)
		return refuse(rc, why);
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	/* Again: the user may have gone back to the menu meanwhile */
	taking = s_taking;
	if (taking) {
		install_take();
		s_prepares++;
		s_prep_ends = s_ends;
		s_stop = false;
		view_percent_locked(0);
	}
	osal_mutex_unlock(session_lock);
	if (!taking) {
		LOG_INF("a package came after the waiting was left");
		return DFU_ERR_NOT_READY;
	}
	osal_sem_post(s_link);
	LOG_INF("a package of %u images is coming", (unsigned int)n);
	return 0;
}

/* Of the whole package, as the web page shows it too */
static void rx_progress(uint32_t done, uint32_t total, void *user)
{
	(void)user;
	view_percent(total ? (int)((uint64_t)done * 100 / total) : 0);
}

/*
 * Whether the package under way is to stop here, at a safe point, the session's thread having
 * asked (s_stop): on the link's thread, before each page written and block erased
 */
static bool stopping(void)
{
	bool stop;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	stop = s_stop;
	osal_mutex_unlock(session_lock);
	return stop;
}

static void rx_end(int status, void *user)
{
	bool self, ram;

	(void)user;
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	self = s_self;
	s_self = false;
	ram = s_ram;
	s_ram = false;
	osal_mutex_unlock(session_lock);
	/* A program for RAM: in, the menu starts it */
	if (ram) {
		if (ram_end(status) == 0) {
			osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
			s_ram_in = true;
			osal_mutex_unlock(session_lock);
		}
		return;
	}
	/* JBM's own: for receive_self(), which starts it once in */
	if (self) {
		int rc = self_end(status);

		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		s_self_status = rc;
		s_self_ends++;
		osal_mutex_unlock(session_lock);
		osal_sem_post(s_link);
		return;
	}
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_end_status = status;
	s_ends++;
	osal_mutex_unlock(session_lock);
	osal_sem_post(s_link);
}

/*
 * Where an image goes erased before its first packet, JBM_ERASING over the screen meanwhile
 * counting the blocks, for a stop to come between two
 */
static const struct region_watch s_erase_watch = {
	.stop = stopping,
	.erased = view_erased,
};

static int rx_begin(uint8_t id, uint32_t size, void *user)
{
	(void)user;
	if (id == DFU_IMG_RAM)
		return ram_begin(size);
	if (stopping())
		return -EINTR;
	if (id == DFU_IMG_JBM)
		return self_begin(size, &s_erase_watch);
	return install_begin(id, size, &s_erase_watch);
}

static int rx_write(uint8_t id, uint32_t off, const void *buf, size_t len, void *user)
{
	(void)user;
	if (id == DFU_IMG_RAM)
		return ram_write(off, buf, len);
	/* Before the page is written, and the boot record of JBM's own */
	if (stopping())
		return -EINTR;
	if (id == DFU_IMG_JBM)
		return self_write(off, buf, len);
	return install_write(id, off, buf, len);
}

/* For the link's check of a whole image against its signature */
static int rx_read(uint8_t id, uint32_t off, void *buf, size_t len, void *user)
{
	static unsigned int s_reads;

	(void)user;
	/* On the link's thread, above the gui's: checked in, and the gui let run */
	if (++s_reads % READS_A_PAUSE == 0) {
		osal_wdog_feed();
		osal_sleep_ms(1);
	}
	if (id == DFU_IMG_JBM)
		return self_read(off, buf, len);
	if (id == DFU_IMG_RAM)
		return ram_read(off, buf, len);
	return install_read(id, off, buf, len);
}

static const struct dfu_sink s_sink = {
	.prepare = rx_prepare,
	.begin = rx_begin,
	.write = rx_write,
	.read = rx_read,
	.progress = rx_progress,
	.end = rx_end,
};

const struct dfu_sink *session_sink(void)
{
	return &s_sink;
}

void session_watch(enum model m, const struct dfu_device_info *info)
{
	view_watch(m);
	s_info = *info;
}

/* The link's counts, of JanusOS or of JBM's own, as the session's thread sees them */
static void link_counts(bool self, unsigned int *prepares, unsigned int *ends, int *status)
{
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	*prepares = self ? s_self_prepares : s_prepares;
	*ends = self ? s_self_ends : s_ends;
	*status = self ? s_self_status : s_end_status;
	osal_mutex_unlock(session_lock);
}

/* The boot record read again, into s_rec */
static void record_scan(void)
{
	int rc = boot_rec_scan(&s_rec);

	if (rc != 0)
		session_fail("Reading the flash", rc);
}

/* Record the install's slot PREPARED: the install starts over */
static void prepare(void)
{
	int rc;

	LOG_INF("preparing, slot %c", install_slot_name(s_target));
	show(JBM_PREPARING);
	rc = record_append(BOOT_REC_PREPARED, s_target, NULL, NULL, BOOT_TARGET_NONE, NULL);
	if (rc != 0)
		session_fail("Preparing", rc);
}

bool session_still_there(const struct boot_rec_state *rec, uint8_t slot)
{
	bool ok;

	LOG_INF("checking JanusOS %c again", install_slot_name(slot));
	show(JBM_VERIFYING);
	ok = install_intact(rec, slot);
	if (!ok)
		LOG_INF("JanusOS in the flash is not what came in");
	return ok;
}

/* What ended a wait for a package */
enum waited {
	/* One came */
	WAITED_PACKAGE,
	/* The package started while the waiting screen consumed Stop. */
	WAITED_STOP,
	/* The user went back to the menu; no package is taken until the install waits again */
	WAITED_MENU,
	/* The web page went, as connected; nor is one taken then */
	WAITED_GONE,
};

/*
 * Stop taking packages, of JanusOS or JBM's own, for the menu: false if one came
 * meanwhile, which then goes first, as the user left only the waiting
 */
static bool leave_receive(bool self, unsigned int seen)
{
	bool left;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	left = (self ? s_self_prepares : s_prepares) == seen;
	if (left && self)
		s_self_taking = false;
	else if (left)
		s_taking = false;
	osal_mutex_unlock(session_lock);
	if (left)
		LOG_INF("receiver released");
	return left;
}

/*
 * Wait for JanusOS: JBM_WAITING, why, if not NULL, says why one was refused since. For as long as
 * the web page that asked for the install stays, gone already too; after a takeover cut short,
 * which no page asked for, until one connects, and for as long as it stays then.
 */
static enum waited wait_package(unsigned int seen, bool asked)
{
	bool linked = false, was = asked, shown = false;
	unsigned int prepares, ends, refusals;
	char note[sizeof(s_refused)];
	const char *why = NULL;
	enum jbm_answer a;
	int status, pct;
	bool plugged;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	refusals = s_refusals;
	osal_mutex_unlock(session_lock);
	forget_answer();
	for (;;) {
		link_counts(false, &prepares, &ends, &status);
		if (prepares != seen)
			return WAITED_PACKAGE;
		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		if (s_refusals != refusals) {
			refusals = s_refusals;
			snprintf(note, sizeof(note), "%s", s_refused);
			why = note;
			shown = false;
		}
		osal_mutex_unlock(session_lock);
		if (!shown) {
			put_view(JBM_WAITING, 0, why, why != NULL);
			shown = true;
		}
		linked = view_linked();
		was |= linked;
		if (was && !linked)
			return leave_receive(false, seen) ? WAITED_GONE : WAITED_PACKAGE;
		poll_battery(&pct, &plugged);
		wait_for(s_link, POLL_MS);
		(void)answered(OSAL_NO_WAIT, &a);
		if (controlled())
			return leave_receive(false, seen) ? WAITED_MENU : WAITED_STOP;
	}
}

/*
 * Wait for the package under way to end: its status. Each look takes what was asked for first:
 * a restart is done at once, past the page or block under way (restart()); the menu, and
 * powering off, stop the package at its next safe point (s_stop), -EINTR however it then ends,
 * the web page's abort after it too. An older page that only asks for the menu and stops sending
 * is taken as ended once the link brings nothing for STOP_MS: a late end is told apart by
 * s_prep_ends. The link's loss ends it, if the web page goes.
 */
static int await_end(bool self, bool pending_stop)
{
	unsigned int ends, prep;
	bool plugged, stop = false;
	uint32_t asked = 0;
	int rc, pct;

	for (;;) {
		/* The sender requests the menu before aborting the package.
		 * Snapshot completion first so an observed abort cannot race
		 * past the control check. The waiting screen may already
		 * have consumed the request as the first packet arrived. */
		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		ends = self ? s_self_ends : s_ends;
		prep = self ? s_self_prep_ends : s_prep_ends;
		rc = self ? s_self_status : s_end_status;
		osal_mutex_unlock(session_lock);
		if ((controlled() || pending_stop) && !stop) {
			LOG_INF("stopping the package, for the menu");
			osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
			s_stop = true;
			osal_mutex_unlock(session_lock);
			stop = true;
			asked = osal_time_ms();
		}
		/* Stopped is stopped, if the package came all in meanwhile too */
		if (ends != prep)
			return stop ? -EINTR : rc;
		view_linked();
		poll_battery(&pct, &plugged);
		if (stop && osal_time_ms() - asked >= STOP_MS) {
			LOG_INF("nothing more came in %u ms: stopped", STOP_MS);
			return -EINTR;
		}
		wait_for(s_link, POLL_MS);
	}
}

/*
 * The boot state's count back to 0, of no slot, the rest kept: JanusOS is to be tried afresh. A
 * state that does not read is written anew.
 */
static void clear_fails(void)
{
	struct boot_state bs;
	int rc = boot_state_get(&bs);

	if (rc == -ENODEV)
		return;
	bs.fails = 0;
	bs.trying = BOOT_TARGET_NONE;
	bs.recovery = false;
	rc = boot_state_set(&bs);
	if (rc != 0 && rc != -ENODEV)
		session_fail("Writing the boot state", rc);
}

/*
 * Wait for JanusOS and take it in: NULL once it is in the flash, read back and recorded; else
 * why not, for the menu to say, "" if the user went back to it. A package that fails, the link
 * lost on the way too, ends the install, back to the menu, unless the web page sent another
 * meanwhile.
 */
static const char *receive(bool asked)
{
	static char why[64];
	enum region slot = install_slot_region(s_target);
	uint32_t code_len, sys_len, max;
	unsigned int ends, seen_p;
	enum waited w;
	size_t stage;
	int rc;

	/*
	 * Started from the stage, whether it is written to its slot first or not; where there is
	 * none, as on mps2, a page at a time from the slot (boot_trial_start())
	 */
	boot_stage(&stage);
	max = region_size(slot);
	if (stage > 0 && stage < max)
		max = stage;
	install_receive_into(s_target, max, boot_sys_owner(&s_rec));
	link_counts(false, &seen_p, &ends, &rc);
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_taking = true;
	osal_mutex_unlock(session_lock);

	LOG_INF("waiting for JanusOS");
	w = wait_package(seen_p, asked);
	for (;;) {
		if (w == WAITED_MENU)
			return "";
		if (w == WAITED_GONE) {
			LOG_WRN("the web page went before JanusOS came");
			return "The web page went before JanusOS came.";
		}
		link_counts(false, &seen_p, &ends, &rc);
		show_moving(JBM_RECEIVING);
		rc = await_end(false, w == WAITED_STOP);
		if (rc == 0)
			rc = stop_asked();
		if (rc == 0) {
			LOG_INF("reading JanusOS back");
			show(JBM_VERIFYING);
			rc = install_verify(&s_rec);
			if (rc == 0)
				rc = stop_asked();
		}
		if (rc == 0)
			break;
		/* The menu asked for, or a failure: one the page sent again meanwhile goes first */
		if (rc != -EINTR)
			LOG_ERR("receiving JanusOS failed (%d)", rc);
		if (!leave_receive(false, seen_p)) {
			w = WAITED_PACKAGE;
			continue;
		}
		if (rc == -EINTR)
			return "";
		snprintf(why, sizeof(why), "%s",
			 rc == -ECONNRESET ? "The web page went: JanusOS did not all come in." :
			 rc == -EBADMSG	   ? "JanusOS did not check out." :
					     "JanusOS did not all come in.");
		return why;
	}
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_taking = false;
	osal_mutex_unlock(session_lock);

	/* The slot's failed starts of before are not the new image's: dropped before it counts */
	clear_fails();
	rc = install_record(&s_rec, s_target, &code_len, &sys_len);
	if (rc != 0)
		session_fail("Recording JanusOS", rc);
	/* What JanusOS is started by */
	record_scan();
	LOG_INF("JanusOS is in, slot %c, %u bytes and /sys %u bytes", install_slot_name(s_target),
		(unsigned int)code_len, (unsigned int)sys_len);
	return NULL;
}

/* Pages of the backup read, as last told: the screen's percent moves less often */
static uint32_t s_backup_read;

static void backup_progress(uint32_t done, uint32_t total, void *user)
{
	(void)user;
	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_backup_read = done;
	view_percent_locked(total ? (int)((uint64_t)done * 100 / total) : 0);
	osal_mutex_unlock(session_lock);
}

/*
 * The backup offered, and watched until the web page has read it all: the screen asks for the
 * page to begin while it has not. The page may send it back to the menu at any time; the link
 * lost ends it. 0 once done, 1 back to the menu, or the negative errno the backup failed with.
 */
static int backup_watch(void)
{
	uint32_t read;
	bool started = false;
	int rc;

	osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
	s_backup_read = 0;
	osal_mutex_unlock(session_lock);
	forget_answer();
	view_linked();
	set_view(JBM_BACKING_UP, 0, NULL);
	rc = backup_offer(backup_progress);
	if (rc != 0)
		return rc;
	rc = link_backup_offer(backup_offered());
	if (rc != 0) {
		backup_withdraw();
		return rc;
	}
	/* For the tests: the web page may read it from now on */
	LOG_INF("backup offered");
	for (;;) {
		bool linked, plugged;
		enum jbm_answer a;
		int pct;

		rc = backup_wait(POLL_MS);
		if (rc != -EAGAIN)
			return rc;
		/* As it is now, after the wait: not as it was when the page asked */
		linked = view_linked();
		poll_battery(&pct, &plugged);
		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		read = s_backup_read;
		osal_mutex_unlock(session_lock);
		if (read != 0 && !started) {
			started = true;
			view_started();
		}
		if (!linked) {
			LOG_WRN("the link is lost: the backup ends at %u pages",
				(unsigned int)read);
			link_backup_decline();
			backup_withdraw();
			return -ECONNRESET;
		}
		(void)answered(OSAL_NO_WAIT, &a);
		if (controlled()) {
			LOG_INF("backup stopped, back to the menu");
			link_backup_decline();
			backup_withdraw();
			return 1;
		}
	}
}

/*
 * The flash backed up, as the web page asked from the menu: back to the menu when it is done,
 * failed or stopped, the page telling which. NULL, or why it failed, for the menu to say.
 */
static const char *backup(void)
{
	/* Each fits the view's why; more room only for the compiler's count of an int's digits */
	static char why[64 + 16];
	int rc;

	LOG_INF("backing up the flash");
	rc = backup_watch();
	if (rc == 0) {
		LOG_INF("backup done");
		return NULL;
	}
	if (rc > 0)
		return NULL;
	LOG_ERR("backup failed (%d)", rc);
	/* The number only for a cause not named; it is in the log anyway */
	snprintf(why, sizeof(why), "The backup failed: %s.",
		 rc == -ECANCELED  ? "the web page stopped it" :
		 rc == -ECONNRESET ? "the web page went" :
		 rc == -EBADMSG	   ? "a page did not come whole" :
		 rc == -EIO	   ? "the flash did not read" :
		 rc == -ENOSPC	   ? "the phone could not keep it" :
		 rc == -EXDEV	   ? "another watch's was under way" :
		 rc == -ENODEV	   ? "no flash to read" :
				     "it did not start");
	if (strcmp(why, "The backup failed: it did not start.") == 0)
		snprintf(why, sizeof(why), "The backup failed: it did not start (%d).", rc);
	return why;
}

/*
 * Before the first write of the install: the watch taken over, at once (takeover.h). False,
 * the screen saying why, if it was not: the user goes back to the menu from there
 */
static bool take_over(void)
{
	int rc;

	show(JBM_PREPARING);
	rc = takeover_run();

	if (rc == 0) {
		/* The record has JBM's slot now: the slot for JanusOS chosen again */
		record_scan();
		s_target = install_target(&s_rec);
		return true;
	}
	session_fail("Taking the watch over", rc);
}

/*
 * Install JanusOS into the slot install_target() gives, from the start or where the record says
 * it stopped: a package that came in part is waited for again. Begun only on the charger with
 * the battery high enough (power.h); the backup is the web page's, from the menu, before it asks
 * for this. Once the package is taken, it is written to its end, the charger unplugged or not.
 * Comes back, why for the menu to say, "" for nothing, when the install ends there; or, once it
 * is in, the session ended to start it (s_ended).
 */
static const char *install(void)
{
	/* Asked for by the web page, not a takeover cut short going on by itself */
	bool asked = !s_resume_takeover;
	const struct boot_slot *s;
	const char *why;

	/* At once: the menu, and its restore, gone as soon as the install is asked for */
	show(JBM_PREPARING);
	why = power_refused();
	if (why != NULL)
		return why;
	s_target = install_target(&s_rec);
	s = &s_rec.slot[s_target];
	if (s->image_seq != 0 && !s->image_ok) {
		LOG_INF("going on with slot %c", install_slot_name(s_target));
		link_backup_decline();
		/* Taken over long ago, but the backup table may have been left as it was */
		if (!take_over())
			return "";
	} else {
		/*
		 * The web page asks whether to back up first, and backs up from the menu: no backup
		 * is offered from here on. A takeover cut at the last start goes on as it was
		 */
		if (s_resume_takeover)
			s_resume_takeover = false;
		else
			link_backup_decline();
		if (!take_over())
			return "";
		prepare();
	}
	why = receive(asked);
	if (why != NULL)
		return why;
	end_later(SESSION_START_JANUS, s_target);
	return "";
}

/*
 * JBM's own update, come from the menu, taken in on its screen; once in, started on
 * trial (self.h). Back to the menu, why it is not in, if it failed, the link lost on the way
 * too, or NULL if the page sent the watch back there.
 */
static const char *receive_self(void)
{
	unsigned int seen_p, ends;
	int rc;

	for (;;) {
		link_counts(true, &seen_p, &ends, &rc);
		LOG_INF("receiving JBM");
		show_moving(JBM_RECEIVING_SELF);
		rc = await_end(true, false);
		if (rc == 0)
			rc = stop_asked();
		if (rc == 0) {
			show(JBM_TRYING_SELF);
			if (self_received())
				link_stop(LINK_NEXT_OURS);
			session_fail("Starting the new JBM", self_trial());
		}
		if (rc != -EINTR)
			LOG_ERR("receiving JBM failed (%d)", rc);
		/* One sent again meanwhile goes first */
		if (!leave_receive(true, seen_p))
			continue;
		if (rc == -EINTR)
			return NULL;
		return rc == -ECONNRESET ? "The web page went: JBM did not all come in." :
					   "The new JBM did not all come in.";
	}
}

/*
 * The menu, until the user picks what ends it. On a watch JBM does not know, known is false and
 * neither starting JanusOS, none looked for, nor installing it is offered; on one it is still to
 * take over, installing takes it over first.
 */
static struct session_result menu(const char *why, bool known)
{
	/* Not taken over yet, the install takes the watch over first */
	bool can_install = known;
	const char *note = NULL;

	for (;;) {
		/*
		 * Read again each time: the install from the menu takes the watch over. As the
		 * restore checks it: by the backup table, or where that does not read by the record
		 */
		bool taken_over = takeover_begun();
		enum jbm_answer a;

		view_menu(can_install, known && install_any(&s_rec), taken_over);
		a = ask_menu(note != NULL && note[0] != '\0' ? note : why);
		/* What the last thing tried says, once */
		note = NULL;
		switch (a) {
		case JBM_REBOOT:
			return end_with(SESSION_RESTART, BOOT_TARGET_NONE);
		case JBM_SHUT_DOWN:
			return end_with(SESSION_POWER_OFF, BOOT_TARGET_NONE);
		case JBM_BOOT:
			/* Still being read back, or none: not offered */
			if (s_search.found == BOOT_TARGET_NONE)
				break;
			clear_fails();
			return end_with(SESSION_START_JANUS, s_search.found);
		case JBM_INSTALL:
			if (!can_install)
				break;
			search_drop();
			note = install();
			if (s_ended)
				return s_end;
			/* The record again, after an install that ended in the menu */
			if (!s_off) {
				record_scan();
				search_begin();
			}
			break;
		case JBM_BACKUP:
			note = power_refused();
			if (note == NULL)
				note = backup();
			break;
		case JBM_SELF:
			note = receive_self();
			break;
		case JBM_RAM:
			return end_with(SESSION_START_RAM, BOOT_TARGET_NONE);
		default:
			break;
		}
	}
}

/* Why the way back was not taken, for the menu to say */
static const char *not_restored(const char *why)
{
	static char s_why[64];

	snprintf(s_why, sizeof(s_why), "Not restored: %s.", why);
	return s_why;
}

void session_find(const struct boot_rec_state *rec)
{
	s_rec = *rec;
	search_begin();
}

struct session_result session_run(const struct session_in *in)
{
	const char *note = NULL, *why = in->why;

	s_rec = *in->rec;
	/* On one taken over the way back is to the other JBM, which nobody has asked for */
	if (in->not_back != NULL && !takeover_begun())
		why = not_restored(in->not_back);
	if (!in->known)
		return menu(why, false);
	/* A takeover cut: on with the install, then the menu, saying why if it ended there */
	if (in->resume) {
		s_resume_takeover = true;
		note = install();
		if (s_ended)
			return s_end;
		if (!s_off) {
			record_scan();
			search_begin();
		}
	}
	return menu(note != NULL && note[0] != '\0' ? note : why, true);
}

struct session_result session_backup_only(bool readable, const char *not_back)
{
	bool taken_over = readable && takeover_begun_raw();
	const char *why = !readable  ? "The flash does not read: no backup, no restore." :
			  taken_over ? "The flash can only be backed up." :
				       "JBM installs nothing on this flash.";

	if (readable && not_back != NULL)
		why = not_restored(not_back);
	view_backup_only(!readable);
	view_menu(false, false, taken_over);
	LOG_INF("menu: %s", readable ? "backup only" : "no backup");
	for (const char *note = NULL;;) {
		const char *say = note != NULL ? note : why;

		note = NULL;
		switch (ask_menu(say)) {
		case JBM_RAM:
			/* A development image already checked in RAM needs no flash device. */
			return end_with(SESSION_START_RAM, BOOT_TARGET_NONE);
		case JBM_REBOOT:
			return end_with(SESSION_RESTART, BOOT_TARGET_NONE);
		case JBM_SHUT_DOWN:
			return end_with(SESSION_POWER_OFF, BOOT_TARGET_NONE);
		case JBM_BACKUP:
			if (!readable) {
				LOG_ERR("the flash does not read, no backup");
				break;
			}
			note = power_refused();
			if (note == NULL)
				note = backup();
			break;
		default:
			LOG_INF("the flash %s", readable ? "is only read: nothing is installed" :
							   "does not read: only a restart is left");
			break;
		}
	}
}

int session_init(void)
{
	int rc = view_init();

	if (rc != 0)
		return rc;
	s_link = osal_sem_create(0, 16);
	return s_link != NULL ? 0 : -ENOMEM;
}
