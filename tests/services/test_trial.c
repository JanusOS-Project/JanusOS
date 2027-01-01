// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Storage left alone, as on a trial run of Janus (janus.services.user_later): the services start
 * on a /user that holds someone else's data, the watch's own firmware on a watch, here a pattern
 * main.c writes over its first blocks. Until it is attached nothing may touch it, and the
 * services must run all the same; once attached it is Janus's, with what was saved meanwhile. The
 * resources hear of it only where a file on /user can stand in for one of /sys
 * (janus.services.user_later_overrides).
 */
#include "harness.h"

#include "services/services.h"
#include "storage/kv_backend.h"
#include "storage/storage.h"

#include "datacenter/topics/system.h"
#include "resources/path.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#include <stdarg.h>
#include <string.h>

#define DELAY_MS CONFIG_JANUS_STORAGE_SAVE_DELAY_MS
#define PENDING	 CONFIG_JANUS_STORAGE_PENDING_MAX
#define POSTED	 CONFIG_JANUS_STORAGE_POST_MAX

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

/* storage's lines saying a write failed and is tried again, as printed */
static unsigned int s_retries;

static void count_retries(const char *fmt)
{
	if (strstr(fmt, "trying again") != NULL)
		s_retries++;
}

/* The linker's --wrap (CMakeLists.txt) sends every printf() here */
int __wrap_printf(const char *fmt, ...);

int __wrap_printf(const char *fmt, ...)
{
	va_list ap;
	int n;

	count_retries(fmt);
	va_start(ap, fmt);
	n = vprintf(fmt, ap);
	va_end(ap);
	return n;
}

struct done {
	osal_sem_t sem;
	int status;
	int count;
	/* The value of key want, a uint32_t */
	const char *want;
	uint32_t val;
	bool off_thread;
};

static void count_item(const char *key, const void *val, size_t len, void *user)
{
	struct done *d = user;

	d->count++;
	if (d->want != NULL && strcmp(key, d->want) == 0 && len == sizeof(d->val))
		memcpy(&d->val, val, len);
}

static void note_done(int status, void *user)
{
	struct done *d = user;

	if (!on_thread("storage"))
		d->off_thread = true;
	d->status = status;
	osal_sem_post(d->sem);
}

/* Load prefix, wait for it: its status; d's count and val filled */
static int load(const char *prefix, struct done *d)
{
	int rc;

	d->sem = osal_sem_create(0, 1);
	d->status = -100;
	rc = sto_kv_load(prefix, count_item, note_done, d);
	if (rc == STO_OK)
		osal_sem_wait(d->sem, OSAL_WAIT_FOREVER);
	osal_sem_delete(d->sem);
	return rc == STO_OK ? d->status : rc;
}

static int save_u32(const char *key, uint32_t v)
{
	return sto_kv_save(key, &v, sizeof(v));
}

/* Whether the pattern main.c wrote is still in the blocks of /user given, as a mask of them */
static bool vendor_kept(uint32_t blocks)
{
	const struct flash_area *fa;
	uint8_t buf[64];
	bool kept = true;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0)
		return false;
	for (int b = 0; b < TEST_VENDOR_BLOCKS; b++) {
		if (!(blocks & (1u << b)))
			continue;
		for (uint32_t off = 0; off < TEST_VENDOR_SPAN && kept; off += sizeof(buf)) {
			uint32_t at = test_vendor_at(b) + off;

			if (flash_area_read(fa, at, buf, sizeof(buf)) != 0)
				kept = false;
			for (size_t i = 0; i < sizeof(buf) && kept; i++)
				kept = buf[i] == test_vendor_byte(at + i);
		}
	}
	flash_area_close(fa);
	return kept;
}

#define ALL_BLOCKS ((1u << TEST_VENDOR_BLOCKS) - 1)

static struct dc_system_storage storage_now(void)
{
	struct dc_system_storage st;

	memset(&st, 0xee, sizeof(st));
	CHECK_EQ(dc_read(&dc_system_storage, &st, sizeof(st)), DC_OK);
	return st;
}

