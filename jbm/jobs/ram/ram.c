// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A program loaded into RAM from the web page, see ram.h.
 */
#include "jbm/jobs/ram.h"

#include "jbm/guard/bytes.h"

#include "boot/boot.h"
#include "osal/log.h"

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(jbm_ram, CONFIG_JBM_RAM_LOG_LEVEL);

#ifdef CONFIG_JBM_RAM_LOAD
#define RAM_LOAD true
#else
#define RAM_LOAD false
#endif

/* The program coming in, at the stage's start, and what has come of it */
static struct {
	uint32_t size, off, crc;
	bool begun, in;
} s_in;

bool ram_package(const struct dfu_image *imgs, size_t n)
{
	return n == 1 && imgs[0].id == DFU_IMG_RAM;
}

int ram_prepare(const struct dfu_image *imgs, size_t n)
{
	size_t stage;

	if (!ram_package(imgs, n))
		return DFU_ERR_FW_INVALID;
	if (!RAM_LOAD) {
		LOG_WRN("a program to load into RAM: not in this build, refused");
		return DFU_ERR_FW_INVALID;
	}
	boot_stage(&stage);
	if (imgs[0].size < 8 || imgs[0].size > stage) {
		LOG_ERR("a program of %u bytes does not fit in %u", (unsigned int)imgs[0].size,
			(unsigned int)stage);
		return DFU_ERR_SPACE_NOT_ENOUGH;
	}
	memset(&s_in, 0, sizeof(s_in));
	return 0;
}

int ram_begin(uint32_t size)
{
	size_t stage;

	boot_stage(&stage);
	if (size < 8 || size > stage)
		return -EINVAL;
	LOG_INF("receiving a program, %u bytes, into RAM", (unsigned int)size);
	s_in.size = size;
	s_in.off = 0;
	s_in.crc = 0;
	s_in.begun = true;
	s_in.in = false;
	return 0;
}

int ram_write(uint32_t off, const void *buf, size_t len)
{
	size_t stage;
	uint8_t *at = boot_stage(&stage);

	if (!s_in.begun || off != s_in.off || len > s_in.size - off)
		return -EINVAL;
	memcpy(at + off, buf, len);
	s_in.off += len;
	s_in.crc = bytes_crc32(s_in.crc, buf, len);
	/* Its vector table in: one linked to run nowhere it can go is refused at once */
	if (off < 8 && s_in.off >= 8) {
		uint32_t vec[2];
		bool jbm;
		int rc = boot_image_where(at, s_in.size, &jbm);

		if (rc != 0)
			return rc;
		LOG_INF("it runs at the %s of the RAM", jbm ? "bottom" : "top");
		memcpy(vec, at, sizeof(vec));
		LOG_DBG("its stack 0x%08x, its start 0x%08x", (unsigned int)vec[0],
			(unsigned int)vec[1]);
	}
	return 0;
}

int ram_read(uint32_t off, void *buf, size_t len)
{
	size_t stage;
	const uint8_t *at = boot_stage(&stage);

	if (!s_in.begun || off > s_in.size || len > s_in.size - off)
		return -EINVAL;
	memcpy(buf, at + off, len);
	return 0;
}

int ram_end(int status)
{
	size_t stage;

	if (status != 0 || !s_in.begun || s_in.off != s_in.size) {
		LOG_ERR("the program did not come in (%d)", status);
		return status != 0 ? status : -EIO;
	}
	if (bytes_crc32(0, boot_stage(&stage), s_in.size) != s_in.crc) {
		LOG_ERR("the program is not in RAM as it came");
		return -EBADMSG;
	}
	s_in.in = true;
	LOG_INF("a program is in RAM, %u bytes", (unsigned int)s_in.size);
	LOG_DBG("its checksum 0x%08x", (unsigned int)s_in.crc);
	return 0;
}

int ram_start(void)
{
	size_t stage;

	if (!s_in.in)
		return -EINVAL;
	LOG_INF("starting the program from RAM");
	return boot_ram_run(boot_stage(&stage), s_in.size);
}
