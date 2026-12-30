// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the web page of the simulator shows of JanusOS: the values of the data center it has
 * controls for, each as it comes, for the page to show the watch as it is rather than what was
 * clicked last. And what a page needs that a script does not: the host's time, a screen that goes
 * dark by itself, and nothing on the watch that nobody has put there: no steps, and no phone but
 * one paired on the page before.
 */
#include "sim_cmd.h"

#include "fake_data.h"
#include "janus_version.h"
#include "port.h"
#include "screen.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/face.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#ifdef CONFIG_JANUS_SERVICES
#include "services/services.h"
#endif

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <stdio.h>

LOG_MODULE_DECLARE(port, CONFIG_JANUS_PORT_LOG_LEVEL);

static const struct dc_topic *const s_topics[] = {
	&dc_face_watchface, &dc_settings_locale, &dc_health_steps,
	&dc_time_clock,	    &dc_power_battery,	 &dc_phone_link,
	&dc_phone_pairing,  &dc_phone_locate,	 &dc_phone_features,
};

/* On the gui thread, whose the lines to the bridge are */
static void on_value(const struct dc_topic *t, const void *data, void *user)
{
	char text[200];

	(void)user;
	if (dc_format(t, data, text, sizeof(text)) != DC_OK)
		return;
	screen_value(t->name, text);
}

void sim_page_start(uint32_t epoch)
{
	char args[40];
	int rc;

	/* Set as a phone would set it: the time service takes it from here */
	snprintf(args, sizeof(args), "call time/set %u", (unsigned int)epoch);
	(void)sim_cmd("dc", args, &rc);
	port_input_stay_lit(false);
#ifdef CONFIG_JANUS_SERVICES
	/* What the sensor has as it powers on is there for scripts */
	services_set_steps(0);
#endif
#ifndef CONFIG_JANUS_COMPANION
	fake_phone_keep();
#endif
	for (size_t i = 0; i < ARRAY_SIZE(s_topics); i++) {
		if (dc_subscribe(s_topics[i], gui_dc_exec(), on_value, NULL) == NULL)
			LOG_ERR("the page is not told %s", s_topics[i]->name);
	}
	/*
	 * The program is up; its values follow in the turns to come. With a link for real ones
	 * there is no phone to play
	 */
	screen_value("program", IS_ENABLED(CONFIG_JANUS_WEBLINK) ?
					"name=janus version=" JANUS_VERSION_FULL " phone=0" :
					"name=janus version=" JANUS_VERSION_FULL " phone=1");
}
