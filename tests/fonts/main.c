// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Font catalog tests: the catalog and resolver of gui/fonts/ on fixtures of their own, on the
 * system's catalog on /sys as the build makes it, and on the reader that gathers it from the
 * volumes for the resource worker. The library is pure, so this is a host test in all but name:
 * no LVGL, no screen, the heap through a counting allocator.
 */
#include "harness.h"

#include <zephyr/kernel.h>

#include <stdlib.h>

int test_failures;
int test_fail_at = -1;
static int s_live, s_calls;

static void *alloc(size_t size)
{
	void *p;

	if (s_calls++ == test_fail_at)
		return NULL;
	p = k_malloc(size);
	if (p)
		s_live++;
	return p;
}

static void release(void *p)
{
	if (p) {
		s_live--;
		k_free(p);
	}
}

const struct fonts_memory test_mem = { alloc, release };

void test_alloc_reset(void)
{
	s_live = 0;
	s_calls = 0;
	test_fail_at = -1;
}

int test_alloc_live(void)
{
	return s_live;
}

int test_alloc_calls(void)
{
	return s_calls;
}

void check_list(const char *file, int line, const struct fonts_result *r, unsigned int size,
		const char *const *paths)
{
	unsigned int n = 0;
	bool ok;

	while (paths[n])
		n++;
	ok = r->count == n;
	for (unsigned int i = 0; ok && i < n; i++)
		ok = r->faces[i].path && !strcmp(r->faces[i].path, paths[i]) &&
		     r->faces[i].size == size;
	if (ok)
		return;
	printf("  FAIL %s:%d: list of %u at %u px, wanted %u:\n", file, line, r->count,
	       r->count ? r->faces[0].size : 0, n);
	for (unsigned int i = 0; i < r->count; i++)
		printf("    got    %s %u\n", r->faces[i].path, r->faces[i].size);
	for (unsigned int i = 0; i < n; i++)
		printf("    wanted %s %u\n", paths[i], size);
	test_failures++;
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s - %s\n", test_failures == before ? "ok" : "not ok", name);
}

int main(void)
{
	run("font catalog and resolver", test_catalog);
	run("the system's font catalog", test_system);
	run("the font catalog's reader on the volumes", test_reader);
	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
	return 0;
}
