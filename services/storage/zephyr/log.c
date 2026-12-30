// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The files of the logs, see log_backend.h, on the littlefs mounted at /user (kv.c). A change to a
 * file is in the flash as a whole once it is closed, and not at all before: littlefs writes to
 * new places and points the directory at them last. A write that fails leaves the file as it was.
 */
#ifdef CONFIG_JANUS_STORAGE_LOG
#include "storage/log_backend.h"
#include "storage/storage.h"

#include "osal/log.h"
#include "osal/mem.h"
#include "power/latency.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <stdio.h>

LOG_MODULE_DECLARE(svc_storage, CONFIG_JANUS_SVC_STORAGE_LOG_LEVEL);

#define MOUNT DT_PROP(DT_NODELABEL(user_fs), mount_point)

struct sto_be_file {
	struct fs_file_t file;
};

/* The mount point, the name and "/0.log" */
static char s_path[sizeof(MOUNT "/") + STO_LOG_NAME_MAX + sizeof("/0.log") - 1];

static const char *path_of(const char *name, int which)
{
	snprintf(s_path, sizeof(s_path), MOUNT "/%s/%d.log", name, which);
	return s_path;
}

static void begin(struct pm_policy_latency_request *request)
{
	pm_policy_latency_request_add(request, POWER_STORAGE_LATENCY_US);
}

static void end(struct pm_policy_latency_request *request)
{
	pm_policy_latency_request_remove(request);
}

int sto_be_log_open(const char *name, int which, struct sto_be_file **f)
{
	struct pm_policy_latency_request request;
	struct sto_be_file *b = osal_malloc(sizeof(*b));
	int rc;

	if (b == NULL)
		return -1;
	fs_file_t_init(&b->file);
	begin(&request);
	rc = fs_open(&b->file, path_of(name, which), FS_O_READ);
	end(&request);
	if (rc == 0) {
		*f = b;
		return 0;
	}
	osal_free(b);
	if (rc == -ENOENT)
		return 1;
	LOG_ERR("cannot open %s (%d)", s_path, rc);
	return -1;
}

int sto_be_log_read(struct sto_be_file *f, void *buf, size_t len)
{
	struct pm_policy_latency_request request;
	ssize_t n;

	begin(&request);
	n = fs_read(&f->file, buf, len);
	end(&request);
	return n < 0 ? -1 : (int)n;
}

void sto_be_log_close(struct sto_be_file *f)
{
	(void)fs_close(&f->file);
	osal_free(f);
}

/* All of len bytes, or an error */
static int write_all(struct fs_file_t *f, const void *p, size_t len)
{
	ssize_t n = fs_write(f, p, len);

	if (n < 0)
		return (int)n;
	return (size_t)n == len ? 0 : -ENOSPC;
}

/* Close f, which puts it in the flash if rc, how it went so far, is 0: how it went */
static int finish(struct fs_file_t *f, int rc, const char *what)
{
	int closed = fs_close(f);

	if (rc == 0)
		rc = closed;
	if (rc != 0)
		LOG_WRN("cannot %s %s (%d)", what, s_path, rc);
	return rc == 0 ? 0 : -1;
}

/* A new volume has no directory for the log yet */
static int make_dir(const char *name)
{
	char dir[sizeof(MOUNT "/") + STO_LOG_NAME_MAX];
	int rc;

	snprintf(dir, sizeof(dir), MOUNT "/%s", name);
	rc = fs_mkdir(dir);
	return rc == -EEXIST ? 0 : rc;
}

int sto_be_log_create(const char *name, int which, const void *head, size_t len)
{
	struct pm_policy_latency_request request;
	struct fs_file_t f;
	const char *path = path_of(name, which);
	const fs_mode_t mode = FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC;
	int rc;

	fs_file_t_init(&f);
	begin(&request);
	rc = fs_open(&f, path, mode);
	if (rc == -ENOENT) {
		rc = make_dir(name);
		if (rc == 0)
			rc = fs_open(&f, path, mode);
	}
	if (rc != 0) {
		LOG_WRN("cannot make %s (%d)", path, rc);
		rc = -1;
	} else {
		rc = finish(&f, write_all(&f, head, len), "start");
	}
	end(&request);
	return rc;
}

int sto_be_log_append(const char *name, int which, uint32_t at, const void *head, size_t head_len,
		      const void *data, size_t len)
{
	struct pm_policy_latency_request request;
	struct fs_file_t f;
	off_t size;
	int rc;

	fs_file_t_init(&f);
	begin(&request);
	rc = fs_open(&f, path_of(name, which), FS_O_RDWR);
	if (rc != 0) {
		LOG_WRN("cannot open %s (%d)", s_path, rc);
		end(&request);
		return -1;
	}
	rc = fs_seek(&f, 0, FS_SEEK_END);
	if (rc == 0) {
		size = fs_tell(&f);
		if (size < 0)
			rc = (int)size;
		else if (size < (off_t)at)
			rc = -EIO;
		else if (size > (off_t)at)
			rc = fs_truncate(&f, (off_t)at);
	}
	if (rc == 0)
		rc = fs_seek(&f, (off_t)at, FS_SEEK_SET);
	if (rc == 0)
		rc = write_all(&f, head, head_len);
	if (rc == 0)
		rc = write_all(&f, data, len);
	rc = finish(&f, rc, "write");
	end(&request);
	return rc;
}

uint32_t sto_be_crc32(uint32_t crc, const void *p, size_t len)
{
	return crc32_ieee_update(crc, p, len);
}
#endif
