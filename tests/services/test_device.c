// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * System service tests: system/device. main() notes what it holds as services_start() returns,
 * before any other thread runs, which is where the firmware's main() goes on to the boot thread
 * that starts the GUI. The version is this build's (../common/version.cmake), longer than its
 * field; the model is the devicetree's; QEMU has no device ID. The system service's reading of
 * the device ID goes through this file's wrapper (CMakeLists.txt), which fakes one when asked,
 * and device_start() then publishes again.
 */
#include "harness.h"

#include "core/svc.h"
#include "system/device_hw.h"

#include "janus_version.h"

#include "datacenter/topics/system.h"

#include <zephyr/devicetree.h>

#include <errno.h>
#include <string.h>

/* What system/device held as services_start() returned, and whether it held anything */
static struct dc_system_device s_started;
static int s_started_rc = 1;

/* Whether the wrapper fakes the device ID: its bytes, or an error if NULL */
static bool s_faking;
static const uint8_t *s_id;
static size_t s_id_len;
static int s_id_err;
/* How many bytes of it the service last asked for */
static size_t s_asked;

int __real_device_hw_id(uint8_t *buf, size_t size);
int __wrap_device_hw_id(uint8_t *buf, size_t size);

/* As Zephyr's hwinfo: as much of the ID as fits, and how much that was */
int __wrap_device_hw_id(uint8_t *buf, size_t size)
{
	s_asked = size;
	if (!s_faking)
		return __real_device_hw_id(buf, size);
	if (s_id == NULL)
		return s_id_err;
	if (size > s_id_len)
		size = s_id_len;
	memcpy(buf, s_id, size);
	return (int)size;
}

void test_device_started(void)
{
	s_started_rc = dc_read(&dc_system_device, &s_started, sizeof(s_started));
}

static struct dc_system_device device_now(void)
{
	struct dc_system_device d;

	memset(&d, 0xee, sizeof(d));
	CHECK_EQ(dc_read(&dc_system_device, &d, sizeof(d)), DC_OK);
	return d;
}

static void count_published(const struct dc_topic_info *info, void *user)
{
	if (info->t == &dc_system_device)
		*(uint32_t *)user = info->count;
}

void test_device_boot(void)
{
	static const char model[] = DT_PROP(DT_ROOT, model);
	struct dc_system_device d;
	uint32_t published = 0;

	/* Published by services_start(), before the boot thread could start the GUI */
	CHECK_EQ(s_started_rc, DC_OK);

	/* The build's version, cut short to the field, its NUL kept */
	CHECK(strlen(JANUS_VERSION_FULL) >= sizeof(s_started.version));
	CHECK_EQ(strlen(s_started.version), sizeof(s_started.version) - 1);
	CHECK(strncmp(s_started.version, JANUS_VERSION_FULL, sizeof(s_started.version) - 1) == 0);
	/* The devicetree's model, which fits */
	CHECK(sizeof(model) <= sizeof(s_started.model));
	CHECK(strcmp(s_started.model, model) == 0);
	/* QEMU has no device ID; the service asked for 10 bytes of it */
	CHECK(strcmp(s_started.serial, DC_SYSTEM_UNKNOWN) == 0);
	CHECK_EQ(s_asked, 10);

	/* Never published again: the same value, from the one publication */
	d = device_now();
	CHECK(memcmp(&d, &s_started, sizeof(d)) == 0);
	dc_foreach(count_published, &published);
	CHECK_EQ(published, 1);
}

/* Publish system/device again, with the wrapper as set: the serial number it gives */
static struct dc_system_device publish_again(void)
{
	CHECK_EQ(device_start(), 0);
	return device_now();
}

/* The serial number: the device ID in upper-case hexadecimal, its first 10 bytes at most */
void test_device_serial(void)
{
	static const uint8_t uid[16] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
					 0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10 };
	static const uint8_t short_id[4] = { 0x0a, 0xb0, 0x00, 0xff };
	struct dc_system_device d;

	s_faking = true;
	/* The watch's 16 bytes: the first 10 shown, 20 digits */
	s_id = uid;
	s_id_len = sizeof(uid);
	d = publish_again();
	CHECK(strcmp(d.serial, "0123456789ABCDEFFEDC") == 0);
	CHECK_EQ(s_asked, 10);
	/* Fewer bytes: all of them, zeros included */
	s_id = short_id;
	s_id_len = sizeof(short_id);
	d = publish_again();
	CHECK(strcmp(d.serial, "0AB000FF") == 0);
	/* None, or an error: unknown */
	s_id_len = 0;
	d = publish_again();
	CHECK(strcmp(d.serial, DC_SYSTEM_UNKNOWN) == 0);
	s_id = NULL;
	s_id_err = -EIO;
	d = publish_again();
	CHECK(strcmp(d.serial, DC_SYSTEM_UNKNOWN) == 0);
	/* The rest does not change with it */
	CHECK(strcmp(d.version, s_started.version) == 0 && strcmp(d.model, s_started.model) == 0);

	/* Back to the board's: as it was at boot, for the groups after this one */
	s_faking = false;
	d = publish_again();
	CHECK(memcmp(&d, &s_started, sizeof(d)) == 0);
}
