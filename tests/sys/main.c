// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * /sys test: the image the build made of tests/sys/sys/ and a generated large file, put into
 * the flash by the simulator before Zephyr mounts it, as the firmware's is. Every file reads back
 * as its source, so tools/mksys.py and Zephyr's littlefs agree on the format and the numbers; the
 * partition is read only. With TEST_SYS_BROKEN the simulator left /sys all 0xff: it is not
 * mounted, and was not formatted either.
 */
#include "expected.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* tests/sys/CMakeLists.txt makes data/big.bin this long, byte i being (i * 31 + 7) & 0xff */
#define BIG_LEN 300000
/* The erase block of the flash /sys is on */
#define SYS_BLOCK DT_PROP(DT_GPARENT(DT_NODELABEL(sys_partition)), erase_block_size)

static int s_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			s_failures++;                                                             \
		}                                                                                 \
	} while (0)

static uint8_t s_buf[4096];

static bool mounted(const char *point)
{
	const char *name;
	int i = 0;

	while (fs_readmount(&i, &name) == 0) {
		if (strcmp(name, point) == 0)
			return true;
	}
	return false;
}

static void run(const char *name, void (*fn)(void))
{
	int before = s_failures;

	fn();
	printf("%s - %s\n", s_failures == before ? "ok" : "not ok", name);
}

#ifndef TEST_SYS_BROKEN

static void test_mounted(void)
{
	CHECK(mounted("/sys"));
}

/* Each small file whole, in one read, then nothing more */
static void test_small_files(void)
{
	for (size_t i = 0; i < expected_count; i++) {
		const struct expected_file *e = &expected_files[i];
		struct fs_file_t f;
		ssize_t n;

		fs_file_t_init(&f);
		CHECK_EQ(fs_open(&f, e->path, FS_O_READ), 0);
		n = fs_read(&f, s_buf, sizeof(s_buf));
		CHECK_EQ(n, e->len);
		CHECK(n == (ssize_t)e->len && memcmp(s_buf, e->data, e->len) == 0);
		CHECK_EQ(fs_read(&f, s_buf, sizeof(s_buf)), 0);
		fs_close(&f);
	}
}

/* The large file in odd sized reads, across its blocks, then a seek back into it */
static void test_big_file(void)
{
	struct fs_dirent st;
	struct fs_file_t f;
	size_t at = 0;
	bool same = true;
	ssize_t n;

	CHECK_EQ(fs_stat("/sys/data/big.bin", &st), 0);
	CHECK_EQ(st.size, BIG_LEN);
	fs_file_t_init(&f);
	CHECK_EQ(fs_open(&f, "/sys/data/big.bin", FS_O_READ), 0);
	while ((n = fs_read(&f, s_buf, 3001)) > 0) {
		for (ssize_t k = 0; k < n; k++) {
			if (s_buf[k] != (uint8_t)(((at + (size_t)k) * 31 + 7) & 0xff))
				same = false;
		}
		at += (size_t)n;
	}
	CHECK(same);
	CHECK_EQ(at, BIG_LEN);
	CHECK_EQ(fs_seek(&f, 200000, FS_SEEK_SET), 0);
	CHECK_EQ(fs_read(&f, s_buf, 1), 1);
	CHECK_EQ(s_buf[0], (200000 * 31 + 7) & 0xff);
	fs_close(&f);
}

static void test_dirs(void)
{
	struct fs_dirent st;

	CHECK_EQ(fs_stat("/sys/dir/sub", &st), 0);
	CHECK_EQ(st.type, FS_DIR_ENTRY_DIR);
	CHECK_EQ(fs_stat("/sys/missing.txt", &st), -ENOENT);
}

/* Nothing written: a file is not opened for writing, nor created, removed or made a directory */
static void test_read_only(void)
{
	struct fs_file_t f;

	fs_file_t_init(&f);
	CHECK(fs_open(&f, "/sys/hello.txt", FS_O_RDWR) != 0);
	fs_file_t_init(&f);
	CHECK(fs_open(&f, "/sys/new.txt", FS_O_CREATE | FS_O_WRITE) != 0);
	CHECK(fs_unlink("/sys/hello.txt") != 0);
	CHECK(fs_mkdir("/sys/newdir") != 0);
	fs_file_t_init(&f);
	CHECK_EQ(fs_open(&f, "/sys/missing.txt", FS_O_READ), -ENOENT);
}

#else

static void test_not_mounted(void)
{
	struct fs_file_t f;

	CHECK(!mounted("/sys"));
	fs_file_t_init(&f);
	CHECK(fs_open(&f, "/sys/hello.txt", FS_O_READ) != 0);
}

/* The mount that failed wrote nothing: no-format, and read only */
static void test_not_formatted(void)
{
	const struct flash_area *fa;
	bool erased = true;

	CHECK_EQ(flash_area_open(PARTITION_ID(sys_partition), &fa), 0);
	/* The start of every block: littlefs writes a new file system's metadata there */
	for (off_t off = 0; off < (off_t)fa->fa_size; off += SYS_BLOCK) {
		CHECK_EQ(flash_area_read(fa, off, s_buf, sizeof(s_buf)), 0);
		for (size_t k = 0; k < sizeof(s_buf); k++) {
			if (s_buf[k] != 0xff)
				erased = false;
		}
	}
	CHECK(erased);
	flash_area_close(fa);
}

#endif

int main(void)
{
#ifndef TEST_SYS_BROKEN
	run("mounted", test_mounted);
	run("small files", test_small_files);
	run("big file", test_big_file);
	run("directories", test_dirs);
	run("read only", test_read_only);
#else
	run("not mounted", test_not_mounted);
	run("not formatted", test_not_formatted);
#endif
	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
	return 0;
}
