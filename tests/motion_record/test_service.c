// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The recorder as a service with its command, over restarts of the board: a recording begun by a
 * command goes on by itself after a restart, behind what is there, until a command stops it.
 */
#include "decode.h"
#include "harness.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/topics.h"
#include "health/outcome.h"
#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand.h"
#include "osal/osal.h"
#include "services/services.h"
#include "trace/report.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/base64.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC 0x7ec02dedu

/* How far the test is. QEMU keeps the SRAM across a reset. */
static __noinit struct {
	uint32_t magic, step;
	int failures;
	uint32_t outside;
	/* Of the first session: its pages, and what they were */
	uint32_t pages, crc;
	uint32_t keys;
} st;

static char s_answer[2048];
static uint8_t s_block[RECORD_BLOCK_PAGES * RECORD_PAGE];

bool service_begins(void)
{
	return st.magic != MAGIC;
}

static int ask(const char *line)
{
	int rc = trace_report(line, s_answer, sizeof(s_answer));

	CHECK(rc < 0 || (size_t)rc == strlen(s_answer));
	return rc;
}

static bool answer_has(const char *what)
{
	bool there = strstr(s_answer, what) != NULL;

	if (!there)
		printf("no \"%s\" in:\n%s", what, s_answer);
	return there;
}

/* Until the last job is over */
static void settle(void)
{
	do {
		k_sleep(K_MSEC(100));
		CHECK(ask("record") > 0);
	} while (strstr(s_answer, "state=busy"));
}

static void do_job(const char *line)
{
	CHECK_EQ(ask(line), 0);
	settle();
}

static uint32_t field(const char *name)
{
	const char *at = strstr(s_answer, name);

	return at ? strtoul(at + strlen(name), NULL, 10) : UINT32_MAX;
}

static uint32_t s_starts, s_stops, s_clocks, s_keys, s_touches, s_samples, s_outcomes, s_resets;

static void read_sample(uint32_t ms, const int16_t *mg, enum record_join join)
{
	ARG_UNUSED(ms);
	ARG_UNUSED(mg);
	s_samples++;
	s_resets += join == RECORD_RESET;
}

static void read_mark(enum record_mark mark, uint32_t ms, const uint8_t *data, size_t size)
{
	ARG_UNUSED(ms);
	ARG_UNUSED(data);
	ARG_UNUSED(size);
	s_starts += mark == RECORD_START;
	s_stops += mark == RECORD_STOP;
	s_clocks += mark == RECORD_CLOCK;
	s_keys += mark == RECORD_KEY;
	s_touches += mark == RECORD_TOUCH;
	s_outcomes += mark == RECORD_OUTCOME;
}

/* A block by the command, as the host reads it: how many pages up to the last */
static uint32_t export(uint32_t block)
{
	static const struct decoder decoder = { .sample = read_sample, .mark = read_mark };
	char line[40];
	uint32_t pages, at = 0, right = 0, session = 0, number = 0;
	size_t len;

	snprintf(line, sizeof(line), "record sum %u", (unsigned)block);
	CHECK(ask(line) > 0);
	pages = field("pages=");
	CHECK(pages <= RECORD_BLOCK_PAGES);
	snprintf(line, sizeof(line), "crc=%08x", 0);
	while (pages <= RECORD_BLOCK_PAGES && at < pages * RECORD_PAGE) {
		snprintf(line, sizeof(line), "record read %u %u", (unsigned)block, (unsigned)at);
		CHECK(ask(line) > 0);
		CHECK_EQ(base64_decode(&s_block[at], sizeof(s_block) - at, &len,
				       (const uint8_t *)s_answer, strlen(s_answer) - 1),
			 0);
		at += (uint32_t)len;
	}
	snprintf(line, sizeof(line), "record sum %u", (unsigned)block);
	CHECK(ask(line) > 0);
	snprintf(line, sizeof(line), "crc=%08x\n", crc32_ieee(s_block, pages * RECORD_PAGE));
	CHECK(answer_has(line));

	s_starts = s_stops = s_clocks = s_keys = s_touches = s_samples = s_outcomes = 0;
	s_resets = 0;
	for (uint32_t i = 0; i < pages; i++) {
		struct record_page *page = (struct record_page *)&s_block[i * RECORD_PAGE];

		if (!page_right(page))
			continue;
		CHECK(page_read(page, &decoder));
		CHECK_EQ(page->number, number + 1);
		CHECK_EQ(!!(page->flags & RECORD_FIRST), page->session != session);
		number = page->number;
		session = page->session;
		right++;
	}
	printf("block %u: %u pages, %u right, %u samples, %u outcomes, %u clocks\n",
	       (unsigned)block, (unsigned)pages, (unsigned)right, (unsigned)s_samples,
	       (unsigned)s_outcomes, (unsigned)s_clocks);
	return pages;
}

