// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Power topics.
 */
#include "datacenter/topics/power.h"

#include "datacenter/fields.h"

static const struct dc_field battery_fields[] = {
	DC_FIELD(struct dc_power_battery, percent, DC_U8),
	DC_FIELD(struct dc_power_battery, charging, DC_U8),
	DC_FIELD(struct dc_power_battery, millivolts, DC_U16),
	DC_FIELD(struct dc_power_battery, supply, DC_U8),
	DC_FIELD(struct dc_power_battery, level, DC_U8),
};

/* In the order of the DC_SAVER_* numbers: the saver_set mask follows them */
static const struct dc_field saver_fields[] = {
	[DC_SAVER_ON] = DC_FIELD(struct dc_power_saver, on, DC_BOOL),
	[DC_SAVER_AVAILABLE] = DC_FIELD(struct dc_power_saver, available, DC_BOOL),
	[DC_SAVER_REASON] = DC_FIELD(struct dc_power_saver, reason, DC_U8),
};

static const struct dc_field profile_fields[] = {
	DC_FIELD(struct dc_power_profile, timeout_s, DC_U16),
	DC_FIELD(struct dc_power_profile, brightness, DC_U8),
	DC_FIELD(struct dc_power_profile, wrist, DC_BOOL),
	DC_FIELD(struct dc_power_profile, slow_advertising, DC_BOOL),
};

static const struct dc_field alert_fields[] = {
	DC_FIELD(struct dc_power_alert, kind, DC_U8),
	DC_FIELD(struct dc_power_alert, percent, DC_U8),
};

DC_STATE_DEFINE(dc_power_battery, "power/battery", struct dc_power_battery, battery_fields);
DC_STATE_DEFINE(dc_power_profile, "power/profile", struct dc_power_profile, profile_fields);
DC_STATE_DEFINE(dc_power_saver, "power/saver", struct dc_power_saver, saver_fields);
DC_EVENT_DEFINE(dc_power_alert, "power/alert", struct dc_power_alert, 4, alert_fields);
DC_SET_DEFINE(dc_power_saver_set, "power/saver_set", struct dc_power_saver, saver_fields);

/* The header's argument struct is what the command takes */
_Static_assert(sizeof(struct dc_power_saver_set) == DC_SET_ARGS_SIZE(struct dc_power_saver),
	       "power/saver_set arguments");
