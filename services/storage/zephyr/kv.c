// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The storage backend for keys and values on Zephyr: Zephyr's settings subsystem, whose file
 * backend (CONFIG_SETTINGS_FILE) keeps them in a file, CONFIG_SETTINGS_FILE_PATH, on the littlefs
 * of the devicetree node labelled user_fs, mounted at /user; and that file system's size, from
 * fs_statvfs(). Only the storage thread calls it.
 *
 * Zephyr's own subsystems, such as Bluetooth with its bonds, save into the same settings whenever
 * and on whatever thread they like. With CONFIG_JANUS_STORAGE_SETTINGS a store of ours is where
 * they save to (sto_be_divert()), which hands the value to storage.c and returns; the storage
 * thread writes it later, like any other, straight into the file's store.
 */
#include "storage/kv_backend.h"
#include "power/latency.h"
#include <zephyr/pm/policy.h>
#include "osal/log.h"
#include "resources/path.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>

#ifdef CONFIG_JANUS_STORAGE_SETTINGS
#include <settings/settings_file.h>
#endif

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(svc_storage, CONFIG_JANUS_SVC_STORAGE_LOG_LEVEL);

#define KV_ROOT "janus/"
#define USER_FS DT_NODELABEL(user_fs)

FS_FSTAB_DECLARE_ENTRY(USER_FS);

struct load_ctx {
	sto_kv_item_fn item;
	void *user;
	bool failed;
};

/* KV_ROOT, the longest key and its NUL: storage.c turns longer keys down */
static char s_name[sizeof(KV_ROOT) + CONFIG_JANUS_STORAGE_KEY_MAX];
static uint8_t s_val[CONFIG_JANUS_STORAGE_VALUE_MAX];

static const char *full_name(const char *key)
{
	/* One of Zephyr's own */
	if (key[0] == '/')
		return key + 1;
	snprintf(s_name, sizeof(s_name), KV_ROOT "%s", key);
	return s_name;
}

/*
 * Resources on the volume just mounted stand in for the system's, if this build reads them
 * (resources/path.h): what was read before is stale. One that does not read them says so once:
 * another build put them there, and there they stay. Without any, as after a format, nothing has
 * changed, and nobody is told: the GUI would load a second copy of all it has, for which there is
 * no room. The root's entries alone are looked at, not what is in them; one that cannot be read
 * may have some.
 */
static void tell_resources(const char *mnt)
{
	struct fs_dirent entry;
	struct fs_dir_t dir;
	int rc;

	fs_dir_t_init(&dir);
	rc = fs_opendir(&dir, mnt);
	if (rc == 0) {
		do {
			rc = fs_readdir(&dir, &entry);
		} while (rc == 0 && entry.name[0] != '\0' && !resource_root(entry.name));
		(void)fs_closedir(&dir);
	}
	if (rc == 0 && entry.name[0] == '\0')
		return;
	if (resource_overrides())
		resource_changed();
	else if (rc == 0)
		LOG_INF("resources on %s are passed over: this build reads /sys", mnt);
}

/*
 * The littlefs is not mounted at boot by Zephyr (no automount): mounting formats an empty
 * partition, which is a write, so it happens here, on the storage thread.
 */
int sto_be_init(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(USER_FS);
	int rc;

	rc = fs_mount(mp);
	if (rc != 0) {
		LOG_ERR("cannot mount %s (%d)", mp->mnt_point, rc);
		return -1;
	}
	tell_resources(mp->mnt_point);
	rc = settings_subsys_init();
	if (rc != 0) {
		LOG_ERR("cannot start the settings (%d)", rc);
		return -1;
	}
	return 0;
}

/*
 * littlefs's format writes its superblocks and root, and erases every other block only before
 * its first write there: what was on the partition stays in the blocks not used yet, harmless,
 * and cannot be mounted, as the superblocks are new.
 */
int sto_be_format(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(USER_FS);
	int rc;

	rc = fs_mkfs(mp->type, (uintptr_t)mp->storage_dev, mp->fs_data, 0);
	if (rc != 0) {
		LOG_ERR("cannot format %s (%d)", mp->mnt_point, rc);
		return -1;
	}
	return sto_be_init();
}

/*
 * One key of a load: key is what follows the subtree, NULL for a key that is the subtree
 * itself, which is not one of ours. Deleted keys are not passed: the file backend leaves out
 * those whose last value is empty.
 */
static int load_one(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg,
		    void *param)
{
	struct load_ctx *ctx = param;
	ssize_t n;

	if (key == NULL)
		return 0;
	if (len > sizeof(s_val)) {
		LOG_INF("value of %s is %zu bytes, skipped", key, len);
		return 0;
	}
	n = read_cb(cb_arg, s_val, len);
	if (n < 0) {
		ctx->failed = true;
		return 0;
	}
	ctx->item(key, s_val, (size_t)n, ctx->user);
	return 0;
}

int sto_be_load(const char *prefix, sto_kv_item_fn item, void *user)
{
	struct load_ctx ctx = { .item = item, .user = user };

	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = settings_load_subtree_direct(full_name(prefix), load_one, &ctx);
	pm_policy_latency_request_remove(&request);
	return rc || ctx.failed ? -1 : 0;
}

