// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time service, as it runs in the firmware, on the system work queue, with the settings
 * service and the others started beside it. The settings service publishes settings/time as
 * soon as storage has loaded, long before these tests run, and the time service publishes the
 * clock from then on: what happened at boot is seen through the wrapper around the RTC, which
 * notes how things stood at the service's first read of it, the first step of every publish.
 *
 * Until fake_rtc_set(), the service is on the port's own RTC, Zephyr's rtc-emul, which reads as
 * never set at boot. After it, on a clock of the tests' own: it counts milliseconds, which
 * rtc-emul does not, so that a publish can be checked to the millisecond against where in the
 * minute the clock was. Times are compared only after time/set, or fake_rtc_set(), to a known
 * time.
 *
 * Every time/clock published is recorded with the uptime it came at, by a subscriber on a work
 * queue above the system one. Time is virtual, so every interval checked is exact.
 */
#include "harness.h"

#include "services/services.h"
#include "time/time_rtc.h"

#include "datacenter/fields.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"

#include <string.h>

#define RECORDER_PRIO 5
#define MAX_RECORDS   8

/* 2026-11-03 10:09:00 UTC, a Tuesday, winter time in London */
#define T_1009 1793700540LL
/* 2027-03-28 00:59 UTC, the minute before London's summer time starts */
#define T_SPRING 1806195540LL
/* 2027-10-31 00:59 UTC, 01:59 in London, the minute before its summer time ends */
#define T_AUTUMN 1824944340LL

struct record {
	uint32_t at;
	struct dc_time_clock c;
};

static struct record s_rec[MAX_RECORDS];
static size_t s_nrec;
static osal_sem_t s_rec_sem;
/* The recorder's executor, which also takes the replies to time/set */
static dc_exec_t s_ex;

/* The tests' clock: off until fake_rtc_set(); then it reads s_base_ms, plus the uptime since */
#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
static bool s_stopped;

void test_stop_rtc(void)
{
	s_stopped = true;
}
#endif

static bool s_fake;
static bool s_write_fails;
static unsigned int s_busy_reads;
static int64_t s_base_ms;
static uint32_t s_base_up;
static uint32_t s_rtc_writes;
static int64_t s_rtc_written;

/*
 * At the service's first read of the RTC, at boot: what the read gave, whether settings/time
 * had been published, and whether time/clock had
 */
static bool s_first_read_done;
static int s_first_read_rc;
static bool s_first_read_had_zone;
static bool s_first_read_had_clock;
static int64_t s_first_written;
/* The uptime then */
static uint32_t s_first_written_up;

/* Added to the uptime everyone reads through osal_time_ms() */
static uint32_t s_uptime_shift;

void test_uptime_shift(uint32_t shift)
{
	s_uptime_shift = shift;
}

int __real_time_rtc_read(int64_t *utc_s, uint32_t *ms);
int __real_time_rtc_write(int64_t utc_s);
int __wrap_time_rtc_read(int64_t *utc_s, uint32_t *ms);
int __wrap_time_rtc_write(int64_t utc_s);
uint32_t __real_osal_time_ms(void);
uint32_t __wrap_osal_time_ms(void);

/* On whichever thread the service reads from: main() before the scheduler counts too */
static void note_first_read(int rc)
{
	struct dc_settings_time st;
	struct dc_time_clock c;

	s_first_read_done = true;
	s_first_read_rc = rc;
	s_first_read_had_zone = dc_read(&dc_settings_time, &st, sizeof(st)) == DC_OK;
	s_first_read_had_clock = dc_read(&dc_time_clock, &c, sizeof(c)) == DC_OK;
}

int __wrap_time_rtc_read(int64_t *utc_s, uint32_t *ms)
{
	int64_t now;
	int rc;

#ifdef CONFIG_JANUS_POWER_MINUTE_POLL
	if (s_stopped)
		return -1;
#endif
	if (s_busy_reads) {
		s_busy_reads--;
		return TIME_RTC_BUSY;
	}
	if (!s_fake) {
		rc = __real_time_rtc_read(utc_s, ms);
		if (!s_first_read_done)
			note_first_read(rc);
		return rc;
	}
	now = s_base_ms + (uint32_t)(__real_osal_time_ms() - s_base_up);
	*utc_s = now / 1000;
	*ms = (uint32_t)(now % 1000);
	return 0;
}

