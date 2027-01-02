// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Which topics are behind what a protocol asks to hear of. Only those are subscribed to, so that a
 * phone that wants nothing costs nothing.
 */
#include "host/host.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"

#include <errno.h>

static const struct {
	const struct dc_topic *topic;
	unsigned int what;
} s_topics[] = {
	{ &dc_power_battery, COMPANION_BATTERY },
	{ &dc_health_steps, COMPANION_TODAY },
	{ &dc_health_hr, COMPANION_TODAY },
	{ &dc_settings_display, COMPANION_SETTINGS },
	{ &dc_settings_locale, COMPANION_SETTINGS },
	{ &dc_settings_device, COMPANION_SETTINGS },
	{ &dc_settings_health, COMPANION_SETTINGS },
	{ &dc_settings_time, COMPANION_SETTINGS },
	{ &dc_settings_quiet, COMPANION_SETTINGS },
	{ &dc_settings_haptics, COMPANION_SETTINGS },
	{ &dc_settings_sit, COMPANION_SETTINGS },
	{ &dc_settings_heart, COMPANION_SETTINGS },
	{ &dc_phone_locate, COMPANION_LOCATE },
	{ &dc_system_boot_manager, COMPANION_BOOT_MANAGER },
};

_Static_assert(DC_ARRAY_SIZE(s_topics) == WATCH_TOPICS, "a session's subscriptions");

static void on_change(const struct dc_topic *t, const void *data, void *user)
{
	struct companion_session *s = user;

	(void)data;
	if (!s->live || s->ending)
		return;
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_topics); i++) {
		if (s_topics[i].topic == t)
			s->proto->changed(s, s_topics[i].what);
	}
}

int feature_watch(struct companion_session *s, unsigned int what)
{
	int rc = 0;

	for (size_t i = 0; i < DC_ARRAY_SIZE(s_topics); i++) {
		bool wanted = (s_topics[i].what & what) != 0;

		if (!wanted && s->subs[i] != NULL) {
			dc_unsubscribe(s->subs[i]);
			s->subs[i] = NULL;
		} else if (wanted && s->subs[i] == NULL) {
			s->subs[i] = dc_subscribe(s_topics[i].topic, host_exec(), on_change, s);
			if (s->subs[i] == NULL)
				rc = -ENOMEM;
		}
	}
	return rc;
}
