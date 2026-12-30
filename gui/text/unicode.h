/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The pure parts of the text path, with no LVGL and no Zephyr: UTF-8 decoding, line breaking
 * and emoji segmentation. Labels use them through text.c on the gui thread; the tests call
 * them directly. Nothing here allocates or keeps state between calls.
 */
#ifndef GUI_TEXT_UNICODE_H
#define GUI_TEXT_UNICODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---------------------------------------------------------------- UTF-8 */

/*
 * The code point at s[*i]. Reads no byte at or past len and stops at a 0 byte. Advances *i by
 * the length of the sequence, or by 1 for a byte that starts no valid sequence (a stray
 * continuation byte, a truncated, overlong or surrogate sequence, or a value above U+10FFFF),
 * which decodes as U+FFFD. Returns 0 without advancing at the end of the text.
 */
uint32_t utf8_next(const char *s, size_t len, size_t *i);
/* Encode cp, at most U+10FFFF, into out, which holds 4 bytes; returns the length written */
size_t utf8_put(uint32_t cp, char *out);

/* ---------------------------------------------------------------- line breaking */

/*
 * The CJK subset of Unicode line breaking (UAX #14) with CSS line-break: normal, as
 * docs/architecture/text-fonts.md lists it.
 */
enum lb_class {
	/* Letters, digits and symbols: Latin and the rest break only at spaces */
	LB_AL,
	/* U+0020 */
	LB_SP,
	/* A line feed or carriage return: a hard break */
	LB_BK,
	/*
	 * Han (with Extension A and the compatibility ideographs), Kana (small Kana and U+30FC
	 * too), Bopomofo, CJK symbols, full-width forms and emoji: a break before and after each
	 */
	LB_ID,
	/* Hangul: breaks at spaces, as CSS word-break: keep-all */
	LB_HANGUL,
	/* Closing punctuation, full stops and commas: never start a line */
	LB_CL,
	/* Opening brackets and quotes: never end a line */
	LB_OP,
	/* U+2014: a break before and after, but never between two */
	LB_B2,
};

enum lb_class lb_class(uint32_t cp);
/*
 * Whether a line may end between before and after. Never before a space, a closing mark or a
 * hard break, never after an opening mark, never inside U+2014 U+2014 or U+2026 U+2026. After
 * a space, and before or after LB_ID or LB_B2, a line may end; so it may after a full-width
 * closing mark and before a full-width opening one. Nowhere else.
 */
bool lb_can_break(uint32_t before, uint32_t after);
/*
 * Whether text with cp needs Janus's line breaking: CJK, Hangul or an emoji. Text without any
 * such code point is left to LVGL, which then breaks it exactly as before.
 */
bool lb_needs_layout(uint32_t cp);

/* What a layout measures with */
struct lb_measure {
	/* The advance of cp followed by next, kerning included; 0 for a glyph not drawn */
	int32_t (*width)(void *user, uint32_t cp, uint32_t next);
	void *user;
	/* Added after each glyph wider than 0, except the last of a line */
	int32_t letter_space;
	/* The widest line allowed */
	int32_t max_width;
};

/* Soft line breaks lb_layout() inserts at most; the rest of a longer text is copied as it is */
#define LB_MAX_BREAKS 48

/*
 * Break the first len bytes of text (or up to its 0 byte) into lines no wider than
 * m->max_width, as LVGL measures a line: copy them to out with '\n' at each soft break. The
 * spaces at a soft break are dropped. Line feeds already there are kept. The break goes at the
 * last opportunity lb_can_break() allows that fits; a line with no opportunity that fits breaks
 * at the last character that fits, and a single character wider than the line stays alone on
 * it. After LB_MAX_BREAKS soft breaks, or when out has no room for another, the rest is copied
 * unchanged. out is always terminated, cut at a whole code point if it is too small; size
 * len + LB_MAX_BREAKS + 1 always holds the result. Returns the length written.
 */
size_t lb_layout(const char *text, size_t len, const struct lb_measure *m, char *out, size_t size);

/* ---------------------------------------------------------------- emoji */