int __wrap_time_rtc_write(int64_t utc_s)
{
	if (s_write_fails)
		return -1;
	if (s_rtc_writes++ == 0) {
		s_first_written = utc_s;
		s_first_written_up = __real_osal_time_ms();
	}
	s_rtc_written = utc_s;
	if (!s_fake)
		return __real_time_rtc_write(utc_s);
	s_base_ms = utc_s * 1000;
	s_base_up = __real_osal_time_ms();
	return 0;
}

uint32_t __wrap_osal_time_ms(void)
{
	return __real_osal_time_ms() + s_uptime_shift;
}

/* From now on the clock reads utc_s and ms more */
static void fake_rtc_set(int64_t utc_s, uint32_t ms)
{
	s_base_ms = utc_s * 1000 + ms;
	s_base_up = __real_osal_time_ms();
	s_fake = true;
}

void test_rtc_set(uint32_t utc_s)
{
	fake_rtc_set(utc_s, 0);
}

static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	if (s_nrec < MAX_RECORDS) {
		s_rec[s_nrec].at = osal_time_ms();
		memcpy(&s_rec[s_nrec].c, data, sizeof(s_rec[s_nrec].c));
		s_nrec++;
	}
	osal_sem_post(s_rec_sem);
}

/* Forget what was recorded, and every post for it */
static void records_clear(void)
{
	while (osal_sem_wait(s_rec_sem, 0) == OSAL_OK)
		;
	s_nrec = 0;
}

/* Wait until n are recorded, at most ms more */
static void records_wait(size_t n, uint32_t ms)
{
	uint32_t start = osal_time_ms();

	while (s_nrec < n && osal_time_ms() - start < ms)
		osal_sem_wait(s_rec_sem, ms - (osal_time_ms() - start));
	CHECK_EQ(s_nrec, n);
}

static void zone_set(const char *zone)
{
	struct dc_settings_time st = { 0 };

	snprintf(st.zone, sizeof(st.zone), "%s", zone);
	CHECK_EQ(dc_publish(&dc_settings_time, &st, sizeof(st)), DC_OK);
}

struct call_done {
	osal_sem_t sem;
	int status;
};

static void on_done(int status, const void *result, void *user)
{
	struct call_done *d = user;

	(void)result;
	d->status = status;
	osal_sem_post(d->sem);
}

/* A command to the service, waiting for the reply */
static int time_call(const struct dc_topic *command, const void *args, size_t size)
{
	struct call_done d = { .sem = osal_sem_create(0, 1), .status = 1 };

	CHECK(d.sem != NULL);
	CHECK_EQ(dc_call(command, args, size, s_ex, on_done, &d, 1000, NULL), DC_OK);
	CHECK_EQ(osal_sem_wait(d.sem, 2000), OSAL_OK);
	osal_sem_delete(d.sem);
	return d.status;
}

static int time_set(int64_t epoch)
{
	struct dc_time_set a = { .epoch = (uint32_t)epoch };

	return time_call(&dc_time_set, &a, sizeof(a));
}

static int time_set_local(const struct dc_time_set_local *a)
{
	return time_call(&dc_time_set_local, a, sizeof(*a));
}

static void check_clock(const struct dc_time_clock *c, int64_t epoch, int offset, int hour,
			int minute)
{
	CHECK_EQ(c->epoch, epoch);
	CHECK_EQ(c->utc_offset_min, offset);
	CHECK_EQ(c->hour, hour);
	CHECK_EQ(c->minute, minute);
}

/*
 * At boot, as seen at the service's first read of the RTC: settings/time was there already and
 * time/clock not, so nothing was published before the zone; the RTC read as never set, and was
 * set to the default time, from which it has run since. Then time/set to a known time publishes
 * it at once, the date in full.
 */
