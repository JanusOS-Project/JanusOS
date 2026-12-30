// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A program's version as its bytes carry it, see boot/version.h.
 */
#include "boot/version.h"

#include <string.h>

void boot_version_start(struct boot_version_scan *s, const char *name)
{
	memset(s, 0, sizeof(*s));
	s->name = name;
	s->name_len = strlen(name);
	memcpy(s->text, name, s->name_len);
	s->text[s->name_len] = ' ';
}

/* The name's first byte, or a byte past "name ": the match starts over at c */
static void restart(struct boot_version_scan *s, char c)
{
	s->len = 0;
	s->at = c == s->name[0] ? 1 : 0;
}

void boot_version_feed(struct boot_version_scan *s, const void *buf, size_t len)
{
	const char *p = buf;

	for (size_t i = 0; i < len && !s->found; i++) {
		char c = p[i];

		if (s->at < s->name_len) {
			/* The name: none of its bytes is its first again, "JanusOS " as others */
			if (c == s->name[s->at])
				s->at++;
			else
				restart(s, c);
		} else if (s->at == s->name_len) {
			if (c == ' ')
				s->at++;
			else
				restart(s, c);
		} else if (s->len == 0 && (c < '0' || c > '9')) {
			/* "JanusOS %s" and the like: no version */
			restart(s, c);
		} else if (c == '\0') {
			s->text[s->name_len + 1 + s->len] = '\0';
			s->found = true;
		} else if (c < 0x20 || c > 0x7e || s->len == BOOT_VERSION_LEN) {
			restart(s, c);
		} else {
			s->text[s->name_len + 1 + s->len++] = c;
		}
	}
}

const char *boot_version(const struct boot_version_scan *s)
{
	return s->found ? s->text : NULL;
}
