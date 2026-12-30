// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * UTF-8 decoding and line breaking for every wrapping label: the CJK subset of UAX #14 with
 * CSS line-break: normal, and a greedy layout that puts a line feed at each break so that LVGL
 * never has to wrap a line itself. Pure: widths come from the caller.
 */
#include "text/unicode.h"

#include <string.h>

uint32_t utf8_next(const char *s, size_t len, size_t *i)
{
	const unsigned char *p = (const unsigned char *)s;
	size_t at = *i, n;
	uint32_t cp, min;

	if (at >= len || p[at] == 0)
		return 0;
	cp = p[at];
	if (cp < 0x80) {
		*i = at + 1;
		return cp;
	}
	if (cp >= 0xC2 && cp <= 0xDF) {
		n = 1;
		cp &= 0x1F;
		min = 0x80;
	} else if (cp >= 0xE0 && cp <= 0xEF) {
		n = 2;
		cp &= 0x0F;
		min = 0x800;
	} else if (cp >= 0xF0 && cp <= 0xF4) {
		n = 3;
		cp &= 0x07;
		min = 0x10000;
	} else {
		*i = at + 1;
		return 0xFFFD;
	}
	for (size_t k = 1; k <= n; k++) {
		/* A 0 byte is no continuation byte, so this never reads past the terminator */
		if (at + k >= len || (p[at + k] & 0xC0) != 0x80) {
			*i = at + 1;
			return 0xFFFD;
		}
		cp = cp << 6 | (p[at + k] & 0x3F);
	}
	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
		*i = at + 1;
		return 0xFFFD;
	}
	*i = at + n + 1;
	return cp;
}

size_t utf8_put(uint32_t cp, char *out)
{
	unsigned char *o = (unsigned char *)out;

	if (cp < 0x80) {
		o[0] = (unsigned char)cp;
		return 1;
	}
	if (cp < 0x800) {
		o[0] = (unsigned char)(0xC0 | cp >> 6);
		o[1] = (unsigned char)(0x80 | (cp & 0x3F));
		return 2;
	}
	if (cp < 0x10000) {
		o[0] = (unsigned char)(0xE0 | cp >> 12);
		o[1] = (unsigned char)(0x80 | (cp >> 6 & 0x3F));
		o[2] = (unsigned char)(0x80 | (cp & 0x3F));
		return 3;
	}
	o[0] = (unsigned char)(0xF0 | cp >> 18);
	o[1] = (unsigned char)(0x80 | (cp >> 12 & 0x3F));
	o[2] = (unsigned char)(0x80 | (cp >> 6 & 0x3F));
	o[3] = (unsigned char)(0x80 | (cp & 0x3F));
	return 4;
}

/* ---------------------------------------------------------------- classes */

/*
 * Closing marks: U+3001 U+3002 U+FF0C U+FF0E U+FF1A U+FF1B U+FF01 U+FF1F U+FF09 U+300D U+300F
 * U+3011 U+3015 U+3009 U+300B U+201D U+2019, the ASCII forms the language packs write, and
 * U+2026, sorted
 */
static const uint32_t s_close[] = {
	'!',	')',	',',	'.',	':',	';',	'?',	']',	0x2019,
	0x201D, 0x2026, 0x3001, 0x3002, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011,
	0x3015, 0xFF01, 0xFF09, 0xFF0C, 0xFF0E, 0xFF1A, 0xFF1B, 0xFF1F,
};

/* Opening marks: U+FF08 U+300C U+300E U+3010 U+3014 U+3008 U+300A U+201C U+2018, sorted */
static const uint32_t s_open[] = {
	0x2018, 0x201C, 0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0x3014, 0xFF08,
};

static bool in_list(const uint32_t *list, size_t n, uint32_t cp)
{
	size_t lo = 0, hi = n;

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;

		if (list[mid] == cp)
			return true;
		if (list[mid] < cp)
			lo = mid + 1;
		else
			hi = mid;
	}
	return false;
}

