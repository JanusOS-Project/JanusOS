// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Development resource operations. Only the link thread handles requests.
 * A request starts with op, offset (LE32), path length (one byte), path.
 * PUT appends at the exact next offset. COMMIT supplies the size and CRC32.
 * An incomplete upload stays outside S: until the atomic littlefs rename.
 */
#ifdef CONFIG_JANUS_RESOURCE_EDITOR
#include "resources/path.h"
#include "services/resources.h"

#include <zephyr/fs/fs.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <string.h>

#define ROOT	   "/user/"
#define STAGE	   "/user/.resource-upload"
#define LIMIT	   (8U * 1024U * 1024U)
#define PATH_BYTES 192

enum operation {
	LIST = 1,
	READ,
	PUT,
	COMMIT,
	REMOVE
};

static struct {
	char path[sizeof(ROOT) + PATH_BYTES];
	uint32_t size, crc;
} upload;

static int entry(const char *path, uint32_t index, uint8_t *out, size_t cap)
{
	struct fs_dir_t dir;
	struct fs_dirent e;
	int rc;

	fs_dir_t_init(&dir);
	rc = fs_opendir(&dir, *path ? path : "/user");
	if (rc)
		return rc;
	while (!(rc = fs_readdir(&dir, &e)) && e.name[0]) {
		size_t n = strlen(e.name);

		if (e.name[0] == '.' || (!*path && !resource_root(e.name)))
			continue;
		if (index--)
			continue;
		if (n + 5 > cap) {
			rc = -ENOBUFS;
			break;
		}
		out[0] = e.type == FS_DIR_ENTRY_DIR;
		sys_put_le32(e.size, out + 1);
		memcpy(out + 5, e.name, n);
		rc = n + 5;
		break;
	}
	fs_closedir(&dir);
	return rc;
}

static int fetch(const char *path, uint32_t off, uint8_t *out, size_t cap)
{
	struct fs_file_t file;
	int rc;

	fs_file_t_init(&file);
	rc = fs_open(&file, path, FS_O_READ);
	if (rc)
		return rc;
	rc = fs_seek(&file, off, FS_SEEK_SET);
	if (!rc)
		rc = fs_read(&file, out, cap);
	fs_close(&file);
	return rc;
}

static int append(const char *path, uint32_t off, const uint8_t *data, size_t n)
{
	struct fs_file_t file;
	int rc;

	if (!n || off > LIMIT || n > LIMIT - off)
		return -EINVAL;
	if (!off) {
		memcpy(upload.path, path, strlen(path) + 1);
		upload.size = upload.crc = 0;
	}
	if (off != upload.size || strcmp(path, upload.path))
		return -EINVAL;
	fs_file_t_init(&file);
	rc = fs_open(&file, STAGE, FS_O_WRITE | (off ? FS_O_APPEND : FS_O_CREATE | FS_O_TRUNC));
	if (rc)
		return rc;
	if (fs_write(&file, data, n) != (ssize_t)n)
		rc = -EIO;
	if (fs_close(&file) && !rc)
		rc = -EIO;
	if (rc) {
		upload.path[0] = 0;
		return rc;
	}
	upload.size += n;
	upload.crc = crc32_ieee_update(upload.crc, data, n);
	return 0;
}

static int commit(char *path, uint32_t size, uint32_t crc)
{
	int rc;

	if (!size || size != upload.size || crc != upload.crc || strcmp(path, upload.path))
		return -EINVAL;
	for (char *p = path + strlen(ROOT); *p; p++) {
		if (*p != '/')
			continue;
		*p = 0;
		rc = fs_mkdir(path);
		*p = '/';
		if (rc && rc != -EEXIST)
			return rc;
	}
	rc = fs_rename(STAGE, path);
	if (!rc) {
		upload.path[0] = 0;
		resource_changed();
	}
	return rc;
}

int resource_request(const uint8_t *request, size_t len, uint8_t *out, size_t cap)
{
	char full[sizeof(ROOT) + PATH_BYTES] = ROOT;
	char *path = full + strlen(ROOT);
	struct fs_dirent e;
	uint32_t off;
	size_t n;
	int rc;

	if (len < 6)
		return -EINVAL;
	n = request[5];
	off = sys_get_le32(request + 1);
	if (n > PATH_BYTES || n > len - 6 || memchr(request + 6, 0, n))
		return -EINVAL;
	memcpy(path, request + 6, n);
	path[n] = 0;
	if (n && (!resource_path(path) || !resource_root(path)))
		return -EINVAL;
	len -= 6 + n;
	if (request[0] == LIST && !len)
		return entry(n ? full : "", off, out, cap);
	if (!strchr(path, '/'))
		return -EINVAL;
	switch (request[0]) {
	case READ:
		return fetch(full, off, out, cap);
	case PUT:
		return append(full, off, request + 6 + n, len);
	case COMMIT:
		if (len != 4)
			return -EINVAL;
		return commit(full, off, sys_get_le32(request + 6 + n));
	case REMOVE:
		rc = fs_stat(full, &e);
		if (rc)
			return rc;
		if (e.type != FS_DIR_ENTRY_FILE)
			return -EISDIR;
		rc = fs_unlink(full);
		if (!rc)
			resource_changed();
		return rc;
	default:
		return -EINVAL;
	}
}
#endif
