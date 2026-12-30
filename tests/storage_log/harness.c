// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the log tests share, see harness.h. The storage starts as in the firmware, on
 * the flash simulator of the board; its own backend and littlefs run under the wrappers here.
 */
#include "harness.h"

#include "storage/kv_backend.h"
#include "storage/log_backend.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/topics.h"

#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define PAGE	    2048
#define BLOCK_SIZE  0x20000
#define RUNNER_PRIO 10
#define STACK_SIZE  (8 * 1024)

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

int test_failures;
struct flash_use flash;
uint32_t flash_fail_in;
bool flash_fails;
bool erase_fails;
uint32_t append_tears;
uint32_t append_delay_ms;
bool off_thread;
uint8_t block_buf[STO_LOG_BLOCK_MAX];

static osal_sem_t s_done;
static int s_rc;
static void (*s_test)(void);

/* ---------------------------------------------------------------- the flash */

int __real_flash_area_read(const struct flash_area *fa, off_t off, void *dst, size_t len);
int __real_flash_area_write(const struct flash_area *fa, off_t off, const void *src, size_t len);
int __real_flash_area_flatten(const struct flash_area *fa, off_t off, size_t len);
int __real_sto_be_erase(void);
int __real_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len);
int __wrap_flash_area_read(const struct flash_area *fa, off_t off, void *dst, size_t len);
int __wrap_flash_area_write(const struct flash_area *fa, off_t off, const void *src, size_t len);
int __wrap_flash_area_flatten(const struct flash_area *fa, off_t off, size_t len);
int __wrap_sto_be_erase(void);
int __wrap_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len);

static bool fails(void)
{
	return flash_fails || (flash_fail_in != 0 && --flash_fail_in == 0);
}

int __wrap_flash_area_read(const struct flash_area *fa, off_t off, void *dst, size_t len)
{
	if (len != 0)
		flash.pages_read += (uint32_t)((off + len - 1) / PAGE - off / PAGE + 1);
	return __real_flash_area_read(fa, off, dst, len);
}

int __wrap_flash_area_write(const struct flash_area *fa, off_t off, const void *src, size_t len)
{
	if (fails())
		return -EIO;
	flash.pages_written += (uint32_t)(len / PAGE);
	return __real_flash_area_write(fa, off, src, len);
}

int __wrap_flash_area_flatten(const struct flash_area *fa, off_t off, size_t len)
{
	if (fails())
		return -EIO;
	flash.erases += (uint32_t)(len / BLOCK_SIZE);
	return __real_flash_area_flatten(fa, off, len);
}

int __wrap_sto_be_erase(void)
{
	if (erase_fails) {
		erase_fails = false;
		(void)fs_unmount(&FS_FSTAB_ENTRY(DT_NODELABEL(user_fs)));
		return -1;
	}
	return __real_sto_be_erase();
}

int __wrap_sto_be_log_append(const char *name, int which, uint32_t at, const void *head,
			     size_t head_len, const void *data, size_t len)
{
	if (append_delay_ms)
		osal_sleep_ms(append_delay_ms);
	if (append_tears != 0) {
		append_tears--;
		(void)__real_sto_be_log_append(name, which, at, head, head_len, data, len / 2);
		return -1;
	}
	return __real_sto_be_log_append(name, which, at, head, head_len, data, len);
}

void flash_clear(void)
{
	memset(&flash, 0, sizeof(flash));
}

/* ---------------------------------------------------------------- the logs */

static void find_storage(const char *name, bool is_current, void *user)
{
	if (is_current && strcmp(name, "storage") == 0)
		*(bool *)user = true;
}

static void on_done(int rc, void *user)
{
	bool storage = false;

	(void)user;
	osal_thread_foreach(find_storage, &storage);
	if (!storage)
		off_thread = true;
	s_rc = rc;
	osal_sem_post(s_done);
}

int append(sto_log_t l, const void *data, size_t len)
{
	int rc = sto_log_append(l, data, len, on_done, NULL);

	if (rc != STO_OK)
		return rc;
	osal_sem_wait(s_done, OSAL_WAIT_FOREVER);
	return s_rc;
}

int read(sto_log_t l, void *buf)
{
	int rc = sto_log_read(l, buf, STO_LOG_BLOCK_MAX, on_done, NULL);

	if (rc != STO_OK)
		return rc;
	osal_sem_wait(s_done, OSAL_WAIT_FOREVER);
	return s_rc;
}

static uint8_t block_byte(uint32_t n, size_t i)
{
	return (uint8_t)(n * 7 + i * 13 + (i >> 8));
}

void block_make(uint32_t n, size_t len)
{
	sys_put_le32(n, block_buf);
	for (size_t i = 4; i < len; i++)
		block_buf[i] = block_byte(n, i);
}

