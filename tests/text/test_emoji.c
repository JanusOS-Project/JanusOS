// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Emoji segmentation, pure: each RGI sequence becomes exactly one private code point, a
 * sequence that is not RGI falls apart into its RGI components, and ignorable code points go.
 * Text without emoji or ignorable code points comes out byte for byte.
 */
#include "harness.h"

#include "text/unicode.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* The code points of s, at most max of them; returns how many there are */
static size_t decode(const char *s, uint32_t *cp, size_t max)
{
	size_t i = 0, n = 0;
	uint32_t c;

	while ((c = utf8_next(s, SIZE_MAX, &i)) != 0) {
		if (n < max)
			cp[n] = c;
		n++;
	}
	return n;
}

/* s normalized, in one of two buffers in turn, so that two results can be compared */
static const char *norm(const char *s)
{
	static char out[2][128];
	static unsigned turn;
	char *o = out[turn++ % 2];

	text_normalize(s, SIZE_MAX, o, sizeof(out[0]));
	return o;
}

/* s becomes exactly one private code point, index's */
static void one(const char *what, const char *s, int index)
{
	uint32_t cp[4];
	size_t n = decode(norm(s), cp, COUNT(cp));

	if (n != 1 || !emoji_is_private(cp[0]) ||
	    (index >= 0 && cp[0] != EMOJI_FIRST + (uint32_t)index)) {
		printf("  FAIL %s: %u code points, the first U+%04X, expected U+%04X\n", what,
		       (unsigned int)n, n ? (unsigned int)cp[0] : 0u,
		       (unsigned int)(EMOJI_FIRST + (uint32_t)index));
		test_failures++;
	}
}

static void check_sequences(void)
{
	const struct emoji_table *e = &emoji_table;

	CHECK_STR(e->version, "17.0");
	CHECK(e->count > e->zwj_first && e->zwj_first + e->zwj_count == e->count);
	/* ZWJ family: man, woman, girl */
	one("family", "\U0001F468\u200D\U0001F469\u200D\U0001F467", -1);
	/* Flag of China: regional indicators C and N */
	one("flag", "\U0001F1E8\U0001F1F3", e->flag_first + 2 * 26 + 13);
	/* Thumbs up, medium skin tone */
	one("skin tone", "\U0001F44D\U0001F3FD", -1);
	/* Keycap 1, with and without U+FE0F */
	one("keycap", "1\uFE0F\u20E3", e->keycap_first + 3);
	one("keycap without VS16", "1\u20E3", e->keycap_first + 3);
	/* Flag of England: black flag, tags g b e n g, cancel tag */
	one("tag sequence",
	    "\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F", e->tag_first);
	/* Plain emoji with U+FE0F: one text by default, one emoji by default */
	one("heart with VS16", "\u2764\uFE0F", -1);
	one("grinning face with VS16", "\U0001F600\uFE0F", -1);
	CHECK_STR(norm("\U0001F600\uFE0F"), norm("\U0001F600"));
	one("grinning face", "\U0001F600", -1);
	/* The same ZWJ sequence with and without the U+FE0F of its components */
	CHECK_STR(norm("\U0001F3F3\uFE0F\u200D\U0001F308"), norm("\U0001F3F3\u200D\U0001F308"));
	/* The longest match wins: kiss with two skin tones, then the shorter couple */
	one("kiss, tones",
	    "\U0001F469\U0001F3FB\u200D\u2764\uFE0F\u200D\U0001F48B\u200D\U0001F468\U0001F3FC", -1);
	one("couple with heart", "\U0001F469\u200D\u2764\uFE0F\u200D\U0001F468", -1);
	/* Distinct sequences, distinct code points */
	CHECK(strcmp(norm("\U0001F468\u200D\U0001F469\u200D\U0001F467"),
		     norm("\U0001F468\u200D\U0001F469\u200D\U0001F466")) != 0);
}

