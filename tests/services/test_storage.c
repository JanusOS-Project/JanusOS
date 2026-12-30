// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Storage tests: keys and values through the storage thread to the real backend, and back.
 *
 * Each group uses keys of its own, "t<n>/...", as the flash keeps what earlier groups wrote. The
 * groups that save a table's worth of keys delete them again as they end (forget()): Zephyr's
 * settings file rewrites itself whole on every save once it holds more live keys than
 * CONFIG_SETTINGS_FILE_MAX_LINES, comparing each line with every later one, so each key left
 * over makes every later save slower. The backend's calls are counted by the wrappers in main.c,
 * so a check on be.saves tells how many writes reached the flash, and one on be.usages how many
 * times system/storage measured /user.
 */
#include "harness.h"

#include "services/services.h"
#include "storage/storage.h"

#include "datacenter/topics/system.h"

#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#include <string.h>

#define DELAY_MS CONFIG_JANUS_STORAGE_SAVE_DELAY_MS
#define PENDING	 CONFIG_JANUS_STORAGE_PENDING_MAX
#define POSTED	 CONFIG_JANUS_STORAGE_POST_MAX

/* What a load gave: how many keys, and the value of the key wanted */
struct got {
	osal_sem_t done;
	int status;
	int count;
	bool off_thread;
	const char *want;
	bool found;
	uint8_t val[CONFIG_JANUS_STORAGE_VALUE_MAX];
	size_t len;
	/* If set, deleted from the item callback: prefix "/" key */
	const char *delete_prefix;
	int delete_rc;
};

static void got_item(const char *key, const void *val, size_t len, void *user)
{
	struct got *g = user;
	char full[64];

	g->count++;
	if (!on_thread("storage"))
		g->off_thread = true;
	if (g->want != NULL && strcmp(key, g->want) == 0) {
		g->found = true;
		g->len = len;
		memcpy(g->val, val, len);
	}
	if (g->delete_prefix != NULL) {
		snprintf(full, sizeof(full), "%s/%s", g->delete_prefix, key);
		if (sto_kv_delete(full) != STO_OK)
			g->delete_rc = STO_EIO;
	}
}

static void got_done(int status, void *user)
{
	struct got *g = user;

	if (!on_thread("storage"))
		g->off_thread = true;
	g->status = status;
	osal_sem_post(g->done);
}

/* Load prefix and wait for it; g->want and g->delete_prefix are set by the caller */
static int load(const char *prefix, struct got *g)
{
	int rc;

	g->done = osal_sem_create(0, 1);
	g->status = -100;
	rc = sto_kv_load(prefix, got_item, got_done, g);
	if (rc == STO_OK)
		osal_sem_wait(g->done, OSAL_WAIT_FOREVER);
	osal_sem_delete(g->done);
	return rc == STO_OK ? g->status : rc;
}

/* The value of key under prefix, a uint32_t; -1 if there is none */
static int64_t load_u32(const char *prefix, const char *key)
{
	struct got g = { .want = key };
	uint32_t v;

	if (load(prefix, &g) != STO_OK || !g.found || g.len != sizeof(v))
		return -1;
	memcpy(&v, g.val, sizeof(v));
	return v;
}

/* Delete every key under prefix, and wait until it is written */
static void forget(const char *prefix)
{
	struct got g = { .delete_prefix = prefix };

	CHECK_EQ(load(prefix, &g), STO_OK);
	CHECK_EQ(g.delete_rc, STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
}

static int save_u32(const char *key, uint32_t v)
{
	return sto_kv_save(key, &v, sizeof(v));
}

/* How often test_fill() was called, whether ever off the storage thread, and what it returns */
static uint32_t s_fills;
static bool s_fill_off_thread;
static int s_fill_rc;

int test_fill(void)
{
	s_fills++;
	if (!on_thread("storage"))
		s_fill_off_thread = true;
	return s_fill_rc;
}

void test_storage_mount(void)
{
	struct got g = { 0 };

	/* The first load comes after the mount, on an empty, newly formatted /user */
	CHECK_EQ(load("t0", &g), STO_OK);
	CHECK_EQ(g.count, 0);
	CHECK(!g.off_thread);
	CHECK_EQ(be.inits, 1);
	CHECK(!be.off_thread);
	CHECK_EQ(s_fills, 1);
	CHECK(!s_fill_off_thread);
}

/* system/storage as the storage thread last published it */
static struct dc_system_storage storage_now(void)
{
	struct dc_system_storage st;

	memset(&st, 0xee, sizeof(st));
	CHECK_EQ(dc_read(&dc_system_storage, &st, sizeof(st)), DC_OK);
	return st;
}

/* The size of /user's partition, in KiB: littlefs's blocks are all of it */
static uint32_t user_kib(void)
{
	const struct flash_area *fa;
	uint32_t kib = 0;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) == 0) {
		kib = (uint32_t)(fa->fa_size / 1024);
		flash_area_close(fa);
	}
	return kib;
}

