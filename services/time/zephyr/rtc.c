// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time service's backend on Zephyr: the RTC API, on the device the devicetree's rtc alias
 * names. QEMU has Zephyr's rtc-emul there, the watch the SF32LB52's own RTC.
 */
/* For gmtime_r(), which the C library declares only to POSIX code */
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "time/time_rtc.h"
#include "osal/log.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/rtc.h>
#include <zephyr/sys/timeutil.h>

#include <errno.h>
#include <time.h>

LOG_MODULE_DECLARE(svc_time, CONFIG_JANUS_SVC_TIME_LOG_LEVEL);

static const struct device *const s_rtc = DEVICE_DT_GET(DT_ALIAS(rtc));

int time_rtc_read(int64_t *utc_s, uint32_t *ms)
{
	struct rtc_time t;
	int rc;

	if (!device_is_ready(s_rtc))
		return -1;
	rc = rtc_get_time(s_rtc, &t);
	/* What drivers say of a clock that was never set */
	if (rc == -ENODATA)
		return TIME_RTC_UNSET;
	if (rc == -EBUSY || rc == -EAGAIN)
		return TIME_RTC_BUSY;
	if (rc != 0)
		return -1;
	/* timeutil_timegm64() reads only the members struct rtc_time has too */
	*utc_s = timeutil_timegm64(rtc_time_to_tm(&t));
	*ms = (uint32_t)t.tm_nsec / 1000000;
	return 0;
}

/* Use a separate struct tm so gmtime_r() never writes beyond struct rtc_time. */
int time_rtc_write(int64_t utc_s)
{
	time_t s = (time_t)utc_s;
	struct tm tm;
	struct rtc_time t = { 0 };
	int rc;

	if (!device_is_ready(s_rtc) || gmtime_r(&s, &tm) == NULL)
		return -1;
	t.tm_sec = tm.tm_sec;
	t.tm_min = tm.tm_min;
	t.tm_hour = tm.tm_hour;
	t.tm_mday = tm.tm_mday;
	t.tm_mon = tm.tm_mon;
	t.tm_year = tm.tm_year;
	t.tm_wday = tm.tm_wday;
	t.tm_yday = tm.tm_yday;
	t.tm_isdst = -1;
	rc = rtc_set_time(s_rtc, &t);
	if (rc != 0) {
		LOG_ERR("cannot set the RTC (%d)", rc);
		return -1;
	}
	return 0;
}
