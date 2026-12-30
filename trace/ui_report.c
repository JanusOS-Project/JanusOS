// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The performance monitor's answers to "perf" (docs/architecture/performance.md), read while the
 * recorder goes on: each line is formatted from a copy.
 */
#ifdef CONFIG_JANUS_GUI_PROFILE
#include "trace/ui.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int summary(char *out, size_t size)
{
	struct ui_pace p;
	int n;

	ui_trace_pace(&p);
	n = snprintf(out, size,
		     "frames=%u gaps=%u median_us=%u p95_us=%u longest_us=%u scan_us=%u "
		     "skipped=%u answers=%u answer_median_us=%u answer_p95_us=%u "
		     "answer_longest_us=%u\n",
		     ui_trace_total(UI_PRESENT).count, p.gaps, p.median, p.p95, p.longest, p.scan,
		     p.skipped, p.answers, p.answer_median, p.answer_p95, p.answer_longest);
	return n >= 0 && (size_t)n < size ? n : -ENOSPC;
}

static int stages(char *out, size_t size)
{
	int used = snprintf(out, size, "stage,count,total_us,longest_us,value\n");

	if (used < 0 || (size_t)used >= size)
		return -ENOSPC;
	for (unsigned i = 0; i < UI_STAGES; i++) {
		struct ui_total t = ui_trace_total(i);
		int n;

		if (!t.count)
			continue;
		n = snprintf(out + used, size - used, "%s,%u,%llu,%u,%llu\n", ui_trace_name(i),
			     t.count, (unsigned long long)t.us, t.worst,
			     (unsigned long long)t.value);
		if (n < 0 || (size_t)n >= size - used)
			return -ENOSPC;
		used += n;
	}
	return used;
}

/* From sample at on, as many as fit: the reader asks for the last one's number plus one next */
static int samples(uint32_t at, char *out, size_t size)
{
	uint32_t end = ui_trace_next();
	int used = 0;

	out[0] = '\0';
	if ((int32_t)(end - at) < 0)
		return -ERANGE;
	for (; at != end; at++) {
		struct ui_sample s;
		int n;

		if (!ui_trace_read(at, &s))
			return used ? used : -ERANGE;
		n = snprintf(out + used, size - used, "%u,%u,%u,%s,%u\n", s.sequence, s.tick, s.us,
			     ui_trace_name(s.stage), s.value);
		if (n < 0 || (size_t)n >= size - used) {
			out[used] = '\0';
			return used ? used : -ENOSPC;
		}
		used += n;
	}
	return used;
}

int ui_trace_report(const char *line, char *out, size_t size)
{
	static const char prefix[] = "perf samples ";
	uint32_t at = 0;

	if (!line || !out || !size)
		return -EINVAL;
	out[0] = '\0';
	if (!strcmp(line, "perf"))
		return summary(out, size);
	if (!strcmp(line, "perf stages"))
		return stages(out, size);
	if (!strcmp(line, "perf reset")) {
		ui_trace_reset();
		return 0;
	}
	if (strncmp(line, prefix, sizeof(prefix) - 1) || !line[sizeof(prefix) - 1])
		return -EINVAL;
	for (const char *p = line + sizeof(prefix) - 1; *p; p++) {
		unsigned digit = *p - '0';

		if (digit > 9 || at > (UINT32_MAX - digit) / 10)
			return -EINVAL;
		at = at * 10 + digit;
	}
	return samples(at, out, size);
}
#endif