void test_time_boot(void)
{
	struct dc_time_clock c;
	osal_workq_t q = osal_workq_create("recorder", STACK_SIZE, RECORDER_PRIO);
	int64_t utc, elapsed;
	uint32_t ms, since, waited;

	s_ex = q != NULL ? dc_exec_create_workq(q) : NULL;
	s_rec_sem = osal_sem_create(0, 1000);
	CHECK(s_ex != NULL && s_rec_sem != NULL);

	/*
	 * Run first, this may come before the boot is over: wait for it as the firmware's boot
	 * thread does, until settings/time is out, then for the time service to take it
	 */
	CHECK_EQ(services_wait_ready(CONFIG_JANUS_SVC_BOOT_WAIT_MS), 0);
	for (waited = 0; dc_read(&dc_time_clock, &c, sizeof(c)) != DC_OK && waited < 1000; waited++)
		osal_sleep_ms(1);

	CHECK(s_first_read_done);
	CHECK(s_first_read_had_zone);
	CHECK(!s_first_read_had_clock);
	CHECK_EQ(s_first_read_rc, TIME_RTC_UNSET);
	/* Only the default time so far: nothing else has set the clock */
	CHECK_EQ(s_rtc_writes, 1);
	CHECK_EQ(s_first_written, CONFIG_JANUS_TIME_DEFAULT_EPOCH);
	/*
	 * Run on from it since, but not further than the uptime since: rtc-emul counts a second on
	 * a work item of its own every 1000 ms, not from when it was set, so its first second may
	 * come up to 1 s after the write. Waiting until 2 s have passed since the write, however
	 * soon after boot this runs, it must have counted at least one. Over long, it falls a
	 * little behind (2 s in 21 minutes), so the uptime is only an upper bound.
	 */
	since = __real_osal_time_ms() - s_first_written_up;
	if (since < 2000) {
		osal_sleep_ms(2000 - since);
		since = 2000;
	}
	CHECK_EQ(__real_time_rtc_read(&utc, &ms), 0);
	elapsed = utc - CONFIG_JANUS_TIME_DEFAULT_EPOCH;
	CHECK(elapsed > 0 && elapsed <= since / 1000 + 1);
	CHECK_EQ(dc_read(&dc_time_clock, &c, sizeof(c)), DC_OK);

	/* Subscribed, the current value comes first: let it, then count from a clean start */
	CHECK(dc_subscribe(&dc_time_clock, s_ex, on_clock, NULL) != NULL);
	osal_sleep_ms(10);
	records_clear();
	CHECK_EQ(time_set(T_1009), DC_OK);
	records_wait(1, 100);
	CHECK_EQ(s_rtc_written, T_1009);
	check_clock(&s_rec[0].c, T_1009, 0, 10, 9);
	CHECK_EQ(s_rec[0].c.year, 2026);
	CHECK_EQ(s_rec[0].c.month, 11);
	CHECK_EQ(s_rec[0].c.day, 3);
	CHECK_EQ(s_rec[0].c.weekday, 2);
	/* The topic has no seconds: they are worked out from minute_uptime_ms */
	for (size_t i = 0; i < dc_time_clock.nfields; i++)
		CHECK(strcmp(dc_time_clock.fields[i].name, "second") != 0);
}

/*
 * From 10:09:30.250: published at once, the start of the minute 30250 ms back; then at the
 * start of each minute, 29750 ms later and every 60000 ms after that
 */
void test_time_minutes(void)
{
	fake_rtc_set(T_1009 + 30, 250);
	records_clear();
	/* The same zone again: published at once all the same */
	zone_set("Europe/London");
	records_wait(1, 100);
	check_clock(&s_rec[0].c, T_1009 + 30, 0, 10, 9);
	CHECK_EQ(s_rec[0].c.minute_uptime_ms, s_rec[0].at - 30250);

	records_wait(3, 29750 + 60000 + 100);
	CHECK_EQ(s_rec[1].at - s_rec[0].at, 29750);
	CHECK_EQ(s_rec[2].at - s_rec[1].at, 60000);
	check_clock(&s_rec[1].c, T_1009 + 60, 0, 10, 10);
	check_clock(&s_rec[2].c, T_1009 + 120, 0, 10, 11);
	CHECK_EQ(s_rec[1].c.minute_uptime_ms, s_rec[1].at);
	CHECK_EQ(s_rec[2].c.minute_uptime_ms - s_rec[1].c.minute_uptime_ms, 60000);
	/* The second, as a watch face would work it out, 12.5 s into the minute */
	osal_sleep_ms(12500);
	CHECK_EQ((osal_time_ms() - s_rec[2].c.minute_uptime_ms) / 1000, 12);

	/* A temporarily busy clock must not lose a forced update in the
	 * same minute. The next boundary must keep its original phase.
	 */
	records_clear();
	s_busy_reads = 1;
	zone_set("Europe/London");
	records_wait(1, 100);
	check_clock(&s_rec[0].c, T_1009 + 132, 0, 10, 11);
	s_busy_reads = 1;
	records_wait(2, 48000);
	check_clock(&s_rec[1].c, T_1009 + 180, 0, 10, 12);
	CHECK_EQ(s_rec[1].c.minute_uptime_ms - s_rec[0].c.minute_uptime_ms, 60000);
	CHECK(s_rec[1].at > s_rec[1].c.minute_uptime_ms);

	/* A stuck device cannot turn the short retry into a polling loop. */
	s_busy_reads = 3;
	zone_set("Europe/London");
	osal_sleep_ms(100);
	CHECK_EQ(s_busy_reads, 1);
	CHECK_EQ(s_nrec, 2);
	s_busy_reads = 0;
	records_clear();
	zone_set("Europe/London");
	records_wait(1, 100);
}

