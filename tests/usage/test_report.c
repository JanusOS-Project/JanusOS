// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The diary's report: its commands, errors and pages.
 */
#include "harness.h"
#include "trace/report.h"

#include <stdio.h>
#include <stdlib.h>

static void commands(void)
{
	static const char *const wrong[] = {
		"usages",
		"usage ",
		"usage hours",
		"usage hours ",
		"usage hours -1",
		"usage hours 1x",
		"usage hours 4294967296",
		"usage hour 1",
		"usage names x",
		"usage events",
		"usage apps",
		"usage threads",
		"usage wakes",
		"",
		"power",
	};
	static const char *const tables[] = { "hours", "apps", "threads", "wakes" };
	char small[32], line[64];

	fresh(TEN, true);
	CHECK_STR(ask("usage"), "version=1 session=1 utc=0 offset=0 hours=0,1 events=0,0 pending=0 "
				"errors=0 sources=none\n");
	zone_min = -60;
	tell_clock();
	pass(2000);
	usage_set(USAGE_PANEL, 0);
	usage_set(USAGE_SUPPLY, 0);
	usage_add(USAGE_GPU_US, 0);
	usage_add(USAGE_RAISES, 0);
	CHECK_STR(ask("usage"), "version=1 session=1 utc=1798020002 offset=-60 hours=0,1 "
				"events=0,1 pending=1 errors=0 sources=panel+supply+gpu+raises\n");
	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
		CHECK_EQ(usage_report(wrong[i], answer, sizeof(answer)), -EINVAL);

	/* From the end on there is only the header, past it an error */
	for (size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++) {
		ask("usage %s 1", tables[i]);
		CHECK(strchr(answer, ','));
		CHECK_EQ(rows(), 0);
		CHECK_STR(ask("usage %s 2", tables[i]), "error -34");
	}
	CHECK_STR(ask("usage events 1"), "seq,utc,ms,kind,detail,extra,end,tail_ms\n");
	CHECK_STR(ask("usage events 2"), "error -34");
	CHECK_STR(ask("usage apps 0"), "hour,app,visits,lit_ms,light,run_ms,kcycles,gpu_us,"
				       "frames,inputs,tail_ms\n");
	CHECK_STR(ask("usage threads 0"), "hour,thread,kcycles,dark_kcycles\n");
	CHECK_STR(ask("usage wakes 0"), "hour,source,deep,idle\n");
	/* Nothing was told to be in front yet */
	snprintf(line, sizeof(line), "kind,id,name\nrate,0,100000000\napp,%u,other\n", USAGE_OTHER);
	CHECK_STR(ask("usage names"), line);
	CHECK(strstr(ask("usage hours 0"),
		     "seq,utc,offset_min,flags,span_ms,mv0,mv1,pct0,pct1,supply_ms,lit_ms,light,"
		     "frames,run0_ms,run1_ms,run2_ms,run3_ms,idle_ms,deep_ms,deep_n,"
		     "gpu_us,touch_ms,motion_ms,motor_ms,adv_slow_ms,adv_fast_ms,conn_idle_ms,"
		     "conn_fast_ms,sent,received,flash_read,flash_written,flash_erased,"
		     "wake_crown,wake_lower,wake_touch,wake_wrist,wake_other,raises,unused,"
		     "unused_ms,dark_deep_ms,wait_timer_ms,wait_radio_ms,wait_device_ms,"
		     "wait_cost_ms,wait_other_ms,build\n"
		     "0,1798020000,-60,8,2000,") == answer);

	/* No room */
	CHECK_EQ(usage_report("usage", small, sizeof(small)), -ENOSPC);
	CHECK_EQ(usage_report("usage hours 0", small, sizeof(small)), -ENOSPC);
	CHECK_EQ(usage_report("usage names", small, 5), -ENOSPC);
	CHECK_EQ(usage_report("usage events 0", small, sizeof(small)), -ENOSPC);
	CHECK_EQ(usage_report("usage events 0", small, 0), -ENOSPC);
}

/* Read a table page by page, size bytes each, and compare it with the whole one */
static void pages(const char *table, size_t size, bool by_hour)
{
	static char whole[4096], page[1024];
	char line[40];
	unsigned next = 0, last;
	size_t at, header;
	int n;

	snprintf(whole, sizeof(whole), "%s", ask("usage %s 0", table));
	CHECK(strlen(whole) > size);
	header = strcspn(whole, "\n") + 1;
	at = header;
	for (unsigned turns = 0; turns < 200; turns++) {
		snprintf(line, sizeof(line), "usage %s %u", table, next);
		n = usage_report(line, page, size);
		CHECK(n >= (int)header && !strncmp(page, whole, header));
		if (n <= (int)header)
			break;
		CHECK_EQ(n, strlen(page));
		CHECK(page[n - 1] == '\n');
		CHECK(!strncmp(whole + at, page + header, n - header));
		at += n - header;
		/* The number each row starts with, but the names are counted */
		last = next;
		if (strcmp(table, "names")) {
			page[n - 1] = '\0';
			next = strtoul(strrchr(page, '\n') + 1, NULL, 10) + 1;
		} else {
			for (const char *p = page + header; (p = strchr(p, '\n')); p++)
				next++;
		}
		CHECK(next > last);
		/* What comes next is another hour's */
		if (by_hour && whole[at])
			CHECK(strtoul(whole + at, NULL, 10) >= next);
	}
	CHECK_EQ(at, strlen(whole));
}

static void paging(void)
{
	static const char *const apps[] = { "face", "launcher", "settings" };

	fresh(TEN, true);
	tell_clock();
	set_thread(0, "idle", 0);
	set_thread(1, "gui", 0);
	for (unsigned h = 0; h < 4; h++) {
		/* The third hour is dark */
		for (unsigned i = 0; h != 2 && i < 3; i++) {
			usage_front(apps[i]);
			usage_set(USAGE_PANEL, 100);
			pass(1234);
			usage_set(USAGE_PANEL, 0);
		}
		threads[1].cycles += 5000000;
		usage_woken(USAGE_BY_DEVICE, "gpio@0");
		usage_idle(false, 1000);
		usage_idle(true, 1000);
		if (h < 3)
			minutes(60);
	}
	pages("hours", 700, true);
	pages("apps", 200, true);
	pages("threads", 80, true);
	pages("wakes", 50, true);
	pages("events", 100, false);
	pages("names", 60, false);
	/* An hour that does not fit whole is not given in part */
	CHECK_EQ(usage_report("usage apps 0", answer, 110), -ENOSPC);
	CHECK_STR(ask("usage names 50"), "error -34");
}

static void entry(void)
{
	CHECK(trace_report("usage", answer, sizeof(answer)) > 0);
	CHECK(!strncmp(answer, "version=1 ", 10));
	CHECK(trace_report("usage hours 0", answer, sizeof(answer)) > 0);
	CHECK(trace_report("power", answer, sizeof(answer)) > 0);
	CHECK(!strncmp(answer, "session=", 8));
	CHECK_EQ(trace_report("usage hours 99999", answer, sizeof(answer)), -ERANGE);
	CHECK_EQ(trace_report("reboot", answer, sizeof(answer)), -EINVAL);
	CHECK_EQ(trace_report("", answer, sizeof(answer)), -EINVAL);
}

void test_report(void)
{
	commands();
	paging();
	entry();
}