/* The file of a known size the usage group writes, and its size */
#define USAGE_FILE "/user/t16.bin"
#define USAGE_KIB  200
/* Room for what littlefs adds to a file of that size: the rest of its last block, and metadata */
#define USAGE_SLACK_KIB (3 * TEST_VENDOR_BLOCK / 1024)
/* The storage service's: a refresh this soon after a measurement does not measure */
#define REFRESH_MS 5000

/* Write USAGE_KIB of data into USAGE_FILE, from this thread: a test's file, not storage's */
static void write_usage_file(void)
{
	static uint8_t buf[1024];
	struct fs_file_t f;

	memset(buf, 0x5a, sizeof(buf));
	fs_file_t_init(&f);
	CHECK_EQ(fs_open(&f, USAGE_FILE, FS_O_CREATE | FS_O_WRITE), 0);
	for (int i = 0; i < USAGE_KIB; i++)
		CHECK_EQ(fs_write(&f, buf, sizeof(buf)), sizeof(buf));
	CHECK_EQ(fs_close(&f), 0);
}

/* Sleep until osal_time_ms() reads at least t */
static void sleep_until(uint32_t t)
{
	int32_t left = (int32_t)(t - osal_time_ms());

	if (left > 0)
		osal_sleep_ms((uint32_t)left);
}

static int refresh(void)
{
	return test_call(&dc_system_storage_refresh, NULL, 0);
}

/*
 * system/storage: measured once /user is mounted, the whole partition and what is in use; again
 * on a refresh, which sees a file of known size come and go; and not again on a refresh within
 * 5 s of the last measurement, which still replies
 */
void test_storage_usage(void)
{
	struct dc_system_storage before, after, now;
	uint32_t usages, measured;

	before = storage_now();
	CHECK_EQ(before.state, DC_STORAGE_MEASURED);
	CHECK_EQ(before.total_kib, user_kib());
	CHECK(before.used_kib > 0);
	CHECK_EQ(before.used_kib + before.free_kib, before.total_kib);
	CHECK_EQ(be.usages, 1);

	/* In use grows by the file's size, rounded up to whole blocks, with a little metadata */
	write_usage_file();
	osal_sleep_ms(REFRESH_MS);
	usages = be.usages;
	CHECK_EQ(refresh(), DC_OK);
	/* Measured before the reply: at most this */
	measured = osal_time_ms();
	CHECK_EQ(be.usages, usages + 1);
	after = storage_now();
	CHECK_EQ(after.state, DC_STORAGE_MEASURED);
	CHECK_EQ(after.total_kib, before.total_kib);
	CHECK(after.used_kib >= before.used_kib + USAGE_KIB);
	CHECK(after.used_kib <= before.used_kib + USAGE_KIB + USAGE_SLACK_KIB);
	CHECK_EQ(after.used_kib + after.free_kib, after.total_kib);

	/* Gone again, which a measurement would show: within 5 s nothing is measured */
	CHECK_EQ(fs_unlink(USAGE_FILE), 0);
	CHECK_EQ(refresh(), DC_OK);
	sleep_until(measured + REFRESH_MS - 100);
	CHECK_EQ(refresh(), DC_OK);
	CHECK_EQ(be.usages, usages + 1);
	now = storage_now();
	CHECK(memcmp(&now, &after, sizeof(now)) == 0);

	/* Past them, it is measured again, without the file */
	sleep_until(measured + REFRESH_MS + 100);
	CHECK_EQ(refresh(), DC_OK);
	CHECK_EQ(be.usages, usages + 2);
	now = storage_now();
	CHECK_EQ(now.state, DC_STORAGE_MEASURED);
	CHECK(now.used_kib + USAGE_KIB <= after.used_kib);
	CHECK_EQ(now.used_kib + now.free_kib, now.total_kib);
	CHECK(!be.off_thread);
}

