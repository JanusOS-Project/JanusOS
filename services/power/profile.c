// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Publish effective power settings without storing temporary restrictions.
 */

#include "core/svc.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "power/preferences.h"
#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(svc_power, CONFIG_JANUS_SVC_POWER_LOG_LEVEL);

/* One owner on the system executor. The latest values also cover late
 * settings loads and a charger edge coalesced with a saver change. */
static void refresh(const struct dc_topic *topic, const void *data, void *user)
{
	struct dc_settings_display preferences;
	struct dc_power_saver saver;
	struct dc_power_profile previous, profile;
	struct power_preferences limits;

	(void)topic;
	(void)data;
	(void)user;
	if (dc_read(&dc_settings_display, &preferences, sizeof(preferences)) != DC_OK ||
	    dc_read(&dc_power_saver, &saver, sizeof(saver)) != DC_OK)
		return;
	limits = power_effective(
		(struct power_preferences){
			.seconds = preferences.timeout_s,
			.percent = preferences.brightness,
			.wrist = preferences.raise_to_wake,
		},
		saver.on);
	/* Zero the padding too, as the whole is compared. */
	memset(&profile, 0, sizeof(profile));
	profile.timeout_s = limits.seconds;
	profile.brightness = limits.percent;
	profile.wrist = limits.wrist;
	profile.slow_advertising = saver.on;
	if (dc_read(&dc_power_profile, &previous, sizeof(previous)) == DC_OK &&
	    !memcmp(&profile, &previous, sizeof(profile)))
		return;
	if (dc_publish(&dc_power_profile, &profile, sizeof(profile)) != DC_OK)
		LOG_WRN("power profile unavailable");
}

int power_profile_start(void)
{
	dc_exec_t ex = svc_system_ex();

	if (!dc_subscribe(&dc_settings_display, ex, refresh, NULL) ||
	    !dc_subscribe(&dc_power_saver, ex, refresh, NULL))
		return -1;
	return 0;
}
