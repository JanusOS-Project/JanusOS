// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The text normalizer: emoji sequences to one private code point each, by longest match
 * against the generated table (emoji_table.c), and default-ignorable code points removed.
 * Layout, width and line breaking then see one character per emoji. Pure.
 */
#include "text/unicode.h"

#define ZWJ	   0x200Du
#define VS15	   0xFE0Eu
#define VS16	   0xFE0Fu
#define KEYCAP	   0x20E3u
#define RI_FIRST   0x1F1E6u
#define RI_LAST	   0x1F1FFu
#define TONE_FIRST 0x1F3FBu
#define TONE_LAST  0x1F3FFu
#define BLACK_FLAG 0x1F3F4u
#define TAG_FIRST  0xE0020u
#define TAG_END	   0xE007Fu

struct range {
	uint32_t first, last;
};

static const struct range s_ignorable[] = {
	{ 0x00AD, 0x00AD },   { 0x034F, 0x034F }, { 0x061C, 0x061C },	{ 0x115F, 0x1160 },
	{ 0x17B4, 0x17B5 },   { 0x180B, 0x180F }, { 0x200B, 0x200F },	{ 0x202A, 0x202E },
	{ 0x2060, 0x206F },   { 0x3164, 0x3164 }, { 0xFE00, 0xFE0F },	{ 0xFEFF, 0xFEFF },
	{ 0xFFA0, 0xFFA0 },   { 0xFFF0, 0xFFF8 }, { 0x1BCA0, 0x1BCA3 }, { 0x1D173, 0x1D17A },
	{ 0xE0000, 0xE0FFF },
};

bool text_ignorable(uint32_t cp)
{
	if (cp < 0xAD)
		return false;
	for (size_t k = 0; k < sizeof(s_ignorable) / sizeof(s_ignorable[0]); k++)
		if (cp >= s_ignorable[k].first && cp <= s_ignorable[k].last)
			return true;
	return false;
}

/* The text being normalized */
struct src {
	const char *s;
	size_t len;
};

static uint32_t peek(const struct src *t, size_t at, size_t *after)
{
	*after = at;
	return utf8_next(t->s, t->len, after);
}

/* Past any variation selectors at at */
static size_t skip_vs(const struct src *t, size_t at)
{
	size_t after;
	uint32_t cp = peek(t, at, &after);

	while (cp == VS15 || cp == VS16) {
		at = after;
		cp = peek(t, at, &after);
	}
	return at;
}

/* The basic emoji index of cp, or -1; *vs16 whether it is one only before U+FE0F */
static int basic(uint32_t cp, bool *vs16)
{
	const struct emoji_table *e = &emoji_table;
	size_t lo = 0, hi = e->basic_runs;

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		uint32_t start = e->basic[mid] >> 15, count = e->basic[mid] >> 1 & 0x3FFF;

		if (cp < start) {
			hi = mid;
		} else if (cp >= start + count) {
			lo = mid + 1;
		} else {
			*vs16 = e->basic[mid] & 1;
			return e->basic_index[mid] + (int)(cp - start);
		}
	}
	return -1;
}

static int unit_index(const uint16_t *units, size_t n, uint32_t cp)
{
	size_t lo = 0, hi = n;

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		uint32_t u = emoji_unit(units[mid]);

		if (u == cp)
			return (int)mid;
		if (u < cp)
			lo = mid + 1;
		else
			hi = mid;
	}
	return -1;
}

/*
 * The longest ZWJ sequence whose first code point, first, ends at at: its index among all
 * emoji, with *end after it and its trailing variation selectors; -1 for none
 */
static int zwj(const struct src *t, uint32_t first, size_t at, size_t *end)
{
	const struct emoji_table *e = &emoji_table;
	const struct emoji_zwj_bucket *b = NULL;
	int u = unit_index(e->zwj_units, e->zwj_unit_count, first), best = -1;
	size_t best_end = 0, off;

	if (u < 0)
		return -1;
	for (size_t k = 0; k < e->zwj_bucket_count; k++)
		if (e->zwj_buckets[k].unit == u)
			b = &e->zwj_buckets[k];
	if (b == NULL)
		return -1;
	off = b->offset;
	for (unsigned k = 0; k < b->count; k++) {
		const uint8_t *seq = &e->zwj[off];
		size_t pos = at, after;
		bool ok = true;

		off += 1u + seq[0];
		/* The bucket matched the first unit */
		for (unsigned n = 1; ok && n < seq[0]; n++) {
			uint32_t want = emoji_unit(e->zwj_units[seq[1 + n]]);

			pos = skip_vs(t, pos);
			if (want < TONE_FIRST || want > TONE_LAST) {
				if (peek(t, pos, &after) != ZWJ) {
					ok = false;
					break;
				}
				pos = skip_vs(t, after);
			}
			ok = peek(t, pos, &after) == want;
			pos = after;
		}
		if (ok && seq[0] > 1 && pos > best_end) {
			best_end = pos;
			best = e->zwj_first + b->index + (int)k;
		}
	}
	if (best >= 0)
		*end = skip_vs(t, best_end);
	return best;
}