void test_storage_roundtrip(void)
{
	struct got g = { .want = "a/b" };
	uint32_t saves = be.saves;

	CHECK_EQ(save_u32("t1/a/b", 0x12345678), STO_OK);
	/* Under t10, not t1: a prefix is a whole part of the key */
	CHECK_EQ(save_u32("t10/a", 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);

	CHECK_EQ(load("t1", &g), STO_OK);
	CHECK_EQ(g.count, 1);
	CHECK(g.found);
	CHECK_EQ(g.len, 4);
	CHECK_EQ(load_u32("t1", "a/b"), 0x12345678);
	CHECK(!g.off_thread);
	CHECK(!be.off_thread);
}

void test_storage_merge(void)
{
	uint32_t saves = be.saves;

	/* Five saves of one key, 100 ms apart: each pushes the write back */
	for (uint32_t i = 0; i < 5; i++) {
		CHECK_EQ(save_u32("t2/k", i), STO_OK);
		osal_sleep_ms(100);
	}
	osal_sleep_ms(DELAY_MS - 101);
	CHECK_EQ(be.saves, saves);
	osal_sleep_ms(100);
	/* Written once, the last value */
	CHECK_EQ(be.saves, saves + 1);
	CHECK(strcmp(be.last_key, "t2/k") == 0);
	CHECK_EQ(load_u32("t2", "k"), 4);
}

void test_storage_delete(void)
{
	struct got g = { 0 };
	uint32_t deletes = be.deletes;

	CHECK_EQ(save_u32("t3/k", 7), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(load_u32("t3", "k"), 7);
	CHECK_EQ(sto_kv_delete("t3/k"), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.deletes, deletes + 1);
	CHECK_EQ(load("t3", &g), STO_OK);
	CHECK_EQ(g.count, 0);

	/* A save and a delete of one key before the write merge too: only the delete is written */
	CHECK_EQ(save_u32("t3/m", 8), STO_OK);
	CHECK_EQ(sto_kv_delete("t3/m"), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.deletes, deletes + 2);
	CHECK_EQ(load_u32("t3", "m"), -1);
}

void test_storage_full(void)
{
	struct got g = { 0 };
	uint32_t saves = be.saves;
	char key[16];

	for (int i = 0; i < PENDING; i++) {
		snprintf(key, sizeof(key), "t4/%d", i);
		CHECK_EQ(save_u32(key, (uint32_t)i), STO_OK);
	}
	CHECK_EQ(be.saves, saves);
	/* One more: the table is written first, and this one waits in it */
	CHECK_EQ(save_u32("t4/extra", 99), STO_OK);
	CHECK_EQ(be.saves, saves + PENDING);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + PENDING + 1);

	CHECK_EQ(load("t4", &g), STO_OK);
	CHECK_EQ(g.count, PENDING + 1);
	CHECK_EQ(load_u32("t4", "extra"), 99);
	CHECK_EQ(load_u32("t4", "0"), 0);
	forget("t4");
}

void test_storage_invalid(void)
{
	char key[CONFIG_JANUS_STORAGE_KEY_MAX + 2];
	uint8_t val[CONFIG_JANUS_STORAGE_VALUE_MAX + 1];
	struct got g = { .want = "v" };
	uint32_t saves = be.saves;

	memset(val, 0x5a, sizeof(val));
	CHECK_EQ(sto_kv_save("", val, 1), STO_EINVAL);
	CHECK_EQ(sto_kv_save(NULL, val, 1), STO_EINVAL);
	CHECK_EQ(sto_kv_save("t5/k", NULL, 1), STO_EINVAL);
	CHECK_EQ(sto_kv_save("t5/k", val, 0), STO_EINVAL);
	CHECK_EQ(sto_kv_save("t5/k", val, sizeof(val)), STO_EINVAL);
	CHECK_EQ(sto_kv_delete(""), STO_EINVAL);
	CHECK_EQ(sto_kv_load("", got_item, got_done, &g), STO_EINVAL);
	CHECK_EQ(sto_kv_load("t5", got_item, NULL, &g), STO_EINVAL);

	/* One byte too long, then just long enough */
	memset(key, 'k', sizeof(key));
	memcpy(key, "t5/", 3);
	key[sizeof(key) - 1] = '\0';
	CHECK_EQ(sto_kv_save(key, val, 1), STO_EINVAL);
	CHECK_EQ(sto_kv_delete(key), STO_EINVAL);
	CHECK_EQ(sto_kv_load(key, got_item, got_done, &g), STO_EINVAL);
	key[sizeof(key) - 2] = '\0';
	CHECK_EQ(sto_kv_save(key, val, 1), STO_OK);

	/* The longest value goes through the backend whole */
	CHECK_EQ(sto_kv_save("t5/v", val, sizeof(val) - 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);
	CHECK_EQ(load("t5", &g), STO_OK);
	CHECK_EQ(g.count, 2);
	CHECK(g.found);
	CHECK_EQ(g.len, sizeof(val) - 1);
	CHECK(memcmp(g.val, val, sizeof(val) - 1) == 0);
}

void test_storage_fail(void)
{
	uint32_t saves = be.saves;

	/* A failed write stays in the table, and the next one writes it */
	be_fail_writes = 1;
	CHECK_EQ(save_u32("t6/k", 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_EIO);
	CHECK_EQ(be.saves, saves);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 1);
	CHECK_EQ(load_u32("t6", "k"), 1);

	/* Without a flush, it is tried again a delay after it failed */
	be_fail_writes = 1;
	CHECK_EQ(save_u32("t6/k", 2), STO_OK);
	osal_sleep_ms(DELAY_MS + 100);
	CHECK_EQ(be.saves, saves + 1);
	osal_sleep_ms(DELAY_MS);
	CHECK_EQ(be.saves, saves + 2);
	CHECK_EQ(load_u32("t6", "k"), 2);

	/* A value saved after one that failed replaces it */
	be_fail_writes = 1;
	CHECK_EQ(save_u32("t6/k", 3), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_EIO);
	CHECK_EQ(save_u32("t6/k", 4), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 3);
	CHECK_EQ(load_u32("t6", "k"), 4);
}

void test_storage_flush(void)
{
	uint32_t saves = be.saves;
	uint32_t t0;

	/* Nothing waiting: nothing written */
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves);

	CHECK_EQ(save_u32("t7/k", 5), STO_OK);
	t0 = osal_time_ms();
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK(osal_time_ms() - t0 < DELAY_MS);
	CHECK_EQ(be.saves, saves + 1);
	/* The delayed write still comes, and finds nothing */
	osal_sleep_ms(DELAY_MS);
	CHECK_EQ(be.saves, saves + 1);
}

void test_storage_load_saves(void)
{
	struct got g = { .delete_prefix = "t8" };
	uint32_t saves = be.saves, deletes = be.deletes;
	char key[16];

	CHECK_EQ(save_u32("t8/a", 1), STO_OK);
	CHECK_EQ(save_u32("t8/b", 2), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);

	/*
	 * A full table, and a load whose callback deletes each key it gets: the storage thread
	 * cannot wait for itself, so it writes the table there and then
	 */
	for (int i = 0; i < PENDING; i++) {
		snprintf(key, sizeof(key), "t9/%d", i);
		CHECK_EQ(save_u32(key, (uint32_t)i), STO_OK);
	}
	CHECK_EQ(load("t8", &g), STO_OK);
	CHECK_EQ(g.count, 2);
	CHECK_EQ(g.delete_rc, STO_OK);
	CHECK(!g.off_thread);
	CHECK_EQ(be.saves, saves + 2 + PENDING);

	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.deletes, deletes + 2);
	g = (struct got){ 0 };
	CHECK_EQ(load("t8", &g), STO_OK);
	CHECK_EQ(g.count, 0);
	CHECK(!be.off_thread);
	forget("t9");
}

