// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The restore of the watch's own firmware, on a thread of its own, see session.h: confirmed over
 * the menu (session_restore_ask()), checked, then written (jbm/jobs/restore.h). A flash that is
 * only read, with no flash device to write through, is given back by the way back alone, at the
 * next start, before any driver (jbm/start/early_back.c), and so is any with a backup table that
 * does not read or agree, whose slots only the way back can tell: here it is only asked for, and
 * the watch restarted. All the checks are made there, and what they found is said in the menu.
 */
#include "session_internal.h"

#include "jbm/jobs/restore.h"
#include "jbm/guard/region.h"

#include "boot/state.h"
#include "osal/log.h"

#include <errno.h>
#include <stdio.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* The last screen before the watch restarts stays this long */
#define RESTART_MS 3000u

/*
 * The restore failed, rc, JBM stopped already: said on the screen, until the user
 * restarts the watch, from the screen or the web page, the link still up for a watch whose
 * screen does not work. Whether the table the boot loader goes by still starts JBM,
 * as the checks before the restore read it again, is said too: if not, the restart may start
 * neither.
 */
static _Noreturn void restore_failed(int rc, enum model m)
{
	static char failed[64];
	const char *why;
	bool safe;

	LOG_ERR("restoring failed (%d)", rc);
	safe = restore_check(m, &why) == 0;
	LOG_INF("the table the boot loader goes by %s",
		safe ? "still starts a program" : "may not start one");
	snprintf(failed, sizeof(failed),
		 safe ? "Writing the table failed (%d)." :
			"Writing the table failed (%d): it may not start.",
		 rc);
	view_restore(RESTORE_RUNNING, JBM_RESTORE_FAILED, failed);
	restore_wait_go();
	/* Whichever program the table starts now */
	restart(LINK_NEXT_OTHER);
}

/*
 * The way back asked for, as after as many starts that did not come up as JBM lets be: 0, the watch
 * then to be restarted; or an error, and why
 */
static int ask_back(const char **why)
{
	int rc = boot_state_set_from0(CONFIG_JBM_START_LIMIT);

	if (rc != 0) {
		LOG_ERR("the way back not asked for (%d)", rc);
		*why = "The watch does not keep it over a restart.";
	}
	return rc;
}

/*
 * Each time it is confirmed, checked first, refused if the checks fail; else the install
 * stopped, the backup table written and the watch restarted. The link is stopped only for the
 * restart: if the write fails, the web page reads why and restarts it.
 */
void session_restore_run(void *arg)
{
	static char low[64];
	const char *why;
	bool detected, plugged, way_back;
	enum model m;
	int rc, pct;

	(void)arg;
	(void)osal_wdog_watch();
	for (;;) {
		restore_wait_go();
		LOG_INF("restoring the watch's own firmware");
		detected = view_model(&m);
		way_back = view_read_only() || restore_backup_torn();
		/* As the session's thread last read it: the battery is read on that thread only */
		osal_mutex_lock(session_lock, OSAL_WAIT_FOREVER);
		view_battery_locked(&pct, &plugged);
		osal_mutex_unlock(session_lock);
		/*
		 * The model is read from the flash first, with what restore_check() reads with. On
		 * a watch it does not know, the restore's one table is all it ever writes: whatever
		 * the battery
		 */
		why = detected && !model_installable(m) ? NULL :
							  power_why(pct, plugged, low, sizeof(low));
		if (why != NULL) {
			rc = -EAGAIN;
		} else if (!detected) {
			why = "The watch is still being checked.";
			rc = -EAGAIN;
		} else {
			rc = way_back ? ask_back(&why) : restore_check(m, &why);
		}
		if (rc != 0) {
			view_restore(RESTORE_ASKED, JBM_RESTORE_REFUSED, why);
			continue;
		}
		region_stop();
		rc = way_back ? 0 : restore_write();
		if (rc != 0)
			restore_failed(rc, m);
		LOG_INF("restarting %s",
			way_back ? "for the way back" : "into the watch's own firmware");
		osal_sleep_ms(RESTART_MS);
		/*
		 * Again: the menu may have written the boot state as it was before. Given back, JBM
		 * does not stay either (jbm/start/fallback.h): put on again later, it is a new one
		 */
		(void)(way_back ? ask_back(&why) : boot_state_clear_from0(false));
		restart(LINK_NEXT_OTHER);
	}
}