struct range {
	uint32_t first, last;
};

/* Break before and after each: Han, Kana, Bopomofo, CJK symbols and forms, emoji */
static const struct range s_ideographic[] = {
	{ 0x2E80, 0x2FDF }, /* CJK radicals, Kangxi radicals */
	{ 0x2FF0, 0x303F }, /* description characters, CJK symbols and punctuation */
	{ 0x3040, 0x30FF }, /* Hiragana, Katakana, small Kana and U+30FC among them */
	{ 0x3100, 0x312F }, /* Bopomofo */
	{ 0x3190, 0x31FF }, /* Kanbun, Bopomofo extended, strokes, Katakana extensions */
	{ 0x3200, 0x33FF }, /* enclosed CJK letters, CJK compatibility */
	{ 0x3400, 0x4DBF }, /* Extension A */
	{ 0x4E00, 0x9FFF }, /* CJK unified ideographs */
	{ 0xF900, 0xFAFF }, /* compatibility ideographs */
	{ 0xFE10, 0xFE1F }, /* vertical forms */
	{ 0xFE30, 0xFE4F }, /* CJK compatibility forms */
	{ 0xFF01, 0xFF60 }, /* full-width forms */
	{ 0xFF61, 0xFF9F }, /* half-width CJK punctuation and Katakana */
	{ 0xFFE0, 0xFFE6 }, /* full-width signs */
	{ 0x1F000, 0x1FAFF }, /* emoji and pictographs */
	{ 0x20000, 0x3FFFD }, /* Extensions B to J, compatibility supplement */
	{ 0xF0000, 0xFFFFD }, /* emoji sequences, as the normalizer encodes them */
};

static const struct range s_hangul[] = {
	{ 0x1100, 0x11FF }, /* Jamo */
	{ 0x3130, 0x318F }, /* compatibility Jamo */
	{ 0xA960, 0xA97F }, /* Jamo extended A */
	{ 0xAC00, 0xD7FF }, /* syllables, Jamo extended B */
	{ 0xFFA0, 0xFFDC }, /* half-width forms */
};

static bool in_ranges(const struct range *r, size_t n, uint32_t cp)
{
	for (size_t k = 0; k < n; k++)
		if (cp >= r[k].first && cp <= r[k].last)
			return true;
	return false;
}

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

enum lb_class lb_class(uint32_t cp)
{
	if (cp == ' ')
		return LB_SP;
	if (cp == '\n' || cp == '\r')
		return LB_BK;
	if (in_list(s_close, LEN(s_close), cp))
		return LB_CL;
	if (in_list(s_open, LEN(s_open), cp))
		return LB_OP;
	if (cp == 0x2014)
		return LB_B2;
	if (in_ranges(s_hangul, LEN(s_hangul), cp))
		return LB_HANGUL;
	if (in_ranges(s_ideographic, LEN(s_ideographic), cp))
		return LB_ID;
	return LB_AL;
}

/* East Asian wide punctuation, which a line may break after (closing) or before (opening) */
static bool wide(uint32_t cp)
{
	return (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFE30 && cp <= 0xFE4F) ||
	       (cp >= 0xFF00 && cp <= 0xFF60);
}

bool lb_can_break(uint32_t before, uint32_t after)
{
	enum lb_class a = lb_class(before), b = lb_class(after);

	if (a == LB_BK || b == LB_BK || b == LB_SP || b == LB_CL || a == LB_OP)
		return false;
	/* "U+2014 U+2014" and "U+2026 U+2026" go together */
	if (before == after && (before == 0x2014 || before == 0x2026))
		return false;
	if (a == LB_SP || a == LB_ID || b == LB_ID || a == LB_B2 || b == LB_B2)
		return true;
	return (a == LB_CL && wide(before)) || (b == LB_OP && wide(after));
}