/*
 * A write that fails while the table fills up behind it: the values being written keep their
 * entries, so the saves that find no room wait for the retry to free them, and none is lost
 */
void test_storage_fill_while_writing(void)
{
	struct got g = { .want = "b/0" };
	uint32_t saves = be.saves;
	char key[16];

	for (int i = 0; i < 10; i++) {
		snprintf(key, sizeof(key), "t12/a/%d", i);
		CHECK_EQ(save_u32(key, (uint32_t)i), STO_OK);
	}
	/* Each of the 10 writes takes 10 ms and fails: the runner is back in the middle of them */
	be_write_delay_ms = 10;
	be_fail_writes = 10;
	osal_sleep_ms(DELAY_MS + 50);
	CHECK(be_fail_writes > 0);
	/*
	 * PENDING more keys: the 10 being written still take their entries, so the last 10 of
	 * these wait, through the failure and its retry RETRY_MS later, which frees every entry
	 */
	for (int i = 0; i < PENDING; i++) {
		snprintf(key, sizeof(key), "t12/b/%d", i);
		CHECK_EQ(save_u32(key, 100 + (uint32_t)i), STO_OK);
	}
	be_write_delay_ms = 0;
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 10 + PENDING);
	CHECK_EQ(load("t12", &g), STO_OK);
	CHECK_EQ(g.count, 10 + PENDING);
	CHECK_EQ(load_u32("t12", "a/9"), 9);
	CHECK_EQ(load_u32("t12", "b/0"), 100);
	forget("t12");
}

