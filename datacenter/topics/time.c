// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Time topics.
 */
#include "datacenter/topics/time.h"

#include "datacenter/fields.h"

static const struct dc_field clock_fields[] = {
	DC_FIELD(struct dc_time_clock, epoch, DC_U32),
	DC_FIELD(struct dc_time_clock, utc_offset_min, DC_S16),
	DC_FIELD(struct dc_time_clock, year, DC_U16),
	DC_FIELD(struct dc_time_clock, month, DC_U8),
	DC_FIELD(struct dc_time_clock, day, DC_U8),
	DC_FIELD(struct dc_time_clock, weekday, DC_U8),
	DC_FIELD(struct dc_time_clock, hour, DC_U8),
	DC_FIELD(struct dc_time_clock, minute, DC_U8),
	DC_FIELD(struct dc_time_clock, minute_uptime_ms, DC_U32),
};

static const struct dc_field set_fields[] = {
	DC_FIELD(struct dc_time_set, epoch, DC_U32),
};

static const struct dc_field set_local_fields[] = {
	DC_FIELD(struct dc_time_set_local, year, DC_U16),
	DC_FIELD(struct dc_time_set_local, month, DC_U8),
	DC_FIELD(struct dc_time_set_local, day, DC_U8),
	DC_FIELD(struct dc_time_set_local, hour, DC_U8),
	DC_FIELD(struct dc_time_set_local, minute, DC_U8),
	DC_FIELD(struct dc_time_set_local, second, DC_U8),
};

DC_STATE_DEFINE(dc_time_clock, "time/clock", struct dc_time_clock, clock_fields);
DC_COMMAND_DEFINE_FIELDS(dc_time_set, "time/set", struct dc_time_set, 0, set_fields);
DC_COMMAND_DEFINE_FIELDS(dc_time_set_local, "time/set_local", struct dc_time_set_local, 0,
			 set_local_fields);
DC_QUERY_DEFINE(dc_time_zone, "time/zone", sizeof(struct dc_time_zone_key));
