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

DC_STATE_DEFINE(dc_health_hr, "health/hr", struct dc_health_hr, hr_fields);
DC_STATE_DEFINE(dc_health_steps, "health/steps", struct dc_health_steps, steps_fields);
DC_STATE_DEFINE(dc_health_hr_measure, "health/hr_measure", struct dc_health_hr_measure,
		measure_fields);
DC_QUERY_DEFINE(dc_health_history, "health/history", sizeof(uint32_t));
DC_COMMAND_DEFINE(dc_health_hr_start, "health/hr_start", 0, 0);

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
