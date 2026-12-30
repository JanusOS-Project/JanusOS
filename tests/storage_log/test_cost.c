// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a log costs the flash, for docs/architecture/storage.md: the pages littlefs writes and reads
 * and the blocks it erases for each append, with the power diary's files and hours of a busy
 * day, on the watch's NAND geometry and the whole of /user, over a file and into the next one.
 * Only counts, which are the same on the watch; the time they take is not.
 */
#include "harness.h"

#include <zephyr/sys/util.h>

#define FILE_MAX (256 * 1024)
#define HOUR	 640
#define PER_FILE ((FILE_MAX - FILE_HEAD) / (BLOCK_HEAD + HOUR))
#define APPENDS	 (PER_FILE + 60)

/* Pages in a block of the chip: what a file's last block takes to be written again, at most */
#define PAGES 64

static struct flash_use s_sum, s_most;

static void add(void)
{
	s_sum.pages_read += flash.pages_read;
	s_sum.pages_written += flash.pages_written;
	s_sum.erases += flash.erases;
	s_most.pages_read = MAX(s_most.pages_read, flash.pages_read);
	s_most.pages_written = MAX(s_most.pages_written, flash.pages_written);
	s_most.erases = MAX(s_most.erases, flash.erases);
}

static void say(const char *what, uint32_t sum, uint32_t most, uint32_t n)
{
	printf("  %s: %u.%02u on average, %u at most\n", what, (unsigned int)(sum / n),
	       (unsigned int)(sum * 100 / n % 100), (unsigned int)most);
}

static void test_append(void)
{
	sto_log_t l = sto_log_open("cost", FILE_MAX);
	uint32_t first, last;

	CHECK(l != NULL);
	/* The first one makes the directory and finds out that there is no log */
	CHECK_EQ(append(l, BLOCK(1, HOUR)), STO_OK);
	for (uint32_t n = 2; n <= APPENDS; n++) {
		flash_clear();
		CHECK_EQ(append(l, BLOCK(n, HOUR)), STO_OK);
		add();
	}
	printf("%d appends of %d bytes:\n", APPENDS - 1, HOUR);
	say("pages written", s_sum.pages_written, s_most.pages_written, APPENDS - 1);
	say("pages read", s_sum.pages_read, s_most.pages_read, APPENDS - 1);
	say("blocks erased", s_sum.erases, s_most.erases, APPENDS - 1);
	CHECK_EQ(file_newest("cost"), 1);
	/* Half a block on average, the new data and the directory's page; and all of it at most */
	CHECK(s_sum.pages_written / (APPENDS - 1) <= PAGES / 2 + 4);
	CHECK(s_most.pages_written <= PAGES + 6);
	CHECK(s_sum.erases <= (APPENDS - 1) * 11 / 10);
	CHECK(s_most.erases <= 4);

	l = restart("cost", FILE_MAX);
	flash_clear();
	CHECK_EQ(read_all(l, &first, &last), APPENDS);
	printf("reading all %d: %u pages\n", APPENDS, (unsigned int)flash.pages_read);
	CHECK_EQ(flash.pages_written + flash.erases, 0);
}

static void tests(void)
{
	run("log: cost of an append", test_append);
}

int main(void)
{
	return test_main(true, false, tests);
}
