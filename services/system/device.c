// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * system/device, what the device is: published from services_start(), which main() calls before
 * the boot thread starts the GUI, and never changed while the system runs. The version is the
 * program's, janus_version.h, which its build generates (main/CMakeLists.txt); the model and the
 * device ID are the board's (zephyr/device_hw.c). A value that cannot be obtained is
 * DC_SYSTEM_UNKNOWN.
 */
#include "core/svc.h"
#include "system/device_hw.h"

#include "janus_version.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "osal/log.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

/* The serial number shows at most this many bytes of the device ID, two digits each */
#define SERIAL_BYTES 10

_Static_assert(2 * SERIAL_BYTES < sizeof(((struct dc_system_device *)0)->serial),
	       "system/device.serial holds SERIAL_BYTES bytes");

/* s into a string field of size bytes, cut short if longer; NULL or empty is unknown */
static void put(char *field, size_t size, const char *s)
{
	size_t n;

	if (s == NULL || s[0] == '\0')
		s = DC_SYSTEM_UNKNOWN;
	n = strlen(s);
	if (n > size - 1)
		n = size - 1;
	memcpy(field, s, n);
	field[n] = '\0';
}

/* The device ID in upper-case hexadecimal; unknown without one, or with none of its bytes */
static void put_serial(char *field, size_t size)
{
	uint8_t id[SERIAL_BYTES];
	int n = device_hw_id(id, sizeof(id));

	if (n <= 0) {
		put(field, size, NULL);
		return;
	}
	if (n > SERIAL_BYTES)
		n = SERIAL_BYTES;
	for (int i = 0; i < n; i++)
		snprintf(field + 2 * i, size - 2 * i, "%02X", id[i]);
}

int device_start(void)
{
	struct dc_system_device d;

	/* Zero past each string's end too, so that every publication of the same facts is equal */
	memset(&d, 0, sizeof(d));
	put(d.version, sizeof(d.version), JANUS_VERSION_FULL);
	put(d.model, sizeof(d.model), device_hw_model());
	put_serial(d.serial, sizeof(d.serial));
	if (dc_publish(&dc_system_device, &d, sizeof(d)) != DC_OK) {
		LOG_ERR("cannot publish %s", dc_system_device.name);
		return -1;
	}
	return 0;
}
