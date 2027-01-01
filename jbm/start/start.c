// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * At power-on JBM decides, without a word, whether to start JanusOS, and which, or to bring up
 * the screen (recovery.h, boot/select.h), which opens on the menu whatever the reason, for the
 * session (jbm/session/session.h). Where a JanusOS starts is what the boot record says of its slot
 * (boot/record.h): an install under way is gone on with from the menu, a takeover cut short
 * finished before all else. The start's thread, "jbm", is the session's too; the restore has its
 * own, "restore", above it.
 *
 * JBM never writes the table at 0x0, nor the rest of the original first 2.75 MB but the backup
 * table (jbm/guard/slots.h), which region.c refuses; nor JanusOS's slots, over the original,
 * before it has taken the watch over (takeover.h). Each step prints a line, "JBM: ...", for the
 * logs and the tests.
 */
#include "jbm/start/start.h"
#include "start_internal.h"

#include "jbm/start/fallback.h"
#include "jbm/start/keys.h"
#include "jbm/start/recovery.h"
#include "jbm/front/screen_power.h"
#include "jbm/jobs/backup.h"
#include "jbm/jobs/install.h"
#include "jbm/jobs/self.h"
#include "jbm/jobs/takeover.h"
#include "jbm/guard/record.h"
#include "jbm/guard/region.h"
#include "jbm/watch/model.h"

#include "boot/record.h"
#include "boot/select.h"
#include "boot/state.h"
#include "link/client.h"
#include "link/link.h"
#include "osal/osal.h"

#include <zephyr/logging/log.h>

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

#define THREAD_PRIO 20
/* Above the start's, so that the restore stops it */
#define RESTORE_PRIO 19

/* What the boot record says, as last read */
static struct boot_rec_state s_rec;
/* No flash device to read the regions through (session_backup_only()): set once, at start */
static bool s_backup_only;

/* takeover_foreign(), as this start found it */
static bool s_foreign;

/*
 * The boot record into s_rec: nothing of one on a watch not known by its tables, whose slots this
 * JBM may look for elsewhere: none of them is started, given up or confirmed
 */
static int read_record(void)
{
	int rc = boot_rec_scan(&s_rec);

	if (rc == 0 && s_foreign)
		s_rec = (struct boot_rec_state){ 0 };
	return rc;
}

/*
 * In place of a JanusOS that is damaged, or confirmed and failing, bad: the record's choice
 * with bad given up, if it is whole; BOOT_TARGET_NONE for none
 */
static uint8_t other_slot(uint8_t bad)
{
	static struct boot_rec_state rec;
	const struct boot_state bs = { .trying = BOOT_TARGET_NONE };
	struct boot_pick pick;

	rec = s_rec;
	rec.slot[bad].abandoned = true;
	boot_select(&rec, &bs, CONFIG_JANUS_BOOT_FAIL_LIMIT, &pick);
	if (pick.start == BOOT_TARGET_NONE || !session_still_there(&s_rec, pick.start))
		return BOOT_TARGET_NONE;
	return pick.start;
}

/* Where a JanusOS slot's image is, as the record has it, in a word */
static const char *slot_word(uint8_t slot)
{
	const struct boot_slot *s = &s_rec.slot[slot];

	if (s->image_seq == 0)
		return "empty";
	if (s->abandoned)
		return "abandoned";
	if (s->confirmed)
		return "confirmed";
	return s->image_ok ? "verified" : "prepared";
}

/* What the record and the boot state say, for the logs and the tests */
static void print_record(const struct boot_state *bs)
{
	LOG_INF("record: A %s, B %s, %s%u fails of %s", slot_word(BOOT_TARGET_JANUS_A),
		slot_word(BOOT_TARGET_JANUS_B), s_rec.user_ready ? "/user ready, " : "", bs->fails,
		bs->trying == BOOT_TARGET_JANUS_A ? "A" :
		bs->trying == BOOT_TARGET_JANUS_B ? "B" :
						    "none");
}

/*
 * The flash is only read: the backup's and the restore's menu (session_backup_only()), which reads
 * the chip past the flash device (backup.h); without both if the chip cannot even be read, its size
 * not known
 */