/*
 * time/set writes the RTC and publishes at once, realigned to the new minute; across both of
 * London's changes, the next minute has the new offset, and the one after goes on from it
 */
void test_time_set_dst(void)
{
	uint32_t ms_before;

	records_clear();
	CHECK_EQ(time_set(T_SPRING), DC_OK);
	records_wait(1, 100);
	CHECK_EQ(s_rtc_written, T_SPRING);
	check_clock(&s_rec[0].c, T_SPRING, 0, 0, 59);
	CHECK_EQ(s_rec[0].c.minute_uptime_ms, s_rec[0].at);
	records_wait(2, 60000 + 100);
	CHECK_EQ(s_rec[1].at - s_rec[0].at, 60000);
	/* 01:00 UTC is 02:00 in summer time */
	check_clock(&s_rec[1].c, T_SPRING + 60, 60, 2, 0);
	CHECK_EQ(s_rec[1].c.day, 28);

	records_clear();
	ms_before = osal_time_ms();
	CHECK_EQ(time_set(T_AUTUMN), DC_OK);
	records_wait(1, 100);
	CHECK(s_rec[0].at - ms_before < 100);
	check_clock(&s_rec[0].c, T_AUTUMN, 60, 1, 59);
	records_wait(3, 2 * 60000 + 100);
	/* 01:00 UTC is 01:00 in winter time: the hour from 01:00 comes round again */
	check_clock(&s_rec[1].c, T_AUTUMN + 60, 0, 1, 0);
	check_clock(&s_rec[2].c, T_AUTUMN + 120, 0, 1, 1);
	CHECK_EQ(s_rec[2].at - s_rec[1].at, 60000);
}

/*
 * time/set_local takes what a clock in London is to read, whatever the offset is in force when
 * it comes: set in winter to a summer time and back, the clock reads what was asked, on the
 * second, and the minute after it begins when it should. The first of the times that come twice,
 * and a skipped one an hour later (test_zones.c has them all). What does not exist, or cannot be
 * written, changes and publishes nothing.
 */
