// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the watch is, its battery, and drawing attention: phone/locate says that it has to, and
 * until when. Whoever shows it runs the motor as well, so that both go together.
 */
#include "companion/feature/device.h"

#include "feature/text.h"
#include "host/host.h"

#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "osal/log.h"

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);

static osal_work_t s_end;
static bool s_on;
static uint32_t s_until_ms;

int feature_identity(struct feature_identity *out)
{
	struct dc_system_boot_manager jbm;
	struct dc_settings_device settings;
	struct dc_system_device device;

	if (dc_read(&dc_system_device, &device, sizeof(device)) != DC_OK ||
	    dc_read(&dc_settings_device, &settings, sizeof(settings)) != DC_OK)
		return -EAGAIN;
	memset(out, 0, sizeof(*out));
	/* Texts that were cut to their array may end within a character */
	text_clean(out->model, sizeof(out->model), device.model);
	text_clean(out->firmware, sizeof(out->firmware), device.version);
	if (strcmp(device.serial, DC_SYSTEM_UNKNOWN) != 0)
		text_clean(out->serial, sizeof(out->serial), device.serial);
	text_clean(out->name, sizeof(out->name), settings.name);
	/* The watch reads it some time after its start, and says "" if it cannot tell */
	if (dc_read(&dc_system_boot_manager, &jbm, sizeof(jbm)) == DC_OK)
		text_clean(out->boot_manager, sizeof(out->boot_manager), jbm.version);
	return 0;
}

static enum feature_charge charge_of(uint8_t charging)
{
	switch (charging) {
	case DC_CHARGE_CHARGING:
		return FEATURE_CHARGE_CHARGING;
	case DC_CHARGE_FULL:
		return FEATURE_CHARGE_FULL;
	case DC_CHARGE_UNKNOWN:
		return FEATURE_CHARGE_UNKNOWN;
	default:
		return FEATURE_CHARGE_NONE;
	}
}

int feature_battery(struct feature_battery *out)
{
	struct dc_power_battery b;

	if (dc_read(&dc_power_battery, &b, sizeof(b)) != DC_OK)
		return -EAGAIN;
	memset(out, 0, sizeof(*out));
	out->percent = b.percent <= 100 ? b.percent : 100;
	out->charge = (uint8_t)charge_of(b.charging);
	out->has_external_power = b.supply != DC_SUPPLY_UNKNOWN;
	out->external_power = b.supply == DC_SUPPLY_EXTERNAL;
	return 0;
}

static void publish(bool on)
{
	const struct dc_phone_locate locate = { .on = on, .until_ms = on ? s_until_ms : 0 };

	s_on = on;
	dc_publish(&dc_phone_locate, &locate, sizeof(locate));
}

/* The time is up, unless a later request has given it more while this one was due */
static void on_end(void *arg)
{
	uint32_t left = s_until_ms - osal_time_ms();

	(void)arg;
	if (!s_on)
		return;
	if (left == 0 || left > FEATURE_LOCATE_MAX_S * 1000u)
		publish(false);
	else
		osal_work_schedule(s_end, left);
}

int feature_locate(unsigned int seconds)
{
	if (seconds > FEATURE_LOCATE_MAX_S)
		return -EINVAL;
	if (seconds == 0) {
		osal_work_cancel(s_end);
		if (s_on)
			publish(false);
		return 0;
	}
	s_until_ms = osal_time_ms() + seconds * 1000;
	publish(true);
	osal_work_schedule(s_end, seconds * 1000);
	return 0;
}

unsigned int feature_locating(void)
{
	uint32_t left = s_until_ms - osal_time_ms();

	/* The time may be over a moment before on_end() says so */
	if (!s_on || left > FEATURE_LOCATE_MAX_S * 1000u)
		return 0;
	return (left + 999) / 1000;
}

/* The user has found the watch */
static void on_stop(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	(void)feature_locate(0);
	dc_reply(call, DC_OK, NULL);
}

int feature_device_start(void)
{
	s_end = osal_work_create(host_q(), on_end, NULL);
	if (s_end == NULL ||
	    dc_command_handle(&dc_phone_locate_stop, host_exec(), on_stop, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_phone_locate_stop.name);
		return -ENOMEM;
	}
	publish(false);
	return 0;
}
