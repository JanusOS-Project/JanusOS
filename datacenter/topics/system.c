// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * System topics.
 */
#include "datacenter/topics/system.h"

#include "datacenter/fields.h"

static const struct dc_field screen_fields[] = {
	DC_FIELD(struct dc_system_screen, state, DC_U8),
};

DC_STATE_DEFINE(dc_system_screen, "system/screen", struct dc_system_screen, screen_fields);

static const struct dc_field reboot_fields[] = {
	DC_FIELD(struct dc_system_reboot, recovery, DC_U8),
};

DC_COMMAND_DEFINE_FIELDS(dc_system_reboot, "system/reboot", struct dc_system_reboot, 0,
			 reboot_fields);

static const struct dc_field device_fields[] = {
	DC_FIELD(struct dc_system_device, version, DC_STR),
	DC_FIELD(struct dc_system_device, model, DC_STR),
	DC_FIELD(struct dc_system_device, serial, DC_STR),
};

DC_STATE_DEFINE(dc_system_device, "system/device", struct dc_system_device, device_fields);

static const struct dc_field boot_manager_fields[] = {
	DC_FIELD(struct dc_system_boot_manager, version, DC_STR),
};

DC_STATE_DEFINE(dc_system_boot_manager, "system/boot_manager", struct dc_system_boot_manager,
		boot_manager_fields);

static const struct dc_field storage_fields[] = {
	DC_FIELD(struct dc_system_storage, state, DC_U8),
	DC_FIELD(struct dc_system_storage, total_kib, DC_U32),
	DC_FIELD(struct dc_system_storage, used_kib, DC_U32),
	DC_FIELD(struct dc_system_storage, free_kib, DC_U32),
};

DC_STATE_DEFINE(dc_system_storage, "system/storage", struct dc_system_storage, storage_fields);
DC_COMMAND_DEFINE(dc_system_storage_refresh, "system/storage_refresh", 0, 0);

/* The unknown value, U+2014, and its NUL fit every string of system/device */
_Static_assert(sizeof(DC_SYSTEM_UNKNOWN) <= sizeof(((struct dc_system_device *)0)->serial),
	       "system/device's unknown value");