int read_all(sto_log_t l, uint32_t *first, uint32_t *last)
{
	static uint8_t buf[STO_LOG_BLOCK_MAX];
	int count = 0, n;
	uint32_t at;

	*first = *last = 0;
	while ((n = read(l, buf)) > 0) {
		if (n < 4)
			return -1;
		at = sys_get_le32(buf);
		for (int i = 4; i < n; i++) {
			if (buf[i] != block_byte(at, (size_t)i)) {
				printf("  block %u is not as it was written\n", (unsigned int)at);
				return -1;
			}
		}
		if (count == 0) {
			*first = at;
		} else if (at != *last + 1) {
			printf("  block %u after %u\n", (unsigned int)at, (unsigned int)*last);
			return -1;
		}
		*last = at;
		count++;
	}
	return n < 0 ? -1 : count;
}

sto_log_t restart(const char *name, size_t file_max)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	sto_log_t l;

	CHECK_EQ(fs_unmount(mp), 0);
	CHECK_EQ(fs_mount(mp), 0);
	l = sto_log_open(name, file_max);
	CHECK(l != NULL);
	return l;
}

/* ---------------------------------------------------------------- the files */

static const char *path(const char *name, int which)
{
	static char p[48];

	snprintf(p, sizeof(p), "/user/%s/%d.log", name, which);
	return p;
}

long file_size(const char *name, int which)
{
	struct fs_dirent e;

	return fs_stat(path(name, which), &e) == 0 ? (long)e.size : -1;
}

static void file_open(struct fs_file_t *f, const char *name, int which, fs_mode_t mode)
{
	fs_file_t_init(f);
	CHECK_EQ(fs_open(f, path(name, which), mode), 0);
}

uint32_t file_number(const char *name, int which)
{
	uint8_t h[FILE_HEAD], want[FILE_HEAD];
	struct fs_file_t f;
	uint32_t number;
	bool whole;

	if (file_size(name, which) < FILE_HEAD)
		return 0;
	file_open(&f, name, which, FS_O_READ);
	whole = fs_read(&f, h, sizeof(h)) == sizeof(h);
	CHECK_EQ(fs_close(&f), 0);
	number = sys_get_le32(h + 8);
	head_make(want, number);
	return whole && memcmp(h, want, sizeof(h)) == 0 ? number : 0;
}

int file_newest(const char *name)
{
	uint32_t a = file_number(name, 0), b = file_number(name, 1);

	return a == 0 && b == 0 ? -1 : b > a;
}

void file_flip(const char *name, int which, long off)
{
	struct fs_file_t f;
	uint8_t b;

	file_open(&f, name, which, FS_O_RDWR);
	CHECK_EQ(fs_seek(&f, off, FS_SEEK_SET), 0);
	CHECK_EQ(fs_read(&f, &b, 1), 1);
	b ^= 0xff;
	CHECK_EQ(fs_seek(&f, off, FS_SEEK_SET), 0);
	CHECK_EQ(fs_write(&f, &b, 1), 1);
	CHECK_EQ(fs_close(&f), 0);
}

void file_cut(const char *name, int which, long size)
{
	struct fs_file_t f;

	file_open(&f, name, which, FS_O_RDWR);
	CHECK_EQ(fs_truncate(&f, size), 0);
	CHECK_EQ(fs_close(&f), 0);
}

void file_put(const char *name, int which, const void *p, size_t len)
{
	struct fs_file_t f;

	file_open(&f, name, which, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (len != 0)
		CHECK_EQ(fs_write(&f, p, len), (ssize_t)len);
	CHECK_EQ(fs_close(&f), 0);
}

void head_make(uint8_t *h, uint32_t number)
{
	memcpy(h, "JLOG", 4);
	sys_put_le16(1, h + 4);
	sys_put_le16(0, h + 6);
	sys_put_le32(number, h + 8);
	sys_put_le32(crc32_ieee(h, 12), h + 12);
}

/* ---------------------------------------------------------------- the runner */

void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s - %s\n", test_failures == before ? "ok" : "not ok", name);
}

static void runner(void *arg)
{
	(void)arg;
	s_test();
	CHECK(!off_thread);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

static int erase_user(void)
{
	const struct flash_area *fa;
	int rc;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0)
		return -1;
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	return rc;
}

int test_main(bool erased, bool user_later, void (*fn)(void))
{
	osal_kernel_init();
	s_test = fn;
	s_done = osal_sem_create(0, 1);
	if (s_done == NULL || (erased && erase_user() != 0) ||
	    dc_init(dc_topics, dc_topic_count) != DC_OK || storage_start(user_later) != STO_OK ||
	    osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot start\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
