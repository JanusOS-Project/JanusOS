// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The resource editor's requests, made as the phone makes them, on the simulator's flash: a file
 * of the firmware is overridden, refused with a wrong checksum, read back and restored, and a
 * path outside the resources is refused. The simulator's command resource_check runs it.
 */

#include "lvgl.h"
#include "services/resources.h"

#include <string.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

int resource_check(void);

static uint8_t reply[512];

static int request(uint8_t op, const char *path, uint32_t offset, const void *data, size_t size)
{
	uint8_t msg[128] = { op };
	size_t n = strlen(path);

	sys_put_le32(offset, msg + 1);
	msg[5] = n;
	memcpy(msg + 6, path, n);
	if (size)
		memcpy(msg + 6 + n, data, size);
	return resource_request(msg, 6 + n + size, reply, sizeof(reply));
}

static int prefix(const char *path, const char *expected)
{
	lv_fs_file_t file;
	uint32_t n;
	lv_fs_res_t rc;

	if (lv_fs_open(&file, path, LV_FS_MODE_RD) != LV_FS_RES_OK)
		return 0;
	rc = lv_fs_read(&file, reply, strlen(expected), &n);
	lv_fs_close(&file);
	return rc == LV_FS_RES_OK && n == strlen(expected) && !memcmp(reply, expected, n);
}

#define CHECK(x)                         \
	do {                             \
		if (!(x))                \
			return __LINE__; \
	} while (0)

/*
 * Only on a fresh simulated flash. Never replace a pre-existing override. Zero, or the line of the
 * first check that failed.
 */
int resource_check(void)
{
	const char *name = "system/face_dot.xml";
	const char *file = "S:system/face_dot.xml";
	uint8_t crc[4] = { 0 };
	lv_fs_dir_t dir;
	char item[256];
	int dots = 0, thumbs = 0;

	CHECK(request(2, name, 0, NULL, 0) < 0);
	CHECK(prefix(file, "<!--"));
	CHECK(request(3, "system/../settings/run", 0, "x", 1) < 0);
	CHECK(request(3, "settings/run", 0, "x", 1) < 0);
	CHECK(request(3, name, 0, "over", 4) == 0);
	CHECK(request(3, name, 3, "lay", 3) < 0);
	CHECK(request(3, name, 4, "lay", 3) == 0);
	CHECK(request(4, name, 7, crc, 4) < 0);
	CHECK(prefix(file, "<!--"));
	sys_put_le32(crc32_ieee((const uint8_t *)"overlay", 7), crc);
	CHECK(request(4, name, 7, crc, 4) == 0);
	CHECK(prefix(file, "overlay"));
	CHECK(request(2, name, 4, NULL, 0) == 3 && !memcmp(reply, "lay", 3));
	CHECK(lv_fs_dir_open(&dir, "S:system") == LV_FS_RES_OK);
	for (;;) {
		CHECK(lv_fs_dir_read(&dir, item, sizeof(item)) == LV_FS_RES_OK);
		if (!*item)
			break;
		dots += !strcmp(item, "face_dot.xml");
		thumbs += !strcmp(item, "face_thumb.xml");
	}
	lv_fs_dir_close(&dir);
	CHECK(dots == 1 && thumbs == 1);
	CHECK(request(5, name, 0, NULL, 0) == 0);
	CHECK(prefix(file, "<!--"));
	return 0;
}
