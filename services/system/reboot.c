// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The command system/reboot, into JanusOS again or into JBM's recovery menu, on the system work
 * queue: handled from services_start() on, so a restart is never refused as not ready. The services
 * store what they have to first, svc_stopping(), which takes a second at most; with
 * CONFIG_JANUS_COMPANION it ends the link as well, in 1.2 s more at most.
 */
#include "core/svc.h"
#include "system/reboot_hw.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "osal/log.h"
#ifdef CONFIG_JANUS_BOOT
#include "boot/state.h"
#endif

#include <errno.h>

LOG_MODULE_DECLARE(reboot, CONFIG_JANUS_REBOOT_LOG_LEVEL);

#ifdef CONFIG_JANUS_COMPANION
/* Whether there is a place to ask JBM for its menu in: without one the watch does not restart */
static int menu(void)
{
#ifdef CONFIG_JANUS_BOOT
	struct boot_state st;

	return boot_state_get(&st);
#else
	return -ENOTSUP;
#endif
}
#endif

static void on_reboot(dc_call_t call, const void *args, void *user)
{
	const struct dc_system_reboot *a = args;
	int rc = -ENOTSUP;

	(void)user;
#ifdef CONFIG_JANUS_COMPANION
	/* Before svc_stopping(): the link would not come back */
	if (a->recovery) {
		rc = menu();
		if (rc != 0) {
			LOG_ERR("no recovery menu (%d)", rc);
			dc_reply(call, DC_ENOENT, NULL);
			return;
		}
	}
#endif
	svc_stopping();
	if (!a->recovery) {
		LOG_INF("now");
		reboot_hw_now();
	}
#ifdef CONFIG_JANUS_BOOT
	rc = boot_state_reboot_recovery();
#endif
	LOG_ERR("cannot ask for the recovery menu (%d)", rc);
	dc_reply(call, DC_ENOENT, NULL);
}

int reboot_start(void)
{
	if (dc_command_handle(&dc_system_reboot, svc_system_ex(), on_reboot, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_system_reboot.name);
		return -1;
	}
	return 0;
}
