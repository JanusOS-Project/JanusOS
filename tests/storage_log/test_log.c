// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A log through the storage thread to littlefs and back: what is read after what was appended, as
 * it goes on and after a restart; the bound on its size; files torn, damaged and left halfway,
 * made so through the file system; and a flash that is erased, not mounted, full or failing. Each
 * group starts with an empty /user, where the numbers of a log's files begin with 1.
 */
#include "harness.h"

#include "services/services.h"

#include <zephyr/fs/fs.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

/* The smallest files, and how many blocks of SMALL bytes one holds */
#define FILE_MAX  STO_LOG_FILE_MIN
#define SMALL	  1000
#define SMALL_ALL (BLOCK_HEAD + SMALL)
#define PER_FILE  ((FILE_MAX - FILE_HEAD) / SMALL_ALL)

/* Blocks appended to the group's log, whose numbers begin with 1 */
static uint32_t s_n;

static void append_small(sto_log_t l, int count)
{
	while (count--) {
		s_n++;
		CHECK_EQ(append(l, BLOCK(s_n, SMALL)), STO_OK);
	}
}

/* The log has the blocks from first to last, and nothing else; last 0 for an empty one */
#define CHECK_LOG(l, first_, last_)                                                                \
	do {                                                                                       \
		uint32_t f_, l_;                                                                   \
		CHECK_EQ(read_all(l, &f_, &l_), (last_) == 0 ? 0 : (int)((last_) - (first_)) + 1); \
		CHECK_EQ(f_, first_);                                                              \
		CHECK_EQ(l_, last_);                                                               \
	} while (0)

#ifndef TEST_USER_LATER

static uint8_t s_buf[STO_LOG_BLOCK_MAX];

/* An empty /user, and the group's log on it */
static sto_log_t fresh(const char *name)
{
	CHECK_EQ(services_erase_storage(), 0);
	s_n = 0;
	return sto_log_open(name, FILE_MAX);
}

static void not_called(int rc, void *user)
{
	(void)rc;
	(void)user;
	CHECK(false);
}