/* A key saved again while its value is written: the entry stays, and the last value follows */
void test_storage_save_while_writing(void)
{
	uint32_t saves = be.saves;

	CHECK_EQ(save_u32("t13/k", 1), STO_OK);
	be_write_delay_ms = 100;
	osal_sleep_ms(DELAY_MS + 50);
	/* The write of 1 has started, and sleeps */
	CHECK_EQ(save_u32("t13/k", 2), STO_OK);
	osal_sleep_ms(100);
	CHECK_EQ(be.saves, saves + 1);
	be_write_delay_ms = 0;
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 2);
	CHECK_EQ(load_u32("t13", "k"), 2);
}

/* A flash that keeps failing with the table full: the save waits, then says it was not kept */
void test_storage_broken(void)
{
	struct got g = { 0 };
	uint32_t saves = be.saves;
	uint32_t t0;
	char key[16];

	be_fail_writes = UINT32_MAX;
	for (int i = 0; i < PENDING; i++) {
		snprintf(key, sizeof(key), "t14/%d", i);
		CHECK_EQ(save_u32(key, (uint32_t)i), STO_OK);
	}
	t0 = test_next_tick();
	CHECK_EQ(save_u32("t14/extra", 99), STO_EIO);
	CHECK_EQ(osal_time_ms() - t0, CONFIG_JANUS_STORAGE_FULL_WAIT_MS);
	CHECK_EQ(be.saves, saves);

	/* The flash comes back: every value taken in is written, the one turned down is not */
	be_fail_writes = 0;
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + PENDING);
	CHECK_EQ(load("t14", &g), STO_OK);
	CHECK_EQ(g.count, PENDING);
	CHECK_EQ(load_u32("t14", "extra"), -1);
	forget("t14");
}

static int post_u32(const char *key, uint32_t v)
{
	return sto_kv_post(key, &v, sizeof(v));
}

/*
 * Posting, for the gui thread, which must never wait: with room, a post is written as a save
 * is; with the table full and the flash failing, every post returns at once, the values stay
 * posted, and are written once the flash is back; only a new key with every posted entry taken
 * is turned down, at once too
 */
