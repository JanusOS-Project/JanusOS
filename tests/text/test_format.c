// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Our text format: "key = value", [sections], comments, escapes, and the lines it rejects.
 */
#include "harness.h"

#include "text/text.h"

struct kv_seen {
	char out[512];
	int errors;
	int error_line;
};

static void kv_pair(void *user, const char *section, const char *key, const char *value, int line)
{
	struct kv_seen *s = user;
	size_t n = strlen(s->out);

	lv_snprintf(s->out + n, sizeof(s->out) - n, "[%s]%s=%s@%d;", section, key, value, line);
}

static void kv_error(void *user, int line, const char *text)
{
	struct kv_seen *s = user;

	LV_UNUSED(text);
	s->errors++;
	s->error_line = line;
}

void test_format(void)
{
	static const struct kv_handler h = { .pair = kv_pair, .error = kv_error };
	char text[] = "# comment\n"
		      "  a = 1  \n"
		      "b=two words\r\n"
		      "\n"
		      "[sec]\n"
		      "c = x\\ny\\\\z\\t\n"
		      "no equals sign\n"
		      "= no key\n"
		      "  # an indented comment\n"
		      "[broken\n"
		      "d = \n"
		      "e = a = b";
	struct kv_seen s = { 0 };
	size_t size = 0;
	char *file;

	/* Three malformed lines: no "=", nothing before it, an unclosed section */
	CHECK_EQ(kv_parse(text, &h, &s), 3);
	CHECK_EQ(s.errors, 3);
	CHECK_EQ(s.error_line, 10);
	/* Trimmed, \r too; escapes in values; a value may be empty, or have '=' in it */
	CHECK_STR(s.out, "[]a=1@2;[]b=two words@3;[sec]c=x\ny\\z\t@6;[sec]d=@11;[sec]e=a = b@12;");

	/* Nothing at all is no error */
	memset(&s, 0, sizeof(s));
	text[0] = '\0';
	CHECK_EQ(kv_parse(text, &h, &s), 0);
	CHECK_STR(s.out, "");

	/* A file, read whole through S: and terminated */
	file = text_read_file("S:test/bad.txt", &size);
	CHECK(file != NULL);
	if (file) {
		CHECK_EQ(strlen(file), size);
		CHECK(strncmp(file, "# SPDX", 6) == 0);
		lv_free(file);
	}
	CHECK(text_read_file("S:test/none.txt", NULL) == NULL);
}
