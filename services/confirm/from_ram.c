// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * services/confirm.h for a RAM image (CONFIG_JANUS_RAM_IMAGE), in confirm.c's place. It runs beside
 * whatever the flash holds, and whatever JBM counts of the JanusOS installed there: it is no
 * slot's, however it was started. So it confirms nothing, clears no count of failed starts, takes
 * no partition for its own, and does not even read the table and the boot record, which another
 * vendor's flash does not have. So it does not know either which JBM is in the flash, if one is.
 */
#include "services/confirm.h"

#include "boot/boot.h"
#include "boot/record.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(boot, CONFIG_JANUS_BOOT_LOG_LEVEL);

/* /user is in RAM: never to be left alone */
bool confirm_boot(void)
{
	uint8_t started;

	/* What JBM said of this start is taken: the next program would find it as said of itself */
	(void)boot_started_as(&started);
	LOG_INF("runs from RAM, confirming nothing");
	return false;
}

void confirm_start(void)
{
	static const struct dc_system_boot_manager unknown;

	if (dc_publish(&dc_system_boot_manager, &unknown, sizeof(unknown)) != DC_OK)
		LOG_ERR("cannot publish %s", dc_system_boot_manager.name);
}

void confirm_ui_up(void)
{
}

/* The installed one's may be; this one's is new at every start, and no phone's keys are on it */
bool confirm_user_ready(void)
{
	return false;
}

uint8_t confirm_running_slot(void)
{
	return BOOT_TARGET_NONE;
}