static void tell_keys(uint32_t n)
{
	for (; n; n--, st.keys++)
		record_key(RECORD_KEY_LOWER, true);
}

static void test_begin(void)
{
	static const char *const wrong[] = {
		"record go",
		"record sum",
		"record sum x",
		"record sum 794",
		"record read 704",
		"record read 704 x",
		"record read 704 131072",
		"record erase",
		"record erase 704",
		"record erase 704-794",
		"record erase 703-793",
		"record trial 704",
		"record start flash",
		"recorder",
	};
	struct sim_nand_stats before, after;
	uint32_t pages;

	settle();
	CHECK(answer_has("state=idle job=none to=none ended=never session=0 pages=0 "));
	CHECK(answer_has(" free=5760 memory=none flash=none\n"));
	CHECK(answer_has("chip: id=3cd1d1 blocks=1024 pages=64 page=2048 spare=128\n"));
	CHECK(answer_has("protection: 90 of 1024 blocks open\n"));
	CHECK(answer_has("window: 704-793 blank=90 recorded=0 torn=0 other=0 bad=0\n"));
	CHECK(answer_has("refused: none\n"));
	ARRAY_FOR_EACH(wrong, i) {
		if (ask(wrong[i]) != -EINVAL) {
			printf("  FAIL taken: %s\n", wrong[i]);
			test_failures++;
		}
	}

	CHECK_EQ(ask("record start"), 0);
	CHECK_EQ(ask("record check"), -EBUSY);
	settle();
	CHECK(answer_has("state=recording job=none to=flash ended=no session=1 pages=0 "));
	CHECK_EQ(ask("record erase 704-793"), -EBUSY);
	CHECK_EQ(ask("record start"), -EBUSY);
	CHECK_EQ(ask("record erase 1"), -EBUSY);

	/* A page is written once it is full, and nothing else */
	CHECK_EQ(sim_nand_stats(nand, &before), 0);
	tell_keys(800);
	record_touch(10, 20, true);
	record_touch(10, 20, false);
	k_sleep(K_MSEC(500));
	CHECK(ask("record") > 0);
	pages = field("pages=");
	CHECK(pages >= 3);
	CHECK_EQ(field("waiting="), 0);
	CHECK_EQ(field("lost="), 0);
	CHECK_EQ(sim_nand_stats(nand, &after), 0);
	CHECK_EQ(after.writes - before.writes, pages);
	CHECK_EQ(after.erases - before.erases, 1);
	CHECK_EQ(export(RECORD_WINDOW), pages);
	CHECK_EQ(s_starts, 1);
	st.pages = pages;
	st.crc = crc32_ieee(s_block, pages * RECORD_PAGE);
}

