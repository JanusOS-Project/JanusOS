/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The settings service's table, inside services/settings only: which states it keeps, the
 * command that changes each, their defaults and their range checks.
 *
 * Each field of a state is stored under its own key, "settings/<key>/<field>", e.g.
 * "settings/display/brightness": the field table of the state is the stored format, so a
 * field added, dropped or moved does not spoil what is stored.
 */
#ifndef SERVICES_SETTINGS_TABLE_H
#define SERVICES_SETTINGS_TABLE_H

#include "datacenter/datacenter.h"

#include <stddef.h>
#include <stdint.h>

/* A value of any state in the table; table.c checks they fit */
union stg_value {
	uint32_t align;
	uint8_t b[64];
};

struct stg_item {
	/* The state kept, e.g. &dc_settings_display */
	const struct dc_topic *state;
	/* The set command that changes it, made with DC_SET_DEFINE() on the same field table */
	const struct dc_topic *set;
	/* Its part of the keys: "display" stores "settings/display/<field>" */
	const char *key;
	/* Its value while nothing is stored */
	const void *defaults;
	/*
	 * The fields of value out of range, bit i for field i as the state's field table numbers
	 * them; 0 when all are in range. NULL takes any.
	 */
	uint32_t (*check)(const void *value);
};

/* Room for this many items; table.c checks it has no more */
#define STG_ITEM_MAX 12

extern const struct stg_item stg_items[];
extern const size_t stg_item_count;

#endif /* SERVICES_SETTINGS_TABLE_H */