static void test_invalid(void)
{
	sto_log_t l = fresh("t0");

	CHECK(l != NULL);
	CHECK(sto_log_open(NULL, FILE_MAX) == NULL);
	CHECK(sto_log_open("", FILE_MAX) == NULL);
	CHECK(sto_log_open("a/b", FILE_MAX) == NULL);
	CHECK(sto_log_open("sixteen-letters-", FILE_MAX) == NULL);
	CHECK(sto_log_open("t0", FILE_MAX - 1) == NULL);
	CHECK_EQ(sto_log_append(NULL, s_buf, 1, not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_append(l, NULL, 1, not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_append(l, s_buf, 0, not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_append(l, s_buf, STO_LOG_BLOCK_MAX + 1, not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_append(l, s_buf, 1, NULL, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_read(NULL, s_buf, sizeof(s_buf), not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_read(l, NULL, sizeof(s_buf), not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_read(l, s_buf, STO_LOG_BLOCK_MAX - 1, not_called, NULL), STO_EINVAL);
	CHECK_EQ(sto_log_read(l, s_buf, sizeof(s_buf), NULL, NULL), STO_EINVAL);
}

/* A log nobody has appended to has no block, and reading it writes nothing */
static void test_empty(void)
{
	sto_log_t l = fresh("t1");
	struct fs_dirent e;

	flash_clear();
	CHECK_LOG(l, 0, 0);
	CHECK_LOG(l, 0, 0);
	CHECK_EQ(flash.pages_written + flash.erases, 0);
	CHECK_EQ(fs_stat("/user/t1", &e), -ENOENT);
}

/* Blocks of every length come back whole and in order, twice, and after a restart */
static void test_roundtrip(void)
{
	static const size_t len[] = { 4,    5,	  255,	256, 257,  1023, 2040,
				      2048, 2049, 4095, 4,   4096, 100,	 4096 };
	sto_log_t l = fresh("t2");

	/* In files with room for all of them */
	l = sto_log_open("t2b", 65536);
	for (uint32_t i = 0; i < ARRAY_SIZE(len); i++) {
		CHECK_EQ(append(l, BLOCK(i + 1, len[i])), STO_OK);
		CHECK_LOG(l, 1, i + 1);
	}
	CHECK_LOG(l, 1, ARRAY_SIZE(len));
	l = restart("t2b", 65536);
	for (uint32_t i = 0; i < ARRAY_SIZE(len); i++)
		CHECK_EQ(read(l, s_buf), (int)len[i]);
	CHECK_EQ(read(l, s_buf), 0);
	CHECK_EQ(file_number("t2b", 0), 1);
	CHECK_EQ(file_size("t2b", 1), -1);
}

/*
 * Many times around: no file is ever larger than its bound, the files take turns, and the log has
 * the last blocks, those of a full file at least, in order, also after a restart at any time and
 * without anyone reading it before the next append
 */
static void test_rotation(void)
{
	sto_log_t l = fresh("t3");
	uint32_t first, last, number, before = 1;

	for (int i = 1; i <= 5 * PER_FILE + 3; i++) {
		append_small(l, 1);
		CHECK(file_size("t3", 0) <= FILE_MAX);
		CHECK(file_size("t3", 1) <= FILE_MAX);
		number = file_number("t3", file_newest("t3"));
		CHECK_EQ(number, (s_n - 1) / PER_FILE + 1);
		CHECK_EQ(file_newest("t3"), (int)((number - 1) % 2));
		if (number != before)
			CHECK_EQ(number, before + 1);
		before = number;
		if (i % 3 == 0)
			l = restart("t3", FILE_MAX);
		if (i % 2 == 0) {
			CHECK(read_all(l, &first, &last) >= (int)MIN(s_n, PER_FILE + 1));
			CHECK_EQ(last, s_n);
			CHECK_EQ(first, number > 1 ? (number - 2) * PER_FILE + 1 : 1);
		}
	}
	/* Files that were allowed to be larger are read whole, and then kept to the new size */
	l = sto_log_open("t3c", 5 * FILE_MAX);
	s_n = 0;
	append_small(l, 4 * PER_FILE);
	l = restart("t3c", FILE_MAX);
	CHECK_LOG(l, 1, 4 * PER_FILE);
	append_small(l, 1);
	CHECK_EQ(file_newest("t3c"), 1);
	CHECK_LOG(l, 1, 4 * PER_FILE + 1);
	append_small(l, PER_FILE);
	CHECK_LOG(l, 4 * PER_FILE + 1, 5 * PER_FILE + 1);
}

/* The last block cut short at every length: the others are read, and the next goes elsewhere */
static void test_torn(void)
{
	const uint32_t len = 20;
	uint32_t first, last;
	sto_log_t l = NULL;
	long size;

	for (long cut = 1; cut < BLOCK_HEAD + (long)len; cut++) {
		l = fresh("t4");
		append_small(l, PER_FILE + 2);
		CHECK_EQ(append(l, BLOCK(s_n + 1, len)), STO_OK);
		size = file_size("t4", 1);
		file_cut("t4", 1, size - cut);
		l = restart("t4", FILE_MAX);
		CHECK_LOG(l, 1, s_n);
		CHECK_LOG(l, 1, s_n);
		/* A new file, in place of the oldest one; what is torn stays as it is */
		append_small(l, 1);
		CHECK_EQ(file_number("t4", 0), 3);
		CHECK_EQ(file_size("t4", 1), size - cut);
		CHECK_LOG(l, PER_FILE + 1, s_n);
	}
	/* Nor is anything added behind it when nobody read the log first */
	append_small(l, 2);
	file_cut("t4", 0, file_size("t4", 0) - 1);
	l = restart("t4", FILE_MAX);
	CHECK_EQ(append(l, BLOCK(s_n, SMALL)), STO_OK);
	CHECK_EQ(file_number("t4", 1), 4);
	CHECK(read_all(l, &first, &last) > 0);
	CHECK_EQ(last, s_n);
}

/* A block damaged in the middle: everything up to it, and all of the other file */
static void test_damaged(void)
{
	/* In the third block of a file: its length, its CRC, its data */
	static const long at[] = { 0, 1, 3, 4, BLOCK_HEAD, BLOCK_HEAD + SMALL - 1 };
	const long third = FILE_HEAD + 2 * SMALL_ALL;
	sto_log_t l;

	for (size_t i = 0; i < ARRAY_SIZE(at); i++) {
		/* In the file in use: the next append starts another one */
		l = fresh("t5");
		append_small(l, PER_FILE + 5);
		file_flip("t5", 1, third + at[i]);
		l = restart("t5", FILE_MAX);
		CHECK_LOG(l, 1, PER_FILE + 2);
		s_n = PER_FILE + 2;
		append_small(l, 1);
		CHECK_EQ(file_number("t5", 0), 3);
		CHECK_LOG(l, PER_FILE + 1, s_n);

		/* In the full one: the file in use goes on, and keeps what is left of the other */
		l = fresh("t5");
		append_small(l, PER_FILE + 5);
		file_flip("t5", 0, third + at[i]);
		l = restart("t5", FILE_MAX);
		append_small(l, 1);
		CHECK_EQ(file_number("t5", 0), 1);
		CHECK_EQ(file_number("t5", 1), 2);
		for (uint32_t n = 1; n <= 2 + 6; n++) {
			CHECK_EQ(read(l, s_buf), SMALL);
			block_make(n <= 2 ? n : PER_FILE + n - 2, SMALL);
			CHECK(memcmp(s_buf, block_buf, SMALL) == 0);
		}
		CHECK_EQ(read(l, s_buf), 0);
	}
}

/*
 * A header that does not read makes its file an empty one: damaged, or of another layout. The
 * numbers go on from the other file's.
 */
static void test_header(void)
{
	sto_log_t l;

	for (long off = 0; off < FILE_HEAD; off++) {
		l = fresh("t6");
		append_small(l, PER_FILE + 2);
		file_flip("t6", 0, off);
		l = restart("t6", FILE_MAX);
		CHECK_LOG(l, PER_FILE + 1, PER_FILE + 2);
		append_small(l, PER_FILE - 1);
		CHECK_EQ(file_number("t6", 0), 3);
		CHECK_LOG(l, PER_FILE + 1, s_n);
	}
	/* Neither reads: a new log */
	file_flip("t6", 0, 0);
	file_flip("t6", 1, 0);
	l = restart("t6", FILE_MAX);
	CHECK_LOG(l, 0, 0);
	s_n = 0;
	append_small(l, 1);
	CHECK_EQ(file_number("t6", 0), 1);
	CHECK_LOG(l, 1, 1);
}

/*
 * A change of files left halfway at each of its steps, whatever the file system made of them: the
 * full file is still there, whole, and stays until the log has gone on to fill the other one
 */
static void test_halfway(void)
{
	uint8_t next[FILE_HEAD + BLOCK_HEAD + 10];
	sto_log_t l;

	memset(next, 0x55, sizeof(next));
	for (int from = 0; from < 2; from++) {
		for (size_t left = 0; left <= sizeof(next); left++) {
			l = fresh("t7");
			/* A full file, 0 or 1, and the other one as the step left it */
			append_small(l, PER_FILE * (from + 1));
			head_make(next, (uint32_t)from + 2);
			file_put("t7", !from, next, left);
			l = restart("t7", FILE_MAX);
			CHECK_LOG(l, PER_FILE * from + 1, PER_FILE * (from + 1));
			append_small(l, 1);
			CHECK_EQ(file_newest("t7"), !from);
			CHECK_LOG(l, PER_FILE * from + 1, s_n);
			append_small(l, PER_FILE - 1);
			CHECK_LOG(l, PER_FILE * from + 1, s_n);
			l = restart("t7", FILE_MAX);
			CHECK_LOG(l, PER_FILE * from + 1, s_n);
		}
	}
}

/* An append ends a reading under way, and a log can be read again and again */
static void test_reading(void)
{
	sto_log_t l = fresh("t8");

	append_small(l, PER_FILE + 2);
	for (int n = 0; n < PER_FILE + 2; n++) {
		for (int i = 0; i <= n; i++)
			CHECK_EQ(read(l, s_buf), SMALL);
		if (n % 3 == 0)
			append_small(l, 1);
		else
			CHECK_LOG(l, (uint32_t)n + 2, s_n);
	}
	CHECK_LOG(l, 1, s_n);
}

struct chain {
	sto_log_t l;
	osal_sem_t over;
	uint32_t next, last;
	int rc;
};

static void next_link(int rc, void *user)
{
	struct chain *c = user;

	if (rc != STO_OK)
		c->rc = rc;
	if (c->next > c->last) {
		osal_sem_post(c->over);
		return;
	}
	rc = sto_log_append(c->l, BLOCK(c->next, SMALL), next_link, c);
	if (rc != STO_OK) {
		c->rc = rc;
		osal_sem_post(c->over);
	}
	c->next++;
}

/*
 * No call waits, whatever the flash is doing, and a log at work turns the next one down; one log's
 * done asks for the next block itself, while another is used and values are saved
 */
static void test_calls(void)
{
	sto_log_t l = fresh("t9"), other = sto_log_open("t9b", FILE_MAX);
	struct chain c = { .l = l, .next = 1, .last = PER_FILE + 4 };
	uint32_t t0;
	uint8_t v = 1;

	c.over = osal_sem_create(0, 1);
	append_delay_ms = 500;
	t0 = test_next_tick();
	next_link(STO_OK, &c);
	CHECK_EQ(sto_log_append(l, s_buf, 4, not_called, NULL), STO_EFULL);
	CHECK_EQ(sto_log_read(l, s_buf, sizeof(s_buf), not_called, NULL), STO_EFULL);
	osal_sleep_ms(100);
	CHECK_EQ(sto_log_append(l, s_buf, 4, not_called, NULL), STO_EFULL);
	CHECK(osal_time_ms() - t0 <= 101);
	append_delay_ms = 0;
	for (int i = 0; i < 4; i++) {
		uint8_t b[4] = { (uint8_t)i };

		CHECK_EQ(append(other, b, sizeof(b)), STO_OK);
		CHECK_EQ(sto_kv_save("t9/v", &v, 1), STO_OK);
		CHECK_EQ(sto_kv_flush(), STO_OK);
	}
	osal_sem_wait(c.over, OSAL_WAIT_FOREVER);
	CHECK_EQ(c.rc, 0);
	CHECK_LOG(l, 1, c.last);
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(read(other, s_buf), 4);
		CHECK_EQ(s_buf[0], i);
	}
	CHECK_EQ(read(other, s_buf), 0);
	osal_sem_delete(c.over);
}

/* /user erased while the log is used, also in the middle of a reading: it goes on as a new one */
static void test_erase(void)
{
	sto_log_t l = fresh("t10");

	append_small(l, PER_FILE + 3);
	CHECK_EQ(read(l, s_buf), SMALL);
	CHECK_EQ(services_erase_storage(), 0);
	CHECK_LOG(l, 0, 0);
	s_n = 0;
	append_small(l, 2);
	CHECK_EQ(file_number("t10", 0), 1);
	CHECK_LOG(l, 1, 2);
	/* The next call is an append */
	CHECK_EQ(read(l, s_buf), SMALL);
	CHECK_EQ(services_erase_storage(), 0);
	s_n = 0;
	append_small(l, 1);
	CHECK_LOG(l, 1, 1);
}

/* A volume that is not mounted: errors at once, and a log again once it is */
static void test_unmounted(void)
{
	sto_log_t l = fresh("t11");
	uint32_t t0;

	append_small(l, 1);
	erase_fails = true;
	CHECK_EQ(services_erase_storage(), -1);
	t0 = test_next_tick();
	CHECK_EQ(append(l, BLOCK(9, SMALL)), STO_EIO);
	CHECK_EQ(read(l, s_buf), STO_EIO);
	CHECK_EQ(append(l, BLOCK(9, SMALL)), STO_EIO);
	CHECK(osal_time_ms() - t0 <= 1);
	CHECK_EQ(services_erase_storage(), 0);
	CHECK_LOG(l, 0, 0);
	s_n = 0;
	append_small(l, 1);
	CHECK_LOG(l, 1, 1);
}

/*
 * Each write and erase of an append failing in turn, within a file and as it changes files: done is
 * told, and what the log had is still there, now and after a restart, where it goes on. Its last
 * block is there or not. Not without a restart: littlefs does not empty its cache after a write
 * that failed, and checks that it is, so it is only right again once mounted again.
 */
static void test_failing(void)
{
	uint32_t first, last, steps, fails = 0;
	sto_log_t l;

	for (int full = 0; full < 2; full++) {
		for (steps = 1;; steps++) {
			l = fresh("t12");
			append_small(l, full ? PER_FILE : 2);
			flash_fail_in = steps;
			if (append(l, BLOCK(s_n + 1, SMALL)) == STO_OK) {
				/* It has fewer steps than that: none of them failed */
				CHECK(flash_fail_in != 0);
				flash_fail_in = 0;
				break;
			}
			CHECK_EQ(flash_fail_in, 0);
			fails++;
			CHECK_LOG(l, 1, s_n);
			l = restart("t12", FILE_MAX);
			CHECK_EQ(read_all(l, &first, &last), last);
			CHECK_EQ(first, 1);
			CHECK(last == s_n || last == s_n + 1);
			s_n = last;
			append_small(l, 1);
			CHECK_LOG(l, 1, s_n);
		}
		CHECK(steps > (full ? 4 : 3));
	}
	printf("  %u steps failed\n", (unsigned int)fails);
}

/* What an append that failed left behind the good blocks is replaced by the next one */
static void test_replaced(void)
{
	sto_log_t l = fresh("t15");

	append_small(l, 2);
	append_tears = 1;
	CHECK_EQ(append(l, BLOCK(9, STO_LOG_BLOCK_MAX)), STO_EIO);
	CHECK(file_size("t15", 0) > FILE_HEAD + 2 * SMALL_ALL);
	/* Shorter than what was left */
	append_small(l, 1);
	CHECK_EQ(file_size("t15", 0), FILE_HEAD + 3 * SMALL_ALL);
	CHECK_LOG(l, 1, s_n);
	/* Twice: the next one goes to the other file, the last whole one stays in this one */
	append_tears = 2;
	CHECK_EQ(append(l, BLOCK(9, SMALL)), STO_EIO);
	CHECK_EQ(append(l, BLOCK(9, SMALL)), STO_EIO);
	append_small(l, 1);
	CHECK_EQ(file_number("t15", 1), 2);
	CHECK_LOG(l, 1, s_n);
	/* A new file that takes no block is tried again and again, and never costs the full one */
	append_small(l, PER_FILE - 1);
	append_tears = 7;
	for (int i = 0; i < 7; i++) {
		CHECK_EQ(append(l, BLOCK(s_n + 1, SMALL)), STO_EIO);
		CHECK_EQ(file_size("t15", 1), FILE_HEAD + PER_FILE * SMALL_ALL);
	}
	append_small(l, 1);
	CHECK_LOG(l, 4, s_n);
	l = restart("t15", FILE_MAX);
	CHECK_LOG(l, 4, s_n);
}

/*
 * A flash that takes nothing for a while: the block after two failures is to start the other file,
 * and nothing that was kept is lost by trying; no try is made by itself
 */
static void test_dead(void)
{
	sto_log_t l = fresh("t13");

	append_small(l, PER_FILE + 2);
	flash_fails = true;
	for (int i = 0; i < 10; i++)
		CHECK_EQ(append(l, BLOCK(s_n + 1, SMALL)), STO_EIO);
	flash_clear();
	osal_sleep_ms(60000);
	CHECK_EQ(flash.pages_read, 0);
	flash_fails = false;
	CHECK_LOG(l, 1, s_n);
	append_small(l, 1);
	CHECK_EQ(file_number("t13", 0), 3);
	CHECK_LOG(l, PER_FILE + 1, s_n);
	append_small(l, 1);
	CHECK_EQ(file_number("t13", 0), 3);

	/* A failure, a success, a failure: never two in a row, the same file */
	for (int i = 0; i < 3; i++) {
		flash_fail_in = 1;
		CHECK_EQ(append(l, BLOCK(s_n + 1, SMALL)), STO_EIO);
		append_small(l, 1);
	}
	CHECK_EQ(file_newest("t13"), 0);
	CHECK_EQ(file_number("t13", 0), 3);
}

/* Fill /user up to its last block, with files of one block each, or delete them again */
static void fill(bool with)
{
	static uint8_t zeros[2048];
	struct fs_file_t f;
	char name[24];
	bool more = true;

	for (int i = 0; more; i++) {
		snprintf(name, sizeof(name), "/user/fill%d", i);
		if (!with) {
			more = fs_unlink(name) == 0;
			continue;
		}
		fs_file_t_init(&f);
		CHECK_EQ(fs_open(&f, name, FS_O_CREATE | FS_O_WRITE), 0);
		more = fs_write(&f, zeros, sizeof(zeros)) == sizeof(zeros);
		(void)fs_close(&f);
	}
}

/*
 * No room: the append says so, and after two the log gives up its older file, which makes some. A
 * log whose newest file has not a block yet never touches the other one.
 */
static void test_full(void)
{
	sto_log_t l = fresh("t14");

	append_small(l, PER_FILE + 2);
	fill(true);
	CHECK_EQ(append(l, BLOCK(s_n + 1, SMALL)), STO_EIO);
	CHECK_LOG(l, 1, s_n);
	CHECK_EQ(append(l, BLOCK(s_n + 1, SMALL)), STO_EIO);
	CHECK_LOG(l, 1, s_n);
	append_small(l, 1);
	CHECK_EQ(file_number("t14", 0), 3);
	CHECK_LOG(l, PER_FILE + 1, s_n);
	fill(false);
	append_small(l, 1);
	CHECK_LOG(l, PER_FILE + 1, s_n);
}

static void tests(void)
{
	run("log: invalid", test_invalid);
	run("log: empty", test_empty);
	run("log: round trip", test_roundtrip);
	run("log: change of files", test_rotation);
	run("log: torn last block", test_torn);
	run("log: damaged block", test_damaged);
	run("log: damaged header", test_header);
	run("log: change of files left halfway", test_halfway);
	run("log: reading and appending", test_reading);
	run("log: calls never wait", test_calls);
	run("log: volume erased", test_erase);
	run("log: volume not mounted", test_unmounted);
	run("log: a write fails", test_failing);
	run("log: a failed write replaced", test_replaced);
	run("log: every write fails", test_dead);
	run("log: no room", test_full);
}

int main(void)
{
	return test_main(true, false, tests);
}

#else

static osal_sem_t s_attached;
static int s_attach_rc;

static void attached(int rc, void *user)
{
	(void)user;
	s_attach_rc = rc;
	osal_sem_post(s_attached);
}

/*
 * Left alone, the flash is not even read: the log is empty and takes nothing. Attached, it is a new
 * one.
 */
static void test_later(void)
{
	sto_log_t l = sto_log_open("t20", FILE_MAX);

	/* From before the storage thread has run: /sys is mounted by then */
	flash_clear();
	CHECK_LOG(l, 0, 0);
	for (int i = 0; i < 3; i++)
		CHECK_EQ(append(l, BLOCK(1, SMALL)), STO_EIO);
	CHECK_LOG(l, 0, 0);
	CHECK_EQ(flash.pages_read + flash.pages_written + flash.erases, 0);

	s_attached = osal_sem_create(0, 1);
	CHECK_EQ(sto_user_attach(attached, NULL), STO_OK);
	osal_sem_wait(s_attached, OSAL_WAIT_FOREVER);
	CHECK_EQ(s_attach_rc, STO_OK);
	CHECK_LOG(l, 0, 0);
	append_small(l, PER_FILE + 1);
	CHECK_LOG(l, 1, s_n);
	l = restart("t20", FILE_MAX);
	CHECK_LOG(l, 1, s_n);
}

static void tests(void)
{
	run("log: volume attached later", test_later);
}

int main(void)
{
	return test_main(true, true, tests);
}
#endif
