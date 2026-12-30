// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The device service, 0x0001: battery, and finding the watch.
 */
#include "janus/session.h"

#include "companion/feature/device.h"
#include "janus/companion/v1/device.pb.h"

_Static_assert((int)FEATURE_CHARGE_UNKNOWN == (int)jcp_CHARGE_STATE_UNKNOWN &&
		       (int)FEATURE_CHARGE_NONE == (int)jcp_CHARGE_STATE_NOT_CHARGING &&
		       (int)FEATURE_CHARGE_CHARGING == (int)jcp_CHARGE_STATE_CHARGING &&
		       (int)FEATURE_CHARGE_FULL == (int)jcp_CHARGE_STATE_FULL,
	       "a charge is passed on by its number");

enum jcp_status jcp_battery_give(pb_ostream_t *out)
{
	struct feature_battery b;
	jcp_Battery battery = jcp_Battery_init_zero;

	if (feature_battery(&b) != 0)
		return JCP_NOT_READY;
	battery.percent = b.percent;
	battery.state = (jcp_ChargeState)b.charge;
	battery.has_external_power = b.has_external_power;
	battery.external_power = b.external_power;
	return jcp_encode(out, jcp_Battery_fields, &battery);
}

enum jcp_status jcp_locate_give(pb_ostream_t *out)
{
	const jcp_Locating locating = { .remaining_s = feature_locating() };

	return jcp_encode(out, jcp_Locating_fields, &locating);
}

static enum jcp_status take_get_battery(struct jcp_session *s, struct jcp_call *call,
					pb_istream_t *in)
{
	(void)s;
	(void)call;
	return jcp_decode_empty(in) ? JCP_OK : JCP_INVALID;
}

static enum jcp_status give_battery(const struct jcp_call *call, pb_ostream_t *out)
{
	(void)call;
	return jcp_battery_give(out);
}

static enum jcp_status take_locate(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	jcp_LocateRequest request;

	(void)s;
	(void)call;
	if (!jcp_decode(in, jcp_LocateRequest_fields, &request) ||
	    feature_locate(request.duration_s) != 0)
		return JCP_INVALID;
	return JCP_OK;
}

const struct jcp_method jcp_device_methods[] = {
	{ JCP_DEVICE, 1, take_get_battery, give_battery, NULL },
	{ JCP_DEVICE, 2, take_locate, NULL, NULL },
	{ 0 },
};