/* An RGI tag sequence starting with U+1F3F4 at at, or -1 */
static int tag(const struct src *t, size_t at, size_t *end)
{
	const struct emoji_table *e = &emoji_table;
	char letters[8];
	size_t n = 0, after;
	uint32_t cp = peek(t, at, &after);

	while (cp >= TAG_FIRST && cp < TAG_END && n < sizeof(letters) - 1) {
		letters[n++] = (char)(cp - 0xE0000u);
		at = after;
		cp = peek(t, at, &after);
	}
	if (cp != TAG_END || n == 0)
		return -1;
	letters[n] = '\0';
	for (unsigned k = 0; k < e->tag_count; k++) {
		const char *s = e->tags[k];
		size_t i = 0;

		while (i < n && s[i] == letters[i])
			i++;
		if (i == n && s[i] == '\0') {
			*end = after;
			return e->tag_first + (int)k;
		}
	}
	return -1;
}

static int keycap(uint32_t cp)
{
	if (cp == '#')
		return 0;
	if (cp == '*')
		return 1;
	return cp >= '0' && cp <= '9' ? (int)(cp - '0') + 2 : -1;
}

/*
 * The emoji at at, whose first code point c ends at next: its index and *end after it, or -1.
 * Longest first: a ZWJ sequence, a tag sequence, a flag, a keycap, a skin tone, a basic emoji.
 */
static int match(const struct src *t, uint32_t c, size_t next, size_t *end)
{
	const struct emoji_table *e = &emoji_table;
	size_t after, vs = skip_vs(t, next);
	uint32_t n = peek(t, vs, &after);
	bool vs16;
	int i;

	i = zwj(t, c, next, end);
	if (i >= 0)
		return i;
	if (c == BLACK_FLAG) {
		i = tag(t, next, end);
		if (i >= 0)
			return i;
	}
	if (c >= RI_FIRST && c <= RI_LAST && n >= RI_FIRST && n <= RI_LAST) {
		unsigned pair = (c - RI_FIRST) * 26 + (n - RI_FIRST);

		if (vs == next && e->flags[pair / 8] & 1u << pair % 8) {
			*end = skip_vs(t, after);
			return e->flag_first + (int)pair;
		}
		return -1;
	}
	if (keycap(c) >= 0 && n == KEYCAP) {
		*end = skip_vs(t, after);
		return e->keycap_first + keycap(c);
	}
	if (n >= TONE_FIRST && n <= TONE_LAST) {
		i = unit_index(e->modifier_bases, e->modifier_base_count, c);
		if (i >= 0) {
			*end = skip_vs(t, after);
			return e->modifier_first + i * 5 + (int)(n - TONE_FIRST);
		}
	}
	i = basic(c, &vs16);
	if (i < 0)
		return -1;
	/* A character that is text by default is an emoji only before U+FE0F */
	if (vs16 && peek(t, next, &after) != VS16)
		return -1;
	*end = vs;
	return i;
}

/* Whether n more bytes and the terminator fit */
static bool room(size_t o, size_t n, size_t size)
{
	return o + n < size;
}

size_t text_normalize(const char *in, size_t len, char *out, size_t size)
{
	struct src t = { in, len };
	size_t i = 0, o = 0;

	if (size == 0)
		return 0;
	while (i < len && in[i]) {
		size_t start = i, end;
		uint32_t c = utf8_next(in, len, &i);
		/* In ASCII only a keycap's digit, '#' or '*' starts an emoji */
		int index = c >= 0x80 || keycap(c) >= 0 ? match(&t, c, i, &end) : -1;

		/* Regional indicators pair up from the first: a pair that is no flag stays */
		if (index < 0 && c >= RI_FIRST && c <= RI_LAST) {
			size_t after;
			uint32_t n = peek(&t, i, &after);

			if (n >= RI_FIRST && n <= RI_LAST)
				i = after;
		}
		if (index >= 0) {
			char enc[4];
			size_t n = utf8_put(EMOJI_FIRST + (uint32_t)index, enc);

			if (!room(o, n, size))
				break;
			for (size_t k = 0; k < n; k++)
				out[o++] = enc[k];
			i = end;
		} else if (!text_ignorable(c)) {
			/* Copied as it was, invalid bytes too */
			if (!room(o, i - start, size))
				break;
			while (start < i)
				out[o++] = in[start++];
		}
	}
	out[o] = '\0';
	return o;
}
