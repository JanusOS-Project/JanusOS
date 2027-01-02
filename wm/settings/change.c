// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * One field of a setting changed from a page (docs/architecture/system-surfaces.md). The fields
 * are the lines of a table; nothing below it knows which there are.
 *
 * A switch counts at once and goes back if the settings service refuses it, as the service is a
 * moment away and a finger is to see the switch move. A choice from a list does not: its mark is
 * bound to the setting itself, and is where the service says. One change of a field is on its way
 * at a time, the newest: the service handles them in order, so the last one stays.
 */

#include "change.h"

#include "../overlay/notice.h"
#include "datacenter/fields.h"
#include "datacenter/topics/settings.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "wm/page_manager.h"

#include <stdlib.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long the settings service may take to reply */
#define REPLY_MS 2000
/* Room for any settings state */
#define STATE_MAX 96

/* 1 for on, as a Switch has it */
struct switches {
	uint8_t raise, vibration, daily, sit, heart;
};

static const struct dc_field switch_fields[] = {
	DC_FIELD(struct switches, raise, DC_BOOL), DC_FIELD(struct switches, vibration, DC_BOOL),
	DC_FIELD(struct switches, daily, DC_BOOL), DC_FIELD(struct switches, sit, DC_BOOL),
	DC_FIELD(struct switches, heart, DC_BOOL),
};

DC_STATE_DEFINE(preferences_switches, "preferences/switches", struct switches, switch_fields);

#define CHANGE(name, topic, member) \
	{ .event = (name), .state = &(topic), .set = &(topic##_set), .field = (member) }

/*
 * What an event of a page changes. The first ones are switches, in the order of switch_fields: the
 * event turns one the other way. The others have the new value with them.
 */
static struct change {
	const char *event;
	const struct dc_topic *state, *set;
	const char *field;
	/* The change that has no reply yet, and what it asks for */
	dc_call_t call;
	int64_t wanted;
	/* The switches' only */
	dc_sub_t sub;
} changes[] = {
	CHANGE("raise", dc_settings_display, "raise_to_wake"),
	CHANGE("vibration", dc_settings_haptics, "on"),
	CHANGE("daily", dc_settings_quiet, "automatic"),
	CHANGE("sit", dc_settings_sit, "on"),
	CHANGE("heart", dc_settings_heart, "on"),
	CHANGE("brightness", dc_settings_display, "brightness"),
	CHANGE("timeout", dc_settings_display, "timeout_s"),
	CHANGE("interval", dc_settings_sit, "interval_min"),
};

#define SWITCHES DC_ARRAY_SIZE(switch_fields)

int64_t change_read(const struct dc_topic *state, const char *field)
{
	const struct dc_field *f = dc_field_find(state, field);
	/* Aligned for any struct */
	union {
		uint64_t align;
		uint8_t b[STATE_MAX];
	} v;
	int64_t value = 0;

	if (f == NULL || state->size > sizeof(v) || dc_read(state, v.b, state->size) != DC_OK)
		return 0;
	(void)dc_field_get_int(f, v.b, &value);
	return value;
}

int change_send(const struct dc_topic *set, const char *field, int64_t value, dc_done_fn reply,
		void *user, dc_call_t *call)
{
	/* Every set command is a mask of the fields that change, and then the state */
	struct {
		uint32_t mask;
		uint8_t v[STATE_MAX];
	} args;
	const struct dc_field *f = dc_field_find(set, field);

	if (f == NULL || !set->masked || set->size > sizeof(args))
		return DC_EINVAL;
	memset(&args, 0, sizeof(args));
	args.mask = 1u << (f - set->fields);
	if (dc_field_set_int(f, args.v, value) != DC_OK)
		return DC_EINVAL;
	return dc_call(set, &args, set->size, gui_dc_exec(), reply, user, REPLY_MS, call);
}

/* What the service says of a field, or what a tap still waits for */
static int64_t shown(const struct change *c)
{
	return c->call ? c->wanted : change_read(c->state, c->field);
}

static void show(void)
{
	struct switches was, now;
	uint8_t *on = (uint8_t *)&now;

	_Static_assert(sizeof(now) == SWITCHES, "a switch is a byte each");
	for (size_t i = 0; i < SWITCHES; i++)
		on[i] = shown(&changes[i]) != 0;
	if (dc_read(&preferences_switches, &was, sizeof(was)) != DC_OK ||
	    memcmp(&was, &now, sizeof(now)) != 0)
		dc_publish(&preferences_switches, &now, sizeof(now));
}

static void on_topic(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	show();
}

static void on_changed(int status, const void *result, void *user)
{
	struct change *c = user;

	(void)result;
	c->call = NULL;
	if (status != DC_OK) {
		LOG_WRN("settings: %s not changed: %d", c->event, status);
		notice_show("@settings.automatic_failed");
	}
	show();
}

static void drop(struct change *c)
{
	if (c->call)
		dc_call_cancel(c->call);
	c->call = NULL;
}

bool change_event(const struct rtm_event *event)
{
	struct change *c = NULL;
	int64_t value;
	char *end;
	int rc;

	for (size_t i = 0; i < DC_ARRAY_SIZE(changes); i++)
		if (!strcmp(event->callback, changes[i].event))
			c = &changes[i];
	if (c == NULL)
		return false;
	/* A tap can come here after its page has gone */
	if (pm_depth() == 0)
		return true;
	if (c < changes + SWITCHES) {
		value = !shown(c);
	} else {
		value = strtol(event->user_data, &end, 10);
		if (end == event->user_data || *end || value == shown(c))
			return true;
	}
	drop(c);
	c->wanted = value;
	rc = change_send(c->set, c->field, value, on_changed, c, &c->call);
	if (rc != DC_OK)
		on_changed(rc, NULL, c);
	else
		show();
	return true;
}

int change_enter(void)
{
	for (size_t i = 0; i < SWITCHES; i++) {
		changes[i].sub = dc_subscribe(changes[i].state, gui_dc_exec(), on_topic, NULL);
		if (!changes[i].sub) {
			LOG_ERR("settings: no memory for %s", preferences_switches.name);
			change_leave();
			return -1;
		}
	}
	show();
	return 0;
}

/* A change on its way goes on without anybody here who waits for it */
void change_leave(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(changes); i++) {
		drop(&changes[i]);
		if (changes[i].sub)
			dc_unsubscribe(changes[i].sub);
		changes[i].sub = NULL;
	}
}
