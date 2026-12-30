// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power diary: runs its tests, and what they share, see harness.h.
 */
#include "harness.h"
#include "osal/time.h"

#include <stdarg.h>
#include <stdlib.h>

int test_failures;
uint64_t up;
uint32_t boot_utc;
int zone_min;
struct osal_thread_use threads[64];
unsigned thread_count;
char answer[8192];

uint32_t __wrap_osal_time_ms(void);
uint32_t __wrap_osal_cpu_hz(void);
void __wrap_osal_thread_usage(void (*cb)(const struct osal_thread_use *use, void *user),
			      void *user);

uint32_t __wrap_osal_time_ms(void)
{
	return (uint32_t)up;
}

uint32_t __wrap_osal_cpu_hz(void)
{
	return 100000000;
}

void __wrap_osal_thread_usage(void (*cb)(const struct osal_thread_use *use, void *user), void *user)
{
	for (unsigned i = 0; i < thread_count; i++)
		cb(&threads[i], user);
}

void set_thread(unsigned i, const char *name, uint64_t cycles)
{
	threads[i] = (struct osal_thread_use){
		.thread = &threads[i],
		.name = name,
		.cycles = cycles,
		.idle = !strcmp(name, "idle"),
	};
	if (thread_count <= i)
		thread_count = i + 1;
}

void fresh(uint32_t utc, bool restored)
{
	memset(&usage, 0, sizeof(usage));
	up = 0;
	boot_utc = utc;
	zone_min = 0;
	thread_count = 0;
	usage_begin(1, 0);
	if (restored)
		usage_restored();
}

void pass(uint32_t ms)
{
	up += ms;
}

void tell_clock(void)
{
	usage_clock(boot_utc + (uint32_t)(up / 1000), zone_min, (uint32_t)(up - up % 1000));
}

void minutes(unsigned n)
{
	while (n--) {
		pass(60000);
		tell_clock();
	}
}

const char *ask(const char *format, ...)
{
	char line[40];
	va_list args;
	int n;

	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	n = usage_report(line, answer, sizeof(answer));
	if (n < 0)
		snprintf(answer, sizeof(answer), "error %d", n);
	else
		CHECK_EQ(n, strlen(answer));
	return answer;
}

unsigned rows(void)
{
	unsigned lines = 0;

	for (const char *p = answer; (p = strchr(p, '\n')); p++)
		lines++;
	return lines ? lines - 1 : 0;
}

/* The place of a comma separated field, counted from 0, and its length */
static const char *field(const char *line, unsigned n, size_t *len)
{
	while (n--) {
		line += strcspn(line, ",\n");
		if (*line != ',')
			return NULL;
		line++;
	}
	*len = strcspn(line, ",\n");
	return line;
}

const char *cell_text(unsigned row, const char *column)
{
	static char text[2][32];
	static unsigned turn;
	char *copy = text[turn++ % 2];
	const char *line = answer, *at;
	unsigned n = 0;
	size_t len;

	while ((at = field(answer, n, &len)) && (len != strlen(column) || strncmp(at, column, len)))
		n++;
	*copy = '\0';
	if (!at)
		return copy;
	for (row++; row; row--) {
		line = strchr(line, '\n');
		if (!line || !*++line)
			return copy;
	}
	at = field(line, n, &len);
	if (at)
		snprintf(copy, sizeof(text[0]), "%.*s", (int)len, at);
	return copy;
}

long long cell(unsigned row, const char *column)
{
	const char *text = cell_text(row, column);

	return *text ? strtoll(text, NULL, 10) : -1;
}

const char *value(const char *key)
{
	static char text[256];
	const char *at = strstr(answer, key);

	*text = '\0';
	if (at)
		snprintf(text, sizeof(text), "%.*s", (int)strcspn(at + strlen(key), " \n"),
			 at + strlen(key));
	return text;
}

int id_of(const char *kind, const char *name)
{
	ask("usage names");
	for (unsigned i = 0; i < rows(); i++) {
		if (!strcmp(cell_text(i, "kind"), kind) && !strcmp(cell_text(i, "name"), name))
			return cell(i, "id");
	}
	return -1;
}

int main(void)
{
	test_count();
	test_store();
	test_report();
	printf("%d failure(s)\n", test_failures);
	/* QEMU ends with the exit status */
	exit(test_failures != 0);
}
