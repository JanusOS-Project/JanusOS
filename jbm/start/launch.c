// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Leaving JBM, see start_internal.h: every way out of it but the restore's and a restart deep in
 * a job, which the guard does (power_restart()), goes from here.
 */
#include "start_internal.h"

#include "jbm/start/fallback.h"
#include "jbm/start/power.h"
#include "jbm/jobs/install.h"
#include "jbm/jobs/ram.h"
#include "jbm/guard/region.h"
#include "jbm/guard/restart.h"

#include "boot/boot.h"
#include "boot/state.h"
#include "osal/osal.h"

#include <zephyr/logging/log.h>

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* The last screen before the watch powers off stays this long */
#define POWER_OFF_MS 3000u

int start_janus(uint8_t slot, const struct boot_rec_image *code)
{
	struct boot_state bs;
	bool touch;
	int rc;

	/*
	 * Held into JanusOS: a restore confirmed meanwhile waits, and JanusOS starts all the same
	 */
	rc = region_hold();
	if (rc != 0)
		return rc;
	/* JBM leaves: whether JanusOS comes up is the count of fails' */
	fallback_clear("starting JanusOS");
	rc = boot_state_get(&bs);
	bs.recovery = false;
	/* A watch JBM installs on: never one to stay on without an end (fallback.h) */
	bs.stay = false;
	if (bs.trying != slot) {
		bs.trying = slot;
		bs.fails = 0;
	}
	/* JanusOS clears the count once it is up (boot_state_up()) */
	if (bs.fails < BOOT_STATE_FAILS_MAX)
		bs.fails++;
	if (rc == 0)
		rc = boot_state_set(&bs);
	if (rc == 0 || rc == -ENODEV) {
		LOG_INF("starting JanusOS %c, try %u of %d", install_slot_name(slot), bs.fails,
			CONFIG_JANUS_BOOT_FAIL_LIMIT);
		LOG_DBG("%u bytes, checksum 0x%08x", (unsigned int)code->len,
			(unsigned int)code->crc);
		touch = touch_stop();
		rc = boot_trial_start(slot, code);
		if (touch)
			touch_start();
	}
	region_release();
	return rc;
}

/* A program loaded into RAM (ram.h), started where it is linked; held as start_janus() holds */
static int start_ram(void)
{
	int rc = region_hold();
	bool touch;

	if (rc == 0) {
		fallback_clear("starting the program");
		touch = touch_stop();
		rc = ram_start();
		if (touch)
			touch_start();
		region_release();
	}
	return rc;
}

void launch(struct session_result r)
{
	switch (r.end) {
	case SESSION_POWER_OFF:
		osal_sleep_ms(POWER_OFF_MS);
		power_turn_off();
	case SESSION_START_JANUS:
		session_fail("Starting JanusOS", start_janus(r.slot, &r.code));
	case SESSION_START_RAM:
		session_fail("Starting the program", start_ram());
	case SESSION_RESTART:
	default:
		power_restart();
	}
}