/*
 * Each RGI emoji sequence of the recorded Unicode version (emoji_table.version) becomes one
 * code point in Supplementary Private Use Area-A, EMOJI_FIRST + its index. The indexes are the
 * generator's order (tools/gen_emoji_table.py), stable within a version:
 *
 *   basic emoji, in code point order; the 12 keycaps, '#', '*', '0' to '9'; 676 slots for
 *   pairs of regional indicators, 26 * first + second, of which the RGI flags are used; each
 *   modifier base with the five skin tones in order; the tag sequences; the ZWJ sequences in
 *   code point order, variation selectors left out.
 *
 * The private use area of the BMP, U+E000 to U+F8FF, is the icon font's and never produced.
 */
#define EMOJI_FIRST 0xF0000u

/* The generated table: gui/text/emoji_table.c, from tools/gen_emoji_table.py */
struct emoji_zwj_bucket {
	/* Offset of the first sequence in zwj[], its index among the ZWJ sequences, how many */
	uint16_t offset, index, count;
	/* The first unit of every sequence in the bucket, an index into zwj_units[] */
	uint8_t unit;
};

struct emoji_table {
	/* The Unicode emoji version the table was generated from */
	const char *version;
	/*
	 * Basic emoji as runs of code points: start << 15 | count << 1 | vs16, sorted by start.
	 * vs16 is set for characters that are text by default and an emoji only before U+FE0F.
	 * basic_index[] is each run's first index.
	 */
	const uint32_t *basic;
	const uint16_t *basic_index;
	uint16_t basic_runs, basic_count;
	/* RGI flags: bit 26 * first + second, first and second from U+1F1E6 */
	const uint8_t *flags;
	/* Modifier bases, sorted, as units (see emoji_unit()) */
	const uint16_t *modifier_bases;
	uint16_t modifier_base_count;
	/* Tag sequences: the tag letters between U+1F3F4 and U+E007F, sorted */
	const char (*tags)[8];
	uint16_t tag_count;
	/*
	 * ZWJ sequences, variation selectors left out: each is a byte with its number of units,
	 * then the units as indexes into zwj_units[]. Joiners are implied between components:
	 * before each unit that is no skin tone modifier, except the first. Sorted, and bucketed
	 * by first unit.
	 */
	const uint16_t *zwj_units;
	uint16_t zwj_unit_count;
	const uint8_t *zwj;
	const struct emoji_zwj_bucket *zwj_buckets;
	uint16_t zwj_bucket_count, zwj_count;
	/* The first index of each kind, and how many indexes there are */
	uint16_t keycap_first, flag_first, modifier_first, tag_first, zwj_first, count;
};

extern const struct emoji_table emoji_table;

/*
 * A unit of the table's 16 bit code point form: emoji and their components are in the BMP
 * below U+F000 or in plane 1, which keeps its low 16 bits (U+1F000 to U+1FFFF as F000 to FFFF).
 */
static inline uint32_t emoji_unit(uint16_t u)
{
	return u < 0xF000u ? u : 0x10000u + u;
}

/* Whether cp is the private code point of an emoji sequence */
static inline bool emoji_is_private(uint32_t cp)
{
	return cp >= EMOJI_FIRST && cp < EMOJI_FIRST + emoji_table.count;
}

/*
 * Whether cp is a default-ignorable code point (Unicode 17.0 DerivedCoreProperties,
 * Default_Ignorable_Code_Point), which the normalizer removes: U+00AD, U+034F, U+061C,
 * U+115F..1160, U+17B4..17B5, U+180B..180F, U+200B..200F, U+202A..202E, U+2060..206F, U+3164,
 * U+FE00..FE0F, U+FEFF, U+FFA0, U+FFF0..FFF8, U+1BCA0..1BCA3, U+1D173..1D17A and
 * U+E0000..E0FFF.
 */
bool text_ignorable(uint32_t cp);

/*
 * Normalize the first len bytes of in (or up to its 0 byte) into out: each RGI emoji sequence,
 * longest first, becomes its private code point; a sequence that is not RGI falls apart into
 * its components, each of which that is RGI on its own becomes its code point; then variation
 * selectors, joiners and the other default-ignorable code points are dropped. Everything else,
 * invalid bytes too, is copied byte for byte, so text without emoji or ignorable code points
 * comes out identical. out is always terminated, cut at a whole code point if too small.
 * Returns the length written. A BMP emoji grows by one byte; nothing else grows.
 */
size_t text_normalize(const char *in, size_t len, char *out, size_t size);

#endif /* GUI_TEXT_UNICODE_H */
