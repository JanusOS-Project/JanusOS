// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the web page of the simulator shows of JBM: its version, the battery as the session last
 * read it, and whether a client is asked about, under the names and with the fields that JanusOS's
 * data center has for them (main/sim/page.c).
 */
#include "sim_cmd.h"

#include "jbm/session/view.h"
#include "jbm_version.h"
#include "screen.h"

#include "lvgl.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/charger.h>

#include <stdio.h>
#include <string.h>

#define LOOK_MS 200

static const struct device *const s_charger = DEVICE_DT_GET(DT_ALIAS(charger0));

/* A value, if it is another than the one told, which is of the same size */
static void tell(const char *name, char *told, size_t size, const char *now)
{
	if (!strcmp(now, told))
		return;
	snprintf(told, size, "%s", now);
	screen_value(name, now);
}

static void look(lv_timer_t *timer)
{
	static char battery[40], asked[40];
	union charger_propval status;
	struct jbm_view v;
	char now[40];
	bool full, asks;

	LV_UNUSED(timer);
	session_view(&v);
	asks = v.screen == JBM_CLIENT_ASK;
	/* As enum dc_pairing_state numbers them: idle, and asking */
	snprintf(now, sizeof(now), "state=%d number=%u", asks, asks ? (unsigned int)v.number : 0);
	tell("phone/pairing", asked, sizeof(asked), now);
	if (v.battery < 0)
		return;
	/* JBM has no use for it: whether the charger has nothing left to do */
	full = v.charging && charger_get_prop(s_charger, CHARGER_PROP_STATUS, &status) == 0 &&
	       status.status == CHARGER_STATUS_FULL;
	/* As enum dc_charge_state numbers them */
	snprintf(now, sizeof(now), "percent=%d charging=%d", v.battery, v.charging ? 1 + full : 0);
	tell("power/battery", battery, sizeof(battery), now);
}

void sim_page_start(uint32_t epoch)
{
	/* JBM has no clock */
	LV_UNUSED(epoch);
	if (lv_timer_create(look, LOOK_MS, NULL) == NULL)
		sim_echo_error("page: out of memory, the battery is not told\n");
	screen_value("program", "name=jbm version=" JBM_VERSION_FULL);
}
