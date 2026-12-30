// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The charger's current as the screen goes on and off, see screen_power.h.
 */
#include "jbm/front/screen_power.h"

#include "jbm/guard/battery.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* Little with the screen on, which warms the watch too */
#define SCREEN_ON_MA  8
#define SCREEN_OFF_MA 96

/*
 * Around the screen's state and the current that goes with it, so that the last to set the current
 * sets it for the state as it is then. NULL if there was no memory for it: without, then
 */
static osal_mutex_t s_lock;
/* Read without the lock, which is held for as long as the bus takes */
static bool s_screen_on;

/* With s_lock held */
static void set_current(void)
{
	bool on = s_screen_on;
	unsigned int ma = on ? SCREEN_ON_MA : SCREEN_OFF_MA;
	int rc = power_charge_ma(ma);

	/*
	 * At every screen on and off on a watch JBM does not know, which the start says once, and
	 * on one it knows until the charger is set up
	 */
	if (rc == -EACCES)
		LOG_DBG("the charger left as it was found, the screen %s", on ? "on" : "off");
	else if (rc != 0)
		LOG_WRN("charge current not set to %u mA (%d)", ma, rc);
	else
		LOG_INF("charge current set to %u mA, the screen %s", ma, on ? "on" : "off");
}

void screen_power_init(void)
{
	s_lock = osal_mutex_create();
	if (s_lock == NULL)
		LOG_WRN("no memory to keep the current and the screen together");
}

void power_screen(bool on)
{
	(void)osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_screen_on = on;
	set_current();
	(void)osal_mutex_unlock(s_lock);
}

void power_screen_again(void)
{
	(void)osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	set_current();
	(void)osal_mutex_unlock(s_lock);
}

bool screen_power_on(void)
{
	return s_screen_on;
}
