// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a destination needs of the connected phone, need.h. A destination that is opened goes by the
 * topic as it is. One that runs gets some time when the phone goes away, since phones lose the
 * connection and come back. That time passes while the screen is dark too, as the topic is heard
 * of then.
 */
#include "need.h"

#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "gui/gui.h"
#include "gui/text.h"
#include "osal/log.h"
#include "osal/time.h"

#include <stddef.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* How long a phone may be gone from a destination that runs. After a start, how long it may be
 * unknown whether there is one before the user is told so */
#define PATIENCE_MS 10000

/* The part of the page for each value of a feature. DC_FEATURE_READY has none */
static const char *const s_parts[] = {
	[DC_FEATURE_UNKNOWN] = "unknown", [DC_FEATURE_UNPAIRED] = "unpaired",
	[DC_FEATURE_AWAY] = "away",	  [DC_FEATURE_MISSING] = "missing",
	[DC_FEATURE_NEVER] = "never",
};

static struct dc_phone_features s_features;
/* By a field's offset: since when it is not ready, in osal_time_ms() */
static uint32_t s_since[sizeof(struct dc_phone_features)];

static uint8_t at(const struct dc_phone_features *features, size_t offset)
{
	return ((const uint8_t *)features)[offset];
}

static void changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_phone_features *now = payload;

	(void)topic;
	(void)user;
	for (size_t i = 0; i < sizeof(*now); i++) {
		if (at(&s_features, i) == DC_FEATURE_READY && at(now, i) != DC_FEATURE_READY)
			s_since[i] = osal_time_ms();
	}
	s_features = *now;
}

void need_start(void)
{
	uint32_t now = osal_time_ms();

	for (size_t i = 0; i < DC_ARRAY_SIZE(s_since); i++)
		s_since[i] = now;
	/* Before the first publication everything is unknown, as in the topic */
	(void)dc_read(&dc_phone_features, &s_features, sizeof(s_features));
	if (!dc_subscribe(&dc_phone_features, gui_dc_exec(), changed, NULL))
		LOG_WRN("cannot follow what the phone can do");
}

/* The value of what app needs, and whether it has not been ready for longer than that takes */
static enum dc_phone_feature state_of(const struct apps_desc *app, bool *long_ago)
{
	const struct dc_field *f = dc_field_find(&dc_phone_features, app->needs);

	/* The catalog has none like that (apps_validate()) */
	if (f == NULL)
		return DC_FEATURE_UNKNOWN;
	*long_ago = osal_time_ms() - s_since[f->offset] >= PATIENCE_MS;
	return (enum dc_phone_feature)at(&s_features, f->offset);
}

bool need_waits(const struct apps_desc *app, bool running)
{
	bool long_ago = true;
	enum dc_phone_feature state;

	if (app == NULL || app->needs == NULL)
		return false;
	state = state_of(app, &long_ago);
	if (state == DC_FEATURE_READY)
		return false;
	if (running && (state == DC_FEATURE_AWAY || state == DC_FEATURE_UNKNOWN))
		return long_ago;
	return true;
}

void need_show(lv_obj_t *view, const struct apps_desc *app)
{
	bool long_ago = true;
	enum dc_phone_feature state = state_of(app, &long_ago);
	/* Just after a start the watch does not know yet, and says nothing it would take back */
	bool silent = state == DC_FEATURE_UNKNOWN && !long_ago;

	/* The line stays until the destination takes its place */
	if (state == DC_FEATURE_READY)
		return;
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_parts); i++) {
		lv_obj_t *part = s_parts[i] ? lv_obj_find_by_name(view, s_parts[i]) : NULL;
		bool hidden = i != (size_t)state || silent;

		if (part && lv_obj_is_hidden(part) != hidden)
			lv_obj_set_hidden(part, hidden);
	}
}

int need_fill(lv_obj_t *view, const struct apps_desc *app)
{
	const char *title = app->title && *app->title ? app->title : app->name;
	lv_obj_t *label = lv_obj_find_by_name(view, "title");

	if (!label || !lv_obj_has_class(label, &lv_label_class))
		return -1;
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_parts); i++) {
		lv_obj_t *part = s_parts[i] ? lv_obj_find_by_name(view, s_parts[i]) : NULL;

		if (s_parts[i] && !part)
			return -1;
		if (part)
			lv_obj_set_hidden(part, true);
	}
	/* As the launcher has it: an entry of the language in use, or the text itself */
	if (*title == '@' ? gui_text_bind(label, title) : gui_text_set(label, title))
		return -1;
	need_show(view, app);
	return 0;
}
