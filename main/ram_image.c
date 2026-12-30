// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The RAM image's files, see ram_image.h: embedded by ram_image.cmake, and written to /user on the
 * storage thread as soon as it is mounted, before anything is read from it. That goes through the
 * file system and the overlay of /user over /sys which every JanusOS has.
 */

#include "ram_image.h"

#include "resources/path.h"
#include "services/services.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdatomic.h>
#include <string.h>

LOG_MODULE_DECLARE(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

#define TARGET	DT_PHANDLE(DT_NODELABEL(user_fs), partition)
#define BACKEND DT_MTD_FROM_MAPPED_PARTITION(TARGET)
#define NAND	DT_NODELABEL(nand)

BUILD_ASSERT(DT_SAME_NODE(TARGET, DT_NODELABEL(user_ram)));
BUILD_ASSERT(DT_SAME_NODE(BACKEND, DT_NODELABEL(user_ram_flash)));
BUILD_ASSERT(DT_NODE_HAS_COMPAT(BACKEND, zephyr_sim_flash));
BUILD_ASSERT(!DT_NODE_HAS_PROP(BACKEND, memory_region));
/* From block 0 to the end; a recorder opens a window of its own (main/record.overlay) */
BUILD_ASSERT(IS_ENABLED(CONFIG_JANUS_RECORD) || (DT_PROP_LEN(NAND, protected_blocks) == 2 &&
						 DT_PROP_BY_IDX(NAND, protected_blocks, 0) == 0 &&
						 DT_PROP_BY_IDX(NAND, protected_blocks, 1) == 0),
	     "an overlay lets the RAM image write the flash");

struct seed {
	const char *name;
	const unsigned char *data;
	size_t size;
};

#include "resources.h"

static atomic_bool s_ready;

static int resource(const char *name, const unsigned char *data, size_t size)
{
	struct fs_file_t file;
	ssize_t n;
	int rc;

	fs_file_t_init(&file);
	rc = fs_open(&file, name, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (rc)
		return rc;
	n = fs_write(&file, data, size);
	rc = fs_close(&file);
	return n < 0 ? (int)n : (size_t)n != size ? -EIO : rc;
}

static int install(const struct seed *item)
{
	char path[160];
	char *slash;
	int rc;

	if (strlen(item->name) >= sizeof(path))
		return -ENAMETOOLONG;
	strcpy(path, item->name);
	slash = path + strlen("/user/");
	while ((slash = strchr(slash, '/'))) {
		*slash = '\0';
		rc = fs_mkdir(path);
		if (rc && rc != -EEXIST)
			return rc;
		*slash++ = '/';
	}
	return resource(path, item->data, item->size);
}

/* Every file, on the storage thread, onto a /user just mounted and empty */
static int fill(void)
{
	int rc = 0;

	for (size_t i = 0; !rc && i < ARRAY_SIZE(seeds); i++) {
		rc = install(&seeds[i]);
		if (rc)
			LOG_ERR("cannot stage %s (%d)", seeds[i].name, rc);
	}
	atomic_store(&s_ready, rc == 0);
	/* They stand in for the system's: what was read of those before is stale */
	resource_changed();
	if (rc)
		LOG_ERR("volatile resources unavailable (%d)", rc);
	else
		LOG_INF("volatile user volume ready (%u files)", (unsigned)ARRAY_SIZE(seeds));
	return rc;
}

void ram_image_start(void)
{
	services_fill_user(fill);
}

bool ram_image_ready(void)
{
	return atomic_load(&s_ready);
}
