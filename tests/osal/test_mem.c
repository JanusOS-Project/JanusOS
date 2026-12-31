// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: blocks at an alignment, and the places they leave.
 */
#include "harness.h"

/* As the pictures of a screen are: what the GUI takes and gives back all day */
#define ALIGN	 32
#define PICTURE	 (410 * 494 * 2)
#define PICTURES 4

struct link {
	struct link *next;
};

/* All that is free, in ever smaller blocks */
static struct link *take_all(void)
{
	struct link *all = NULL, *l;

	for (size_t size = PICTURE / 2; size >= sizeof(*l); size /= 2) {
		while ((l = osal_malloc(size)) != NULL) {
			l->next = all;
			all = l;
		}
	}
	return all;
}

static void give_all(struct link *all)
{
	while (all) {
		struct link *next = all->next;

		osal_free(all);
		all = next;
	}
}

static void *picture(void)
{
	void *p = osal_malloc_aligned(ALIGN, PICTURE);

	CHECK(p != NULL && (uintptr_t)p % ALIGN == 0);
	return p;
}

/* The place that a picture leaves is good for the next one, with nothing else free: that of one and
 * those of two apart, which begin behind small blocks of so many bytes, or behind nothing */
static void places(size_t before)
{
	void *pictures[PICTURES], *small[PICTURES];
	struct link *rest;

	for (int i = 0; i < PICTURES; i++) {
		small[i] = osal_malloc(before);
		CHECK(before == 0 || small[i] != NULL);
		pictures[i] = picture();
	}
	rest = take_all();
	for (int i = 0; i < 2 * PICTURES; i++) {
		void **one = &pictures[i % PICTURES], **other = &pictures[(i + 2) % PICTURES];

		osal_free(*one);
		*one = picture();
		osal_free(*one);
		osal_free(*other);
		*one = picture();
		*other = picture();
	}
	give_all(rest);
	for (int i = 0; i < PICTURES; i++) {
		osal_free(pictures[i]);
		osal_free(small[i]);
	}
}

void test_aligned_memory(void)
{
	size_t used = osal_heap_used();

	for (size_t align = 1; align <= 4096; align *= 2) {
		void *p = osal_malloc_aligned(align, 100);

		CHECK(p != NULL && (uintptr_t)p % align == 0);
		osal_free(p);
	}
	CHECK(osal_malloc_aligned(ALIGN, SIZE_MAX) == NULL);
	CHECK(osal_malloc_aligned(ALIGN, SIZE_MAX - ALIGN) == NULL);
	CHECK_EQ(osal_heap_used(), used);

	for (size_t before = 0; before <= ALIGN; before += 8)
		places(before);
	CHECK_EQ(osal_heap_used(), used);
}
