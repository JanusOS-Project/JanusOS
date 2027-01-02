// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Health topics.
 */
#include "datacenter/topics/health.h"

#include "datacenter/fields.h"

static const struct dc_field hr_fields[] = {
	DC_FIELD(struct dc_health_hr, bpm, DC_U16),
	DC_FIELD(struct dc_health_hr, confidence, DC_U8),
	DC_FIELD(struct dc_health_hr, at, DC_U32),
};

static const struct dc_field steps_fields[] = {
	DC_FIELD(struct dc_health_steps, steps, DC_U32),
	DC_FIELD(struct dc_health_steps, goal, DC_U32),
	DC_FIELD(struct dc_health_steps, meters, DC_U32),
	DC_FIELD(struct dc_health_steps, kcal, DC_U32),
};

static const struct dc_field measure_fields[] = {
	DC_FIELD(struct dc_health_hr_measure, state, DC_U8),
};

static const struct dc_field live_fields[] = {
	DC_FIELD(struct dc_health_hr_live, on, DC_BOOL),
};

/* A day's resting rate, by how many days ago it was */
#define RESTING(ago)                                                                \
	{ .name = "resting" #ago,                                                   \
	  .type = DC_U8,                                                            \
	  .offset = (uint16_t)(offsetof(struct dc_health_hr_day, resting) + (ago)), \
	  .size = 1 }

static const struct dc_field day_fields[] = {
	DC_FIELD(struct dc_health_hr_day, day, DC_U32),
	DC_FIELD(struct dc_health_hr_day, low, DC_U8),
	DC_FIELD(struct dc_health_hr_day, high, DC_U8),
	RESTING(0),
	RESTING(1),
	RESTING(2),
	RESTING(3),
	RESTING(4),
	RESTING(5),
	RESTING(6),
};

_Static_assert(DC_HR_DAYS == 7, "a field for each day");

DC_STATE_DEFINE(dc_health_hr, "health/hr", struct dc_health_hr, hr_fields);
DC_STATE_DEFINE(dc_health_steps, "health/steps", struct dc_health_steps, steps_fields);
DC_STATE_DEFINE(dc_health_hr_measure, "health/hr_measure", struct dc_health_hr_measure,
		measure_fields);
DC_QUERY_DEFINE(dc_health_history, "health/history", sizeof(uint32_t));
DC_COMMAND_DEFINE_FIELDS(dc_health_hr_live, "health/hr_live", struct dc_health_hr_live, 0,
			 live_fields);
DC_STATE_DEFINE(dc_health_hr_day, "health/hr_day", struct dc_health_hr_day, day_fields);
DC_QUERY_DEFINE(dc_health_hr_history, "health/hr_history", sizeof(uint32_t));

static const struct dc_field raise_fields[] = {
	DC_FIELD(struct dc_health_raise, at_ms, DC_U32),
};

DC_EVENT_DEFINE(dc_health_raise, "health/raise", struct dc_health_raise, 2, raise_fields);

static const struct dc_field turn_fields[] = {
	DC_FIELD(struct dc_health_turn, at_ms, DC_U32),
	DC_FIELD(struct dc_health_turn, over, DC_BOOL),
};

DC_EVENT_DEFINE(dc_health_turn, "health/turn", struct dc_health_turn, 2, turn_fields);

static const struct dc_field lower_fields[] = {
	DC_FIELD(struct dc_health_lower, since_ms, DC_U32),
	DC_FIELD(struct dc_health_lower, at_ms, DC_U32),
	DC_FIELD(struct dc_health_lower, cancel, DC_BOOL),
	DC_FIELD(struct dc_health_lower, put_back, DC_BOOL),
};

DC_EVENT_DEFINE(dc_health_lower, "health/lower", struct dc_health_lower, 2, lower_fields);

static const struct dc_field sat_fields[] = {
	DC_FIELD(struct dc_health_sat, minutes, DC_U16),
};

DC_EVENT_DEFINE(dc_health_sat, "health/sat", struct dc_health_sat, 1, sat_fields);

static const struct dc_field goal_fields[] = {
	DC_FIELD(struct dc_health_goal, steps, DC_U32),
};

DC_EVENT_DEFINE(dc_health_goal, "health/goal", struct dc_health_goal, 1, goal_fields);
