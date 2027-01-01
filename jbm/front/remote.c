// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM as the web page sees and answers it (remote.h): session_view() as a dfu_view,
 * and the page's answers to session_answer(), as the screen's buttons give them, each only on
 * the screen it was given for, or the one under the restore's; the restart, powering off and
 * back to the menu on any screen but the restore's under way.
 */
#include "jbm/front/remote.h"

#include "jbm/guard/bytes.h"
#include "jbm/session/view.h"
#include "osal/log.h"

#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

static void view(struct dfu_view *d, void *user)
{
	struct jbm_view v;

	(void)user;
	session_view(&v);
	memset(d, 0, sizeof(*d));
	d->seq = v.seq;
	d->screen = (uint8_t)v.screen;
	d->battery = v.battery >= 0 && v.battery <= 100 ? (uint8_t)v.battery : 0xff;
	d->flags = (v.charging ? DFU_VIEW_CHARGING : 0) | (v.can_boot ? DFU_VIEW_CAN_BOOT : 0) |
		   (v.can_install ? DFU_VIEW_CAN_INSTALL : 0) |
		   (v.installed ? DFU_VIEW_INSTALLED : 0) |
		   (v.backup_only ? DFU_VIEW_BACKUP_ONLY : 0) |
		   (v.no_backup ? DFU_VIEW_NO_BACKUP : 0) |
		   (v.taken_over ? DFU_VIEW_TAKEN_OVER : 0) |
		   (v.screen == JBM_BACKING_UP && !v.started ? DFU_VIEW_BACKUP_WAIT : 0);
	d->percent = v.percent >= 0 && v.percent <= 100 ? (uint8_t)v.percent : 0;
	/* On the menu the count is of the JanusOS still to be read back: 0 of 1 (dfu.h) */
	d->done = v.screen == JBM_MENU ? 0 : (uint16_t)MIN(v.done, UINT16_MAX);
	d->total = v.screen == JBM_MENU ? v.checking : (uint16_t)MIN(v.total, UINT16_MAX);
	snprintf(d->why, sizeof(d->why), "%s", v.why);
}

/*
 * Taken only on the screen it was given on, or the one under the restore's: the page may not
 * have seen the watch move on. The restart, powering off and the menu are the same on every
 * screen, and taken on any, but while the restore writes, which nothing stops.
 */
static int answer(uint8_t a, uint8_t screen, void *user)
{
	struct jbm_view v;
	bool control = a == JBM_REBOOT || a == JBM_SHUT_DOWN || a == JBM_TO_MENU;

	(void)user;
	session_view(&v);
	if (control && v.screen == JBM_RESTORING) {
		LOG_INF("the web page answers %u while the restore writes: refused", a);
		return DFU_ERR_UNEXPECT_STATE;
	}
	if ((!control && screen != (uint8_t)v.screen && screen != (uint8_t)v.below) ||
	    (a == REMOTE_RESTORE_ITEM && v.below != JBM_MENU)) {
		LOG_INF("the web page answers %u to screen %u, not the one shown", a, screen);
		return DFU_ERR_UNEXPECT_STATE;
	}
	if (a == JBM_BACKUP && v.no_backup) {
		LOG_ERR("the web page asks to back up a flash that does not read: refused");
		return DFU_ERR_UNEXPECT_STATE;
	}
	if (a == REMOTE_RESTORE_ITEM && v.no_backup) {
		LOG_WRN("the web page asks to restore a flash that does not read: refused");
		return DFU_ERR_UNEXPECT_STATE;
	}
	if (a == REMOTE_RESTORE_ITEM && v.taken_over) {
		LOG_WRN("the web page asks to restore a watch taken over: refused");
		return DFU_ERR_UNEXPECT_STATE;
	}
	if (a == REMOTE_RESTORE_ITEM) {
		LOG_INF("the web page asks to restore");
		session_restore_ask();
		return DFU_ERR_NONE;
	}
	if (a < JBM_CANCEL || a > JBM_TO_MENU)
		return DFU_ERR_PARAMETER_INVALID;
	LOG_INF("the web page answers %u", a);
	session_answer((enum jbm_answer)a);
	/* Refused there, and the page, which has the button all the same, is told that it was */
	return a == JBM_SHUT_DOWN && !v.can_power_off ? DFU_ERR_UNEXPECT_STATE : DFU_ERR_NONE;
}

const struct dfu_remote remote_jbm = {
	.view = view,
	.answer = answer,
};