void test_trial_boot(void)
{
	struct done d = { 0 };
	struct dc_system_storage st;

	/*
	 * The services load nothing, and nothing fails: they are ready with their defaults as soon
	 * as the storage thread, below this one, has run their loads
	 */
	CHECK_EQ(services_wait_ready(1000), 0);
	CHECK_EQ(load("t0", &d), STO_OK);
	CHECK_EQ(d.count, 0);
	CHECK(!d.off_thread);
	CHECK_EQ(be.inits, 0);
	CHECK_EQ(be.loads, 0);
	CHECK(vendor_kept(ALL_BLOCKS));

	/* Not attached: unavailable, sizes 0, and a refresh measures nothing either */
	st = storage_now();
	CHECK(st.state == DC_STORAGE_UNAVAILABLE && st.total_kib == 0 && st.used_kib == 0 &&
	      st.free_kib == 0);
	osal_sleep_ms(5000);
	CHECK_EQ(test_call(&dc_system_storage_refresh, NULL, 0), DC_OK);
	st = storage_now();
	CHECK(st.state == DC_STORAGE_UNAVAILABLE && st.total_kib == 0);
	CHECK_EQ(be.usages, 0);
}

void test_trial_saves_wait(void)
{
	uint32_t v = 7;

	CHECK_EQ(save_u32("t1/a", 1), STO_OK);
	CHECK_EQ(save_u32("t1/a", 2), STO_OK);
	CHECK_EQ(sto_kv_post("t1/p", &v, sizeof(v)), STO_OK);
	/* Long past the delay and a retry: not written, not tried again */
	osal_sleep_ms(4 * DELAY_MS + 2000);
	CHECK_EQ(s_retries, 0);
	CHECK_EQ(be.saves, 0);
	CHECK_EQ(be.deletes, 0);
	CHECK_EQ(sto_kv_flush(), STO_EIO);
	CHECK_EQ(services_flush_storage(), -1);
	CHECK_EQ(services_erase_storage(), -1);
	CHECK_EQ(be.erases, 0);
	CHECK_EQ(be.formats, 0);
	CHECK(vendor_kept(ALL_BLOCKS));
}

void test_trial_full(void)
{
	uint32_t t0;
	char key[16];
	int taken = 0, rc = STO_OK;

	/* Fill what the services and the group before left free; the next one fails at once */
	t0 = osal_time_ms();
	for (int i = 0; i <= PENDING && rc == STO_OK; i++) {
		snprintf(key, sizeof(key), "t2/%d", i);
		rc = save_u32(key, (uint32_t)i);
		if (rc == STO_OK)
			taken++;
	}
	CHECK_EQ(rc, STO_EIO);
	CHECK(taken < PENDING);
	/* No wait for room: well under the wait a full table has once attached */
	CHECK(osal_time_ms() - t0 < CONFIG_JANUS_STORAGE_FULL_WAIT_MS);
	/* A key in the table already still takes a new value */
	CHECK_EQ(save_u32("t1/a", 3), STO_OK);
	CHECK_EQ(be.saves, 0);
	CHECK(vendor_kept(ALL_BLOCKS));
}

/* The size of /user's partition, in KiB */
static uint32_t fa_kib(void)
{
	const struct flash_area *fa;
	uint32_t kib = 0;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) == 0) {
		kib = (uint32_t)(fa->fa_size / 1024);
		flash_area_close(fa);
	}
	return kib;
}

void test_trial_attach(void)
{
	struct done d = { 0 };
	struct dc_system_storage st;
	unsigned int revision = resource_revision();

	d.sem = osal_sem_create(0, 1);
	CHECK_EQ(sto_user_attach(note_done, &d), STO_OK);
	osal_sem_wait(d.sem, OSAL_WAIT_FOREVER);
	osal_sem_delete(d.sem);
	CHECK_EQ(d.status, STO_OK);
	CHECK(!d.off_thread);
	CHECK_EQ(be.formats, 1);
	CHECK_EQ(be.erases, 0);
	/*
	 * The first two blocks are littlefs's superblocks now: /user is a file system of Janus's
	 * own. The rest of the partition was not erased (be.erases): littlefs erases a block only
	 * before it first writes there.
	 */
	CHECK(!vendor_kept(1u << 0));
	CHECK(!vendor_kept(1u << 1));
	CHECK_EQ(sto_user_attach(note_done, &d), STO_EINVAL);
	/* An empty /user stands in for nothing: what is loaded of /sys is as good as before */
	CHECK_EQ(resource_revision(), revision);
	/* Measured as it is formatted, before done is called: the whole partition */
	CHECK_EQ(be.usages, 1);
	st = storage_now();
	CHECK_EQ(st.state, DC_STORAGE_MEASURED);
	CHECK_EQ(st.total_kib, fa_kib());
	CHECK(st.used_kib > 0 && st.used_kib + st.free_kib == st.total_kib);

	/* What waited is written, with its last value */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK(be.saves > 0);
	memset(&d, 0, sizeof(d));
	d.want = "a";
	CHECK_EQ(load("t1", &d), STO_OK);
	CHECK_EQ(d.count, 2);
	CHECK_EQ(d.val, 3);
	memset(&d, 0, sizeof(d));
	CHECK_EQ(load("t2", &d), STO_OK);
	CHECK(d.count > 0);
}