static _Noreturn void backup_only(void)
{
	bool readable = backup_possible();

	wake(true);
	launch(session_backup_only(readable, fallback_not_back()));
}

/*
 * At power-on, silent: JanusOS started if nothing is wrong, else the screen and the menu, or the
 * install (recovery.h)
 */
static void run(void *arg)
{
	struct recovery_in in = { 0 };
	struct session_in session = { .rec = &s_rec };
	enum recovery_reason why;
	struct boot_pick pick;
	struct boot_state bs;
	const char *unknown = NULL;
	uint8_t self_slot;
	bool woken = false, loaded, resume, keys;
	int rc;

	ARG_UNUSED(arg);
	(void)osal_wdog_watch();
	if (s_backup_only) {
		/* Its menu opens whatever the keys: they are no longer looked at */
		(void)keys_menu();
		backup_only();
	}
	s_foreign = takeover_foreign();
	if (s_foreign)
		LOG_INF("not a watch it knows by its tables, its boot record passed over");
	rc = read_record();
	if (rc != 0) {
		wake(true);
		session_fail("Reading the flash", rc);
	}
	self_slot = self_started(&s_rec, &loaded);
	/* Before anything else is written for the boot: it may restart the watch */
	in.tables = takeover_boot(self_slot != BOOT_TARGET_NONE, &resume);
	/* A boot state that does not read is no request and no failures */
	if (boot_state_get(&bs) != 0)
		bs = (struct boot_state){ .trying = BOOT_TARGET_NONE };
	/* A new JBM's trial, this one or one before: settled first, the record read again */
	rc = read_record();
	if (rc == 0) {
		self_boot(&s_rec, self_slot);
		rc = read_record();
	}
	if (rc != 0) {
		wake(true);
		session_fail("Reading the flash", rc);
	}
	/* All JBM can know of phones without a file system: whether there is one to keep them in */
	link_second_address(s_rec.user_ready);
	/*
	 * A new JBM on trial wakes first, even for a silent start, the model and the link told:
	 * it does not wait for the web page, the count cleared where it goes on, JanusOS's start
	 * or JBM's own (launch.c), or by the page where the menu follows (wake_page())
	 */
	if (self_slot != BOOT_TARGET_NONE) {
		unknown = wake(false);
		woken = true;
		/*
		 * One for watches of another screen, confirmed, would leave its user before a
		 * dark one for good, and no other JBM could come in. The restart is the end of its
		 * trial: the one before gives it up
		 */
		if (model_unserved())
			fallback_restart("a JBM for another watch");
		self_confirm(self_slot);
	}
	print_record(&bs);
	in.asked = bs.recovery;
	in.loaded = loaded;
	/* One loaded into RAM is there for its menu, as if asked for: JanusOS is not chosen */
	bs.recovery = in.asked || loaded;
	boot_select(&s_rec, &bs, CONFIG_JANUS_BOOT_FAIL_LIMIT, &pick);
	if (pick.abandon != BOOT_TARGET_NONE) {
		LOG_WRN("JanusOS %c failed its trials, given up", install_slot_name(pick.abandon));
		rc = record_append(BOOT_REC_ABANDONED, pick.abandon, NULL, NULL, BOOT_TARGET_NONE,
				   NULL);
		if (rc != 0) {
			LOG_ERR("the boot record does not write (%d)", rc);
			/*
			 * Nothing else started either, which would drop the slot's count: the next
			 * boot gives it up again, and the menu meanwhile
			 */
			pick.start = BOOT_TARGET_NONE;
			pick.why = BOOT_MENU_FAILING;
		}
		/* Given up at this boot whether or not it wrote: the menu does not offer it */
		s_rec.slot[pick.abandon].abandoned = true;
	}
	/* The flag is cleared before the menu opens, so that it opens once */
	bs.recovery = false;
	if (in.asked && boot_state_set(&bs) != 0)
		LOG_ERR("the boot state does not write");
	/* Stopped watching either way; JanusOS's request comes first */
	keys = keys_menu();
	in.keys = !in.asked && keys;
	if (in.keys)
		LOG_INF("the crown and the down key held at power-on");
	in.failing = pick.why == BOOT_MENU_FAILING ||
		     (pick.why == BOOT_MENU_NONE && install_any(&s_rec));
	in.image_ok = pick.start != BOOT_TARGET_NONE;
	/* Read back here only to start it: where the menu opens whatever it reads, by the menu */
	in.intact = true;
	if (recovery_decide(&in) == RECOVERY_NONE)
		in.intact = session_still_there(&s_rec, pick.start);
	why = recovery_decide(&in);
	LOG_DBG("start: target %u, %s; asked %d, keys %d, loaded %d, failing %d, whole %d",
		pick.start, recovery_key(why), in.asked, in.keys, in.loaded, in.failing, in.intact);
	/*
	 * The JanusOS to start damaged, or the confirmed one failing: the other one started in its
	 * place, without a word, if it is whole, the bad one given up for good; else the menu
	 */
	if (why == RECOVERY_DAMAGED || (why == RECOVERY_FAILED && pick.why == BOOT_MENU_FAILING)) {
		uint8_t bad = why == RECOVERY_DAMAGED ? pick.start : bs.trying;
		uint8_t other = bad <= BOOT_TARGET_JANUS_B ? other_slot(bad) : BOOT_TARGET_NONE;

		if (other != BOOT_TARGET_NONE) {
			LOG_WRN("JanusOS %c %s: given up, starting %c", install_slot_name(bad),
				why == RECOVERY_DAMAGED ? "is damaged" : "keeps failing",
				install_slot_name(other));
			rc = record_append(BOOT_REC_ABANDONED, bad, NULL, NULL, BOOT_TARGET_NONE,
					   NULL);
			if (rc != 0) {
				LOG_ERR("the boot record does not write (%d)", rc);
			} else {
				s_rec.slot[bad].abandoned = true;
				pick.start = other;
				pick.abandon = bad;
				why = RECOVERY_NONE;
			}
		}
	}
	if (why == RECOVERY_NONE) {
		LOG_INF("silent, starting JanusOS");
		if (woken)
			link_stop(LINK_NEXT_OURS);
		/* As far as such a start comes: JBM has done what it is there for */
		if (self_slot == BOOT_TARGET_NONE)
			takeover_mend();
		rc = start_janus(pick.start, &s_rec.slot[pick.start].code);
		if (woken)
			wake_page();
		else
			wake(true);
		session_fail("Starting JanusOS", rc);
	}
	LOG_INF("menu: %s", recovery_key(why));
	if (!woken)
		unknown = wake(false);
	session.known = unknown == NULL;
	session.why = unknown != NULL ? unknown : recovery_why(why);
	session.not_back = fallback_not_back();
	/* A takeover cut: on with the install first, then the menu */
	session.resume = resume;
	/*
	 * The menu's start, the record's choice afresh, a confirmed one that failed among it: read
	 * back while the page finds the watch, and then behind the menu, which does not wait for it
	 */
	if (session.known && !resume)
		session_find(&s_rec);
	wake_page();
	/* Up, and no package taken before the menu opens */
	if (self_slot == BOOT_TARGET_NONE && !loaded)
		takeover_mend();
	launch(session_run(&session));
}

int start_begin(void)
{
	int rc = session_init();
	bool watched, regions;

	if (rc != 0)
		return rc;
	screen_power_init();
	/* The start's thread is watched, not main(): the flash and the charger are read here */
	watched = osal_wdog_watch() == OSAL_OK;
	regions = region_init() == 0;
	osal_wdog_feed();
	/* For a silent start too. On a watch not taken over yet wake() looks for the model */
	charger_if_taken_over();
	/* The screen is off until wake() brings it up */
	power_screen(false);
	if (watched)
		osal_wdog_unwatch();
	/* No flash device over the chip: only read, for the backup, or given back (fallback.h) */
	if (!regions) {
		LOG_INF("no flash device, the flash only backed up");
		s_backup_only = true;
		/* Before the link is up: no package is taken, from the first */
		session_unknown();
	}
	if (osal_thread_create("jbm", run, NULL, CONFIG_JBM_STACK_SIZE, THREAD_PRIO) == NULL ||
	    osal_thread_create("restore", session_restore_run, NULL, CONFIG_JBM_STACK_SIZE,
			       RESTORE_PRIO) == NULL)
		return -ENOMEM;
	return 0;
}