#ifdef CONFIG_JANUS_STORAGE_SETTINGS
/* The file once more, to write to: Zephyr's own of it stays the one that is read */
static struct settings_file s_file = {
	.cf_name = CONFIG_SETTINGS_FILE_PATH,
	.cf_maxlines = CONFIG_SETTINGS_FILE_MAX_LINES,
};
static int (*s_post)(const char *name, const void *val, size_t len);

/* On the thread of who saves, with the settings subsystem's lock held: copies, and never waits */
static int divert(struct settings_store *cs, const char *name, const char *value, size_t len)
{
	ARG_UNUSED(cs);
	return s_post(name, value, len);
}

static const struct settings_store_itf s_divert_itf = { .csi_save = divert };
static struct settings_store s_divert = { .cs_itf = &s_divert_itf };

/*
 * The settings subsystem starts here if it has not yet, mounted or not: Bluetooth needs it, and has
 * to come up where the storage is left alone or broken too. Its file's directories are then made
 * with the first value that is saved. Registering the file as where to save gives s_file its
 * functions; what is registered last counts.
 */
int sto_be_divert(int (*post)(const char *name, const void *val, size_t len))
{
	int rc = settings_subsys_init();

	if (rc == 0)
		rc = settings_file_dst(&s_file);
	if (rc != 0) {
		LOG_ERR("cannot start the settings (%d)", rc);
		return -1;
	}
	s_post = post;
	settings_dst_register(&s_divert);
	return 0;
}

int sto_be_restore(const char *subtree)
{
	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = settings_load_subtree(subtree);
	pm_policy_latency_request_remove(&request);
	if (rc != 0)
		LOG_ERR("cannot restore %s (%d)", subtree, rc);
	return rc == 0 ? 0 : -1;
}

/* Only this thread reads or writes the file, so the subsystem's lock is not needed */
static int write_one(const char *name, const void *val, size_t len)
{
	struct settings_store *cs = &s_file.cf_store;

	return cs->cs_itf->csi_save(cs, name, val, len);
}
#else
static int write_one(const char *name, const void *val, size_t len)
{
	return settings_save_one(name, val, len);
}
#endif

int sto_be_save(const char *key, const void *val, size_t len)
{
	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = write_one(full_name(key), val, len);
	pm_policy_latency_request_remove(&request);
	return rc == 0 ? 0 : -1;
}

int sto_be_delete(const char *key)
{
	struct pm_policy_latency_request request;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	/* What settings_delete() does */
	rc = write_one(full_name(key), NULL, 0);
	pm_policy_latency_request_remove(&request);
	return rc == 0 ? 0 : -1;
}

/* littlefs's statvfs reads the blocks' metadata, as a load does */
int sto_be_usage(uint64_t *size, uint64_t *avail)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(USER_FS);
	struct pm_policy_latency_request request;
	struct fs_statvfs st;
	int rc;

	pm_policy_latency_request_add(&request, POWER_STORAGE_LATENCY_US);
	rc = fs_statvfs(mp->mnt_point, &st);
	pm_policy_latency_request_remove(&request);
	if (rc != 0) {
		LOG_ERR("cannot measure %s (%d)", mp->mnt_point, rc);
		return -1;
	}
	*size = (uint64_t)st.f_frsize * st.f_blocks;
	*avail = (uint64_t)st.f_frsize * st.f_bfree;
	return 0;
}

#ifdef CONFIG_SETTINGS_FILE
/*
 * Make the directories of the settings file, which the file backend only makes once, as it
 * starts: again on a new file system. Each one from the mount point down, as the backend does.
 */
static int make_settings_dirs(void)
{
	static const char path[] = CONFIG_SETTINGS_FILE_PATH;
	char dir[sizeof(path)];
	struct fs_dirent entry;
	int rc;

	for (size_t i = 1; path[i] != '\0'; i++) {
		if (path[i] != '/')
			continue;
		memcpy(dir, path, i);
		dir[i] = '\0';
		rc = fs_stat(dir, &entry);
		if (rc == -ENOENT)
			rc = fs_mkdir(dir);
		if (rc != 0) {
			LOG_ERR("cannot make %s (%d)", dir, rc);
			return -1;
		}
	}
	return 0;
}
#else
static int make_settings_dirs(void)
{
	return 0;
}
#endif

/*
 * The partition is erased whole, not file by file, as a new watch's: whatever is there, even a
 * file system littlefs cannot mount. Mounting it again then formats it.
 */
int sto_be_erase(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(USER_FS);
	const struct flash_area *fa;
	int rc;

	/* Fails when the mount at boot did, which leaves nothing to unmount */
	(void)fs_unmount(mp);
	rc = flash_area_open((uint8_t)(uintptr_t)mp->storage_dev, &fa);
	if (rc == 0) {
		rc = flash_area_erase(fa, 0, fa->fa_size);
		flash_area_close(fa);
	}
	if (rc != 0) {
		LOG_ERR("cannot erase %s (%d)", mp->mnt_point, rc);
		return -1;
	}
	rc = fs_mount(mp);
	if (rc != 0) {
		LOG_ERR("cannot mount %s (%d)", mp->mnt_point, rc);
		return -1;
	}
	/* What stood in for the system's resources is gone, if this build read it */
	if (resource_overrides())
		resource_changed();
	return make_settings_dirs();
}