bool lb_needs_layout(uint32_t cp)
{
	enum lb_class c = lb_class(cp);

	return c == LB_ID || c == LB_HANGUL || ((c == LB_CL || c == LB_OP) && wide(cp));
}

/* ---------------------------------------------------------------- layout */

struct out {
	char *buf;
	size_t size, len;
};

/* Append bytes, cut at a whole code point when out is full */
static void put(struct out *o, const char *s, size_t n)
{
	size_t room = o->size - 1 - o->len;

	if (n > room) {
		n = room;
		/* Back off continuation bytes and the lead byte they belong to */
		while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
			n--;
	}
	memcpy(&o->buf[o->len], s, n);
	o->len += n;
	o->buf[o->len] = '\0';
}

/* One glyph's share of a line: its advance and the letter space after it */
static int32_t share(const struct lb_measure *m, uint32_t cp, uint32_t next)
{
	int32_t w = m->width(m->user, cp, next);

	return w > 0 ? w + m->letter_space : 0;
}

/*
 * Where the line from start, inside the paragraph ending at end, ends: the byte offset of its
 * end, before any spaces at the break. *resume gets where the next line starts, after them.
 * The paragraph's terminator, a line feed or the end of the text, is at end.
 */
static size_t fit(const char *text, size_t len, size_t start, size_t end,
		  const struct lb_measure *m, size_t *resume)
{
	uint32_t at_end = end < len && text[end] ? (unsigned char)text[end] : 0;
	size_t i = start, brk = 0, ni, nn;
	uint32_t prev = 0, c, next, tail;
	bool content = false;
	int32_t acc = 0;

	while (i < end) {
		ni = i;
		c = utf8_next(text, end, &ni);
		nn = ni;
		next = ni < end ? utf8_next(text, end, &nn) : at_end;
		if (content && lb_can_break(prev, c))
			brk = i;
		if (c != ' ') {
			/* As the last of the line, c is followed by a line feed */
			tail = ni < end ? '\n' : at_end;
			if (acc + share(m, c, tail) - m->letter_space > m->max_width) {
				if (brk)
					break;
				/*
				 * No opportunity fits: break before c, or after it if nothing but
				 * spaces is ahead of it on the line
				 */
				*resume = content ? i : ni;
				return *resume;
			}
			content = true;
		}
		acc += share(m, c, next);
		prev = c;
		i = ni;
	}
	if (i >= end) {
		*resume = end;
		return end;
	}
	*resume = brk;
	while (*resume < end && text[*resume] == ' ')
		(*resume)++;
	while (brk > start && text[brk - 1] == ' ')
		brk--;
	return brk;
}

size_t lb_layout(const char *text, size_t len, const struct lb_measure *m, char *out, size_t size)
{
	struct out o = { out, size, 0 };
	unsigned breaks = 0;
	size_t p = 0;

	if (size == 0)
		return 0;
	out[0] = '\0';
	while (p < len && text[p])
		p++;
	len = p;
	p = 0;
	while (p < len) {
		size_t pe = p, line = p;

		while (pe < len && text[pe] != '\n' && text[pe] != '\r')
			pe++;
		while (line < pe) {
			size_t resume, stop;

			if (breaks == LB_MAX_BREAKS) {
				put(&o, &text[line], len - line);
				return o.len;
			}
			stop = fit(text, len, line, pe, m, &resume);
			put(&o, &text[line], stop - line);
			if (resume >= pe)
				break;
			/* The rest and this line feed must fit, or the rest goes as it is */
			if (o.size - 1 - o.len < len - resume + 1) {
				put(&o, &text[resume], len - resume);
				return o.len;
			}
			put(&o, "\n", 1);
			breaks++;
			line = resume;
		}
		/* The paragraph's own line feed, if any */
		if (pe < len)
			put(&o, &text[pe], 1);
		p = pe + 1;
	}
	return o.len;
}
