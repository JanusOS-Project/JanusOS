// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Who sets the clock (docs/architecture/system-surfaces.md): made from the phone there is and from
 * settings/time into one value, which the page shows itself by. A tap on the switch counts at once
 * and is taken back if the settings service refuses it: the service is a moment away, and a finger
 * is to see the switch move. Whatever turns it on closes the page that sets the clock by hand.
 */

#include "automatic.h"

#include "../overlay/notice.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/settings.h"
#include "datetime.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "phone.h"
#include "wm/page_manager.h"

#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long the settings service may take to reply */
#define REPLY_MS 2000

struct clock {
	/* An enum clock_mode */
	uint8_t mode;
	/* Whether that is CLOCK_AUTOMATIC: a Switch is on at 1 */
	uint8_t automatic;
};

static const struct dc_field clock_fields[] = {
	DC_FIELD(struct clock, mode, DC_U8),
	DC_FIELD(struct clock, automatic, DC_BOOL),
};

DC_STATE_DEFINE(preferences_clock, "preferences/clock", struct clock, clock_fields);

static dc_sub_t link_sub, time_sub;
/* What the page shows */
static enum clock_mode shown;
/* The change that has no reply yet, and what it asks for */
static dc_call_t changing;
static bool wanted;

enum clock_mode automatic_mode(void)
{
	struct dc_settings_time time = { .automatic = 1 };

	if (!phone_known())
		return CLOCK_NO_PHONE;
	dc_read(&dc_settings_time, &time, sizeof(time));
	return time.automatic ? CLOCK_AUTOMATIC : CLOCK_BY_HAND;
}

static void show(enum clock_mode mode)
{
	const struct clock now = { .mode = (uint8_t)mode, .automatic = mode == CLOCK_AUTOMATIC };

	shown = mode;
	dc_publish(&preferences_clock, &now, sizeof(now));
	if (mode == CLOCK_AUTOMATIC)
		datetime_taken();
}

/* What the services say, or what a tap still waits for */
static void update(void)
{
	enum clock_mode mode = automatic_mode();

	if (mode != CLOCK_NO_PHONE && changing)
		mode = wanted ? CLOCK_AUTOMATIC : CLOCK_BY_HAND;
	if (mode != shown)
		show(mode);
}

static void on_topic(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	update();
}

static void on_changed(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	changing = NULL;
	if (status != DC_OK) {
		LOG_WRN("settings: who sets the clock is not changed: %d", status);
		notice_show("@settings.automatic_failed");
	}
	update();
}

static void drop(void)
{
	if (changing)
		dc_call_cancel(changing);
	changing = NULL;
}

/*
 * One change at a time, the newest: a tap while the one before it has no reply yet takes its
 * place. The service may have got that one already; it handles the two in order, and the last one
 * stays.
 */
void automatic_toggle(void)
{
	struct dc_settings_time_set change = { .mask = 1u << DC_TIME_AUTOMATIC };
	int rc;

	/* A tap can come here after its page has gone, and the phone with its row */
	if (pm_depth() == 0 || shown == CLOCK_NO_PHONE)
		return;
	drop();
	wanted = shown != CLOCK_AUTOMATIC;
	change.v.automatic = wanted;
	rc = dc_call(&dc_settings_time_set, &change, sizeof(change), gui_dc_exec(), on_changed,
		     NULL, REPLY_MS, &changing);
	if (rc != DC_OK)
		on_changed(rc, NULL, NULL);
	else
		update();
}

int automatic_enter(void)
{
	link_sub = dc_subscribe(&dc_phone_link, gui_dc_exec(), on_topic, NULL);
	time_sub = dc_subscribe(&dc_settings_time, gui_dc_exec(), on_topic, NULL);
	if (!link_sub || !time_sub) {
		LOG_ERR("settings: no memory for %s", preferences_clock.name);
		automatic_leave();
		return -1;
	}
	show(automatic_mode());
	return 0;
}

/* A change on its way goes on without anybody here who waits for it */
void automatic_leave(void)
{
	drop();
	if (link_sub)
		dc_unsubscribe(link_sub);
	if (time_sub)
		dc_unsubscribe(time_sub);
	link_sub = NULL;
	time_sub = NULL;
}