void test_storage_post(void)
{
	struct got g = { 0 };
	uint32_t saves = be.saves;
	uint32_t t0;
	char key[16];

	CHECK_EQ(post_u32("t15/q", 5), STO_OK);
	osal_sleep_ms(DELAY_MS + 50);
	CHECK_EQ(be.saves, saves + 1);
	CHECK_EQ(load_u32("t15", "q"), 5);
	CHECK_EQ(post_u32("", 1), STO_EINVAL);
	CHECK_EQ(sto_kv_post("t15/q", NULL, 4), STO_EINVAL);

	saves = be.saves;
	be_fail_writes = UINT32_MAX;
	for (int i = 0; i < PENDING; i++) {
		snprintf(key, sizeof(key), "t15/a/%d", i);
		CHECK_EQ(save_u32(key, (uint32_t)i), STO_OK);
	}
	/*
	 * At most one 1 ms tick boundary may fall inside the calls; a post that waited for room
	 * would take CONFIG_JANUS_STORAGE_FULL_WAIT_MS (>= 100 ms)
	 */
	t0 = osal_time_ms();
	CHECK_EQ(post_u32("t15/p/0", 1), STO_OK);
	CHECK_EQ(post_u32("t15/p/0", 2), STO_OK);
	for (int i = 1; i < POSTED; i++) {
		snprintf(key, sizeof(key), "t15/p/%d", i);
		CHECK_EQ(post_u32(key, 100 + (uint32_t)i), STO_OK);
	}
	CHECK(osal_time_ms() - t0 <= 1);

	/* The storage thread found no room, and leaves the posted values where they are */
	osal_sleep_ms(3 * DELAY_MS);
	t0 = osal_time_ms();
	CHECK_EQ(post_u32("t15/p/new", 7), STO_EFULL);
	CHECK_EQ(post_u32("t15/p/0", 3), STO_OK);
	CHECK(osal_time_ms() - t0 <= 1);
	CHECK_EQ(be.saves, saves);

	/*
	 * The flash comes back: the saved values and every posted one, its last value, are written
	 */
	be_fail_writes = 0;
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + PENDING + POSTED);
	CHECK_EQ(load("t15", &g), STO_OK);
	/* q, the saved ones and the posted ones; not p/new */
	CHECK_EQ(g.count, 1 + PENDING + POSTED);
	CHECK_EQ(load_u32("t15", "p/0"), 3);
	CHECK_EQ(load_u32("t15", "p/1"), 101);
	CHECK_EQ(load_u32("t15", "p/new"), -1);
	forget("t15");
}

void test_storage_erase(void)
{
	struct got g = { 0 };
	struct dc_system_storage st;
	uint32_t saves, usages;

	CHECK_EQ(save_u32("t11/a", 1), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	/* Waiting, not written yet: dropped, not written onto the empty flash */
	CHECK_EQ(save_u32("t11/b", 2), STO_OK);
	saves = be.saves;
	usages = be.usages;

	CHECK_EQ(services_erase_storage(), 0);
	CHECK_EQ(be.erases, 1);
	CHECK_EQ(s_fills, 2);
	/* The new file system measured as it is mounted, before the erase returns */
	CHECK_EQ(be.usages, usages + 1);
	st = storage_now();
	CHECK(st.state == DC_STORAGE_MEASURED && st.total_kib == user_kib() && st.used_kib > 0);
	CHECK_EQ(load("t11", &g), STO_OK);
	CHECK_EQ(g.count, 0);
	/* What the groups before kept is gone as well */
	g = (struct got){ 0 };
	CHECK_EQ(load("t1", &g), STO_OK);
	CHECK_EQ(g.count, 0);
	osal_sleep_ms(DELAY_MS + 100);
	CHECK_EQ(be.saves, saves);

	/* The new file system keeps what is saved from now on */
	CHECK_EQ(save_u32("t11/c", 3), STO_OK);
	CHECK_EQ(sto_kv_flush(), STO_OK);
	CHECK_EQ(be.saves, saves + 1);
	CHECK_EQ(load_u32("t11", "c"), 3);
	CHECK(!be.off_thread);

	/* Without what belongs on it, it is as one that does not mount */
	s_fill_rc = -1;
	CHECK_EQ(services_erase_storage(), -1);
	CHECK_EQ(s_fills, 3);
	CHECK_EQ(storage_now().state, DC_STORAGE_UNAVAILABLE);
	s_fill_rc = 0;
	CHECK_EQ(services_erase_storage(), 0);
	CHECK_EQ(s_fills, 4);
	CHECK_EQ(storage_now().state, DC_STORAGE_MEASURED);
	CHECK(!s_fill_off_thread);
}