/* From now on as any boot: a full table is written, and the save waits in it */
void test_trial_any_boot(void)
{
	for (int i = 0; i <= PENDING; i++) {
		char key[16];

		snprintf(key, sizeof(key), "t3/%d", i);
		CHECK_EQ(save_u32(key, (uint32_t)i), STO_OK);
	}
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(services_erase_storage(), 0);
}

/*
 * Posts while the table is full: those the posted table takes wait there, a key beyond it is
 * turned down (STO_EFULL) and posted again later, as the face engine does; after the attach all
 * of them are written. Runs after test_trial_full(), which left the table full.
 */
void test_trial_posts(void)
{
	char key[16];
	uint32_t v;
	int rc = STO_OK, posted = 0;

	for (int i = 0; i <= POSTED && rc == STO_OK; i++) {
		snprintf(key, sizeof(key), "t4/%d", i);
		v = 100 + (uint32_t)i;
		rc = sto_kv_post(key, &v, sizeof(v));
		if (rc == STO_OK)
			posted++;
	}
	CHECK_EQ(rc, STO_EFULL);
	CHECK_EQ(posted, POSTED);
	osal_sleep_ms(2 * DELAY_MS);
	CHECK_EQ(be.saves, 0);
	CHECK_EQ(s_retries, 0);
}

/* After the attach: the key turned down is posted again, and every posted one is in the flash */
void test_trial_posts_after(void)
{
	struct done d = { .want = "0" };
	char key[16];
	uint32_t v = 100 + POSTED;

	snprintf(key, sizeof(key), "t4/%d", POSTED);
	CHECK_EQ(sto_kv_post(key, &v, sizeof(v)), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(load("t4", &d), STO_OK);
	CHECK_EQ(d.count, POSTED + 1);
	CHECK_EQ(d.val, 100);
	CHECK_EQ(s_retries, 0);
}

/* On the storage thread, as at a boot: /user mounted once more */
static void mount_again(int status, void *user)
{
	struct done *d = user;

	(void)status;
	CHECK_EQ(fs_unmount(&FS_FSTAB_ENTRY(DT_NODELABEL(user_fs))), 0);
	d->status = sto_be_init();
	osal_sem_post(d->sem);
}

/* How many revisions of the resources a mount of /user, as it is now, counts */
static unsigned int mounted(void)
{
	struct done d = { .status = -100 };
	unsigned int before = resource_revision();

	d.sem = osal_sem_create(0, 1);
	CHECK_EQ(sto_kv_load("t5", NULL, mount_again, &d), STO_OK);
	osal_sem_wait(d.sem, OSAL_WAIT_FOREVER);
	osal_sem_delete(d.sem);
	CHECK_EQ(d.status, 0);
	return resource_revision() - before;
}

/*
 * What is loaded of the resources goes stale only with what can change them: files on /user, in a
 * build that reads them there, as it is mounted and as it is erased. The settings are no such file
 */
void test_trial_resources(void)
{
	unsigned int read = resource_overrides() ? 1 : 0;
	unsigned int before;

	CHECK_EQ(mounted(), 0);
	CHECK_EQ(fs_mkdir("/user/lang"), 0);
	CHECK_EQ(mounted(), read);
	before = resource_revision();
	CHECK_EQ(services_erase_storage(), 0);
	CHECK_EQ(resource_revision() - before, read);
	CHECK_EQ(mounted(), 0);
}