static void check_fallback(void)
{
	uint32_t cp[8];
	size_t n;

	/* Dog ZWJ cat is no RGI sequence: two emoji, the joiner gone */
	n = decode(norm("\U0001F436\u200D\U0001F431"), cp, COUNT(cp));
	CHECK_EQ(n, 2);
	CHECK(emoji_is_private(cp[0]) && emoji_is_private(cp[1]) && cp[0] != cp[1]);
	CHECK_STR(norm("\U0001F436\u200D\U0001F431"), norm("\U0001F436\U0001F431"));
	/* A family with a fourth member no RGI family has: the longest RGI prefix, then the rest */
	n = decode(norm("\U0001F468\u200D\U0001F469\u200D\U0001F467\u200D\U0001F431"), cp,
		   COUNT(cp));
	CHECK_EQ(n, 2);
	/* A tag sequence that is not RGI: the black flag, its tags gone */
	CHECK_STR(norm("\U0001F3F4\U000E0078\U000E0078\U000E007F"), norm("\U0001F3F4"));
	/* A pair of regional indicators that is no flag stays as it is, and pairs stay aligned */
	CHECK_STR(norm("\U0001F1E6\U0001F1E6"), "\U0001F1E6\U0001F1E6");
	n = decode(norm("\U0001F1E6\U0001F1E6\U0001F1E8\U0001F1F3"), cp, COUNT(cp));
	CHECK_EQ(n, 3);
	CHECK(!emoji_is_private(cp[0]) && !emoji_is_private(cp[1]) && emoji_is_private(cp[2]));
	/* A character that is text by default stays text without U+FE0F */
	CHECK_STR(norm("\u00A9 2026 \u2764"), "\u00A9 2026 \u2764");
	/* ... and a digit is no keycap without U+20E3 */
	CHECK_STR(norm("1\uFE0F"), "1");
}

static void check_ignorable(void)
{
	/* Stray ZWJ, VS16 and soft hyphen go */
	CHECK_STR(norm("a\u200Db\uFE0Fc\u00ADd"), "abcd");
	CHECK_STR(norm("\u200B\u2060\uFEFF\U000E0001x"), "x");
	CHECK(text_ignorable(0x200D) && text_ignorable(0xFE0F) && text_ignorable(0x00AD));
	CHECK(!text_ignorable(' ') && !text_ignorable(0x4E2D) && !text_ignorable(0x2014));
	/* Text without emoji or ignorable code points is the same bytes */
	CHECK_STR(norm("Settings 2026, caf\u00E9!"), "Settings 2026, caf\u00E9!");
	CHECK_STR(norm("\u8BBE\u7F6E\uFF08\u4E2D\u6587\uFF09\u2026\u2026\u2014\u2014"),
		  "\u8BBE\u7F6E\uFF08\u4E2D\u6587\uFF09\u2026\u2026\u2014\u2014");
	/* The icon font's private use area is left alone */
	CHECK_STR(norm("\uE8AC\uEA0B"), "\uE8AC\uEA0B");
	/* Invalid bytes are copied as they are */
	CHECK_STR(norm("a\xFF\xED\xA0\x80z"), "a\xFF\xED\xA0\x80z");
}

static void check_bounds(void)
{
	static const char cut[3] = { '\xF0', '\x9F', '\x98' };
	char out[8];

	/* A truncated emoji at the end of the input, not terminated: copied, not read past */
	CHECK_EQ(text_normalize(cut, sizeof(cut), out, sizeof(out)), 3);
	CHECK(!memcmp(out, cut, 3));
	/* Too little room: a whole code point or none */
	CHECK_EQ(text_normalize("ab\U0001F600", SIZE_MAX, out, 5), 2);
	CHECK_STR(out, "ab");
	CHECK_EQ(text_normalize("\u231A", SIZE_MAX, out, sizeof(out)), 4);
}

void test_emoji(void)
{
	check_sequences();
	check_fallback();
	check_ignorable();
	check_bounds();
}
