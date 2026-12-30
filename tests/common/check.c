// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the checks print strings with, see check.h.
 */
#include "check.h"

const char *test_ascii(const char *s)
{
	static char buf[4][4 * 200 + 1];
	static unsigned int turn;
	char *out = buf[turn++ % 4], *o = out;

	for (size_t i = 0; s[i] && i < 200; i++) {
		unsigned char c = (unsigned char)s[i];

		if (c >= ' ' && c < 0x7F && c != '\\') {
			*o++ = (char)c;
		} else {
			snprintf(o, 5, "\\x%02X", c);
			o += 4;
		}
	}
	*o = '\0';
	return out;
}