void test_time_set_local(void)
{
	static const struct {
		struct dc_time_set_local a;
		int64_t utc_s;
		int offset, hour, minute;
	} good[] = {
		{ { 2027, 7, 1, 10, 0, 0 }, 1814432400LL, 60, 10, 0 },
		{ { 2028, 2, 29, 12, 0, 1 }, 1835438401LL, 0, 12, 0 },
		{ { 2027, 10, 31, 1, 30, 30 }, 1824942630LL, 60, 1, 30 },
		{ { 2027, 3, 28, 1, 30, 59 }, 1806197459LL, 60, 2, 30 },
		{ { 2000, 1, 1, 0, 0, 0 }, 946684800LL, 0, 0, 0 },
		{ { 2099, 12, 31, 23, 59, 59 }, 4102444799LL, 0, 23, 59 },
		{ { 2026, 11, 3, 10, 9, 0 }, T_1009, 0, 10, 9 },
	};
	static const struct dc_time_set_local bad[] = {
		{ 1999, 12, 31, 23, 59, 0 }, { 2100, 1, 1, 0, 0, 0 },  { 2027, 0, 1, 0, 0, 0 },
		{ 2027, 13, 1, 0, 0, 0 },    { 2027, 1, 0, 0, 0, 0 },  { 2027, 1, 32, 0, 0, 0 },
		{ 2027, 2, 29, 0, 0, 0 },    { 2028, 2, 30, 0, 0, 0 }, { 2027, 4, 31, 0, 0, 0 },
		{ 2027, 1, 1, 24, 0, 0 },    { 2027, 1, 1, 0, 60, 0 }, { 2027, 1, 1, 0, 0, 60 },
		{ 2027, 1, 1, 0, 0, 255 },   { 0, 0, 0, 0, 0, 0 },
	};
	uint32_t writes;

	for (size_t i = 0; i < DC_ARRAY_SIZE(good); i++) {
		records_clear();
		CHECK_EQ(time_set_local(&good[i].a), DC_OK);
		records_wait(1, 100);
		CHECK_EQ(s_rtc_written, good[i].utc_s);
		check_clock(&s_rec[0].c, good[i].utc_s, good[i].offset, good[i].hour,
			    good[i].minute);
		CHECK_EQ(s_rec[0].c.year, good[i].a.year);
		CHECK_EQ(s_rec[0].c.month, good[i].a.month);
		CHECK_EQ(s_rec[0].c.day, good[i].a.day);
		CHECK_EQ(s_rec[0].c.minute_uptime_ms, s_rec[0].at - good[i].a.second * 1000u);
	}

	records_clear();
	writes = s_rtc_writes;
	for (size_t i = 0; i < DC_ARRAY_SIZE(bad); i++)
		CHECK_EQ(time_set_local(&bad[i]), DC_EINVAL);
	CHECK_EQ(s_rtc_writes, writes);
	s_write_fails = true;
	CHECK_EQ(time_set_local(&good[0].a), DC_EINVAL);
	CHECK_EQ(time_set(T_SPRING), DC_EINVAL);
	s_write_fails = false;
	CHECK_EQ(s_nrec, 0);

	/* A zone the table does not have is London here too */
	zone_set("Mars/Olympus_Mons");
	records_wait(1, 100);
	CHECK_EQ(time_set_local(&good[0].a), DC_OK);
	CHECK_EQ(s_rtc_written, good[0].utc_s);
	zone_set("Europe/London");
	records_wait(3, 100);
}

/* A change of zone publishes at once, at the same epoch; a zone not in the table is London */
void test_time_zone_change(void)
{
	fake_rtc_set(T_SPRING + 3600, 0);
	records_clear();
	zone_set("Europe/London");
	records_wait(1, 100);
	zone_set("Mars/Olympus_Mons");
	records_wait(2, 100);
	CHECK_EQ(s_rec[0].c.epoch, s_rec[1].c.epoch);
	check_clock(&s_rec[1].c, T_SPRING + 3600, 60, 2, 59);
	zone_set("Europe/London");
	records_wait(3, 100);
}

/*
 * The uptime wrapping in the middle of a minute: the second worked out by unsigned subtraction
 * is still right
 */
void test_time_uptime_wrap(void)
{
	uint32_t now;

	/* The uptime 10 s before it wraps, the clock 5 s before 10:10 */
	s_uptime_shift = 0xffffffffu - 10000 + 1 - __real_osal_time_ms();
	fake_rtc_set(T_1009 + 55, 0);
	records_clear();
	zone_set("Europe/London");
	records_wait(1, 100);
	CHECK_EQ(s_rec[0].c.minute_uptime_ms, (uint32_t)(s_rec[0].at - 55000));
	/* 10:10:00, 5 s before the wrap */
	records_wait(2, 5000 + 100);
	check_clock(&s_rec[1].c, T_1009 + 60, 0, 10, 10);
	/* 10:10:15, 5 s after it */
	osal_sleep_ms(15000);
	now = osal_time_ms();
	/* Wrapped: 10 s past 0 */
	CHECK_EQ(now, 10000);
	CHECK_EQ((now - s_rec[1].c.minute_uptime_ms) / 1000, 15);

	s_uptime_shift = 0;
	records_clear();
	zone_set("Europe/London");
	records_wait(1, 100);
}