/* The board started again in the middle of it */
static void test_go_on(void)
{
	uint32_t pages;

	/* What comes before the window is read is kept */
	record_key(RECORD_KEY_CROWN, true);
	settle();
	CHECK(answer_has("state=recording job=none to=flash ended=no session=2 pages=0 "));
	do_job("record stop");
	CHECK(answer_has("state=idle job=none to=none ended=stopped session=2 pages="));
	CHECK_EQ(ask("record stop"), 0);
	settle();
	CHECK(answer_has(" flash=704\n"));
	pages = export(RECORD_WINDOW);
	/* One page is left out after a restart, and the first session is as it was */
	CHECK(pages >= st.pages + 2);
	CHECK_EQ(crc32_ieee(s_block, st.pages * RECORD_PAGE), st.crc);
	CHECK_EQ(s_block[st.pages * RECORD_PAGE], 0xff);
	CHECK_EQ(s_starts, 2);
	CHECK_EQ(s_stops, 1);
	/* The last keys were on their way as the board was reset */
	CHECK(s_keys > 1 && s_keys <= st.keys + 1);
	CHECK(s_samples > 0 && s_outcomes > 0 && s_resets > 0);
	CHECK_EQ(((struct record_page *)&s_block[(pages - 1) * RECORD_PAGE])->flags & RECORD_ENDED,
		 RECORD_ENDED);
}

static void test_rest(void)
{
	settle();
	CHECK(answer_has("state=idle job=none to=none ended=stopped "));
	CHECK(answer_has(" recorded=1 "));
	do_job("record erase 704-793");
	CHECK(answer_has("erase: 1 blocks erased, 90 blank\n"));
	CHECK(window_is_blank());
	/* Safe to repeat */
	do_job("record erase 704-793");
	CHECK(answer_has("erase: 0 blocks erased, 90 blank\n"));

	/* To memory, as asked for, or as the flash is not to be used */
	do_job("record start memory");
	CHECK(answer_has("state=recording job=none to=memory ended=no session=1 "));
	tell_keys(300);
	do_job("record stop");
	CHECK(answer_has(" memory=0-0 flash=none\n"));
	CHECK(export(0) >= 2);
	CHECK_EQ(s_keys, 300);
	CHECK_EQ(s_starts, 1);
	CHECK_EQ(s_stops, 1);
	sim_nand_open(nand, true);
	do_job("record start");
	sim_nand_open(nand, false);
	CHECK(answer_has("state=recording job=none to=memory "));
	CHECK(answer_has("refused: protection\n"));
	do_job("record stop");
	CHECK(window_is_blank());

	/* What waits is stored before the board turns off, and nothing has ended */
	do_job("record start");
	CHECK(answer_has(" to=flash ended=no session=1 pages=0 "));
	tell_keys(1);
	services_stopping();
	CHECK(ask("record") > 0);
	CHECK_EQ(field("pages="), 1);
	CHECK_EQ(export(RECORD_WINDOW), 1);
	CHECK_EQ(s_keys, 1);
	CHECK_EQ(s_block[offsetof(struct record_page, flags)], RECORD_FIRST);
	do_job("record stop");
	do_job("record erase 704-793");
	CHECK(window_is_blank());
	CHECK_EQ(outside(), st.outside);
}

static void runner(void *arg)
{
	ARG_UNUSED(arg);
	switch (st.step++) {
	case 0:
		run("begin", test_begin);
		break;
	case 1:
		run("go on", test_go_on);
		break;
	default:
		run("rest", test_rest);
		st.magic = 0;
		finish();
	}
	st.failures = test_failures;
	sys_reboot(SYS_REBOOT_COLD);
}

void test_service(void)
{
	if (service_begins()) {
		memset(&st, 0, sizeof(st));
		st.magic = MAGIC;
		st.failures = test_failures;
		chip_make();
		st.outside = outside();
	}
	test_failures = st.failures;
	osal_kernel_init();
	CHECK_EQ(dc_init(dc_topics, dc_topic_count), DC_OK);
	CHECK_EQ(services_start(false), 0);
	/* Below every service's thread, and above the recorder's queue, as whoever tells it */
	CHECK(osal_thread_create("runner", runner, NULL, 8192, CONFIG_JANUS_RECORD_PRIO - 1));
	osal_kernel_start();
}
