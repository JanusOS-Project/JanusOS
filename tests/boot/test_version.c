// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A program's version as its bytes carry it (boot/version.h): found in pieces of every size,
 * the first one only, and not in what only looks like one.
 */
#include "harness.h"

#include "boot/version.h"

#include <zephyr/sys/util.h>

#include <string.h>

/* name's version found in len bytes of p fed step at a time, "" for none */
static const char *found(const char *name, const char *p, size_t len, size_t step)
{
	static struct boot_version_scan s;

	boot_version_start(&s, name);
	for (size_t off = 0; off < len; off += step)
		boot_version_feed(&s, p + off, MIN(step, len - off));
	return boot_version(&s) ? boot_version(&s) : "";
}

#define FOUND_OF(name, text, want)                                                             \
	do {                                                                                   \
		/* The literal's own NUL left out: each one fed is in the text */              \
		static const char t_[] = text;                                                 \
		for (size_t step_ = 1; step_ < sizeof(t_); step_++) {                          \
			const char *got_ = found(name, t_, sizeof(t_) - 1, step_);             \
			if (strcmp(got_, want) != 0) {                                         \
				printf("  FAIL %s:%d: %s in steps of %zu: \"%s\"\n", __FILE__, \
				       __LINE__, #text, step_, got_);                          \
				failures++;                                                    \
				break;                                                         \
			}                                                                      \
		}                                                                              \
	} while (0)
#define FOUND(text, want) FOUND_OF("JanusOS", text, want)

static void found_or_not(void)
{
	FOUND("\x01\x02JanusOS 0.2-t37good\0rest", "JanusOS 0.2-t37good");
	/* The first: a later one is another's */
	FOUND("JanusOS 1.0\0JanusOS 2.0", "JanusOS 1.0");
	/* The format, a name in a sentence, one cut by a byte not text, then one */
	FOUND("JanusOS %s\0JanusOS starts\0JanusOS 3\x01\0JJanusOS 4.1\0", "JanusOS 4.1");
	/* No NUL after it, and none at all */
	FOUND("xx JanusOS 5", "");
	FOUND("Janus Boot Manager 0.2\0", "");
	/* JBM's, as long as its builds have it: a commit, and one not clean */
	FOUND_OF("Janus Boot Manager",
		 "Janus Boot Manager on it\0Janus Boot Manager 0.0.1-bfa9e97\0",
		 "Janus Boot Manager 0.0.1-bfa9e97");
	FOUND_OF("Janus Boot Manager",
		 "Janus Boot Manager %s\0Janus Boot Manager 0.0.1-t1-7eed299-dirty\0",
		 "Janus Boot Manager 0.0.1-t1-7eed299-dirty");
	/* A release's, and a variant's, at the longest too */
	FOUND("JanusOS 0.0.1\0", "JanusOS 0.0.1");
	FOUND("JanusOS 0.0.1+trace\0", "JanusOS 0.0.1+trace");
	FOUND("JanusOS 0.0.1-1a2b3c4-dirty+trace\0", "JanusOS 0.0.1-1a2b3c4-dirty+trace");
	FOUND_OF("Janus Boot Manager", "Janus Boot Manager 10.10.10-1a2b3c4-dirty+debug\0",
		 "Janus Boot Manager 10.10.10-1a2b3c4-dirty+debug");
	/* Longer than any: not one */
	FOUND("JanusOS 01234567890123456789012345678\0JanusOS 6\0", "JanusOS 6");
}

void test_version(void)
{
	run("version found", found_or_not);
}
