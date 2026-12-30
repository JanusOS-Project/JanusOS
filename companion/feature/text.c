// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Text from a phone, text.h.
 */
#include "feature/text.h"

#include <stdint.h>
#include <string.h>

/*
 * The length of the UTF-8 character at s and the character, or 0 if what is there is none: longer
 * than need be, a surrogate, past U+10FFFF, or cut short, as by the NUL.
 */
static size_t decode(const uint8_t *s, uint32_t *c)
{
	static const uint32_t least[] = { 0, 0, 0x80, 0x800, 0x10000 };
	size_t n;

	if (s[0] < 0x80) {
		*c = s[0];
		return 1;
	}
	if (s[0] >= 0xc2 && s[0] <= 0xdf) {
		n = 2;
		*c = s[0] & 0x1f;
	} else if (s[0] >= 0xe0 && s[0] <= 0xef) {
		n = 3;
		*c = s[0] & 0x0f;
	} else if (s[0] >= 0xf0 && s[0] <= 0xf4) {
		n = 4;
		*c = s[0] & 0x07;
	} else {
		return 0;
	}
	for (size_t i = 1; i < n; i++) {
		if ((s[i] & 0xc0) != 0x80)
			return 0;
		*c = *c << 6 | (s[i] & 0x3f);
	}
	return *c < least[n] || *c > 0x10ffff || (*c >= 0xd800 && *c <= 0xdfff) ? 0 : n;
}

/* C0, U+007F and C1, which show as nothing or break a line */
static bool control(uint32_t c)
{
	return c < 0x20 || (c >= 0x7f && c <= 0x9f);
}

bool text_is_name(const char *s, size_t size)
{
	const uint8_t *p = (const uint8_t *)s;
	uint32_t c;
	size_t n;

	if (memchr(s, '\0', size) == NULL || *s == '\0')
		return false;
	for (; *p != '\0'; p += n) {
		n = decode(p, &c);
		if (n == 0 || control(c))
			return false;
	}
	return true;
}

void text_clean(char *out, size_t size, const char *s)
{
	const uint8_t *p = (const uint8_t *)s;
	size_t used = 0;

	while (*p != '\0') {
		uint32_t c = 0;
		size_t n = decode(p, &c);
		size_t take = n == 0 || control(c) ? 1 : n;

		if (used + take >= size)
			break;
		if (n == 0)
			out[used] = '?';
		else if (control(c))
			out[used] = ' ';
		else
			memcpy(out + used, p, n);
		used += take;
		p += n == 0 ? 1 : n;
	}
	out[used] = '\0';
}
