// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Line breaking, pure: UTF-8 decoding, the classes and lb_layout() with every character one
 * unit wide, so a line of width n holds n characters. Each case is a text, a width and the
 * lines expected, with a line feed at each break.
 */
#include "harness.h"

#include "text/unicode.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Every glyph one unit wide; a line feed, as LVGL measures it, none */
static int32_t unit_width(void *user, uint32_t cp, uint32_t next)
{
	(void)user;
	(void)next;
	return cp == '\n' ? 0 : 1;
}

static const char *layout(const char *text, size_t len, int32_t width)
{
	static char out[256];
	struct lb_measure m = { unit_width, NULL, 0, width };

	lb_layout(text, len, &m, out, sizeof(out));
	return out;
}

struct lb_case {
	const char *text;
	int32_t width;
	const char *lines;
};

/* A closing mark that would start the second line goes down with the character before it */
#define CLOSE(m) { "一二三" m, 3, "一二\n三" m }
/* An opening mark that would end the first line goes down with the character after it */
#define OPEN(m) { "一二" m "三四", 3, "一二\n" m "三四" }

static const struct lb_case s_cases[] = {
	/* Each closing mark, full-width and ideographic */
	CLOSE("、"),
	CLOSE("。"),
	CLOSE("，"),
	CLOSE("．"),
	CLOSE("："),
	CLOSE("；"),
	CLOSE("！"),
	CLOSE("？"),
	CLOSE("）"),
	CLOSE("」"),
	CLOSE("』"),
	CLOSE("】"),
	CLOSE("〕"),
	CLOSE("〉"),
	CLOSE("》"),
	CLOSE("”"),
	CLOSE("’"),
	/* ... and in the ASCII forms the language packs write, and U+2026 */
	CLOSE(","),
	CLOSE("."),
	CLOSE("!"),
	CLOSE("?"),
	CLOSE(":"),
	CLOSE(";"),
	CLOSE(")"),
	CLOSE("]"),
	CLOSE("…"),
	/* Each opening mark */
	OPEN("（"),
	OPEN("「"),
	OPEN("『"),
	OPEN("【"),
	OPEN("〔"),
	OPEN("〈"),
	OPEN("《"),
	OPEN("“"),
	OPEN("‘"),
	/* U+2014 U+2014 and U+2026 U+2026 at the fit boundary are not split */
	{ "一二——三", 3, "一二\n——三" },
	{ "一二……", 3, "一\n二……" },
	/* A single U+2014 may end or start a line next to Han */
	{ "一二—三四", 3, "一二—\n三四" },
	/* Extension A and compatibility ideographs break like other Han, which LVGL misses */
	{ "㐀一㐁二", 2, "㐀一\n㐁二" },
	{ "一\xE4\xB6\xB5\xEF\xA4\x80二", 2, "一\xE4\xB6\xB5\n\xEF\xA4\x80二" },
	/* Small Kana and the prolonged sound mark may start a line */
	{ "あいうっ", 3, "あいう\nっ" },
	{ "カタカナー", 4, "カタカナ\nー" },
	{ "アイウァ", 3, "アイウ\nァ" },
	/* Hangul breaks at spaces only, and a word wider than the line anywhere */
	{ "가나 다라마바", 4, "가나\n다라마바" },
	{ "가나다", 5, "가나다" },
	{ "한국어텍스트", 3, "한국어\n텍스트" },
	/* Latin breaks at spaces; the spaces at a break go */
	{ "hello world foo", 11, "hello world\nfoo" },
	{ "hello  world", 7, "hello\nworld" },
	/* Mixed */
	{ "Settings 设置（中文）", 10, "Settings 设\n置（中文）" },
	{ "Settings 设置（中文）", 9, "Settings\n设置（中文）" },
	{ "Settings 设置（中文）", 4, "Sett\nings\n设置（中\n文）" },
	/* A long URL-like word is broken at the last character that fits */
	{ "看https://example.com/a", 8, "看\nhttps://\nexample.\ncom/a" },
	/* Line feeds stay; each paragraph is broken on its own */
	{ "一二三\n四五六七", 3, "一二三\n四五六\n七" },
	/* A character wider than the line stays alone on it */
	{ "一二", 0, "一\n二" },
	/* Leading spaces of a paragraph stay, without an empty line */
	{ "  一二三四", 4, "  一二\n三四" },
	{ "", 5, "" },
};

static void check_cases(void)
{
	for (size_t i = 0; i < COUNT(s_cases); i++) {
		const struct lb_case *c = &s_cases[i];
		const char *got = layout(c->text, SIZE_MAX, c->width);

		if (strcmp(got, c->lines) != 0) {
			printf("  FAIL break case %u: \"%s\" at %d: \"%s\", expected \"%s\"\n",
			       (unsigned int)i, test_ascii(c->text), (int)c->width, test_ascii(got),
			       test_ascii(c->lines));
			test_failures++;
		}
	}
	printf("  %u break cases\n", (unsigned int)COUNT(s_cases));
}

static void check_classes(void)
{
	CHECK_EQ(lb_class(' '), LB_SP);
	CHECK_EQ(lb_class('\n'), LB_BK);
	CHECK_EQ(lb_class('a'), LB_AL);
	CHECK_EQ(lb_class(0x4E2D), LB_ID);
	CHECK_EQ(lb_class(0x3400), LB_ID);
	CHECK_EQ(lb_class(0x4DBF), LB_ID);
	CHECK_EQ(lb_class(0xF900), LB_ID);
	CHECK_EQ(lb_class(0x3063), LB_ID);
	CHECK_EQ(lb_class(0x30FC), LB_ID);
	CHECK_EQ(lb_class(0xAC00), LB_HANGUL);
	CHECK_EQ(lb_class(0x3002), LB_CL);
	CHECK_EQ(lb_class(0x2026), LB_CL);
	CHECK_EQ(lb_class('.'), LB_CL);
	CHECK_EQ(lb_class(0xFF08), LB_OP);
	CHECK_EQ(lb_class(0x201C), LB_OP);
	CHECK_EQ(lb_class(0x2014), LB_B2);
	CHECK_EQ(lb_class(EMOJI_FIRST), LB_ID);
	/* The icon font's private use area is no ideograph */
	CHECK_EQ(lb_class(0xE8AC), LB_AL);
	/* Opportunities in both orders */
	CHECK(lb_can_break(0x4E00, 0x4E01));
	CHECK(lb_can_break(' ', 'a'));
	CHECK(!lb_can_break('a', ' '));
	CHECK(!lb_can_break('a', 'b'));
	CHECK(!lb_can_break(0x4E00, 0x3002));
	CHECK(lb_can_break(0x3002, 'a'));
	CHECK(!lb_can_break('.', 'a'));
	CHECK(!lb_can_break(0x2019, 't'));
	CHECK(!lb_can_break(0xFF08, 0x4E00));
	CHECK(lb_can_break('a', 0xFF08));
	CHECK(!lb_can_break('a', 0x201C));
	CHECK(!lb_can_break(0x2014, 0x2014));
	CHECK(lb_can_break(0x4E00, 0x2014));
	CHECK(!lb_can_break(0xAC00, 0xAC01));
	CHECK(!lb_needs_layout('a'));
	CHECK(!lb_needs_layout(0x2019));
	CHECK(!lb_needs_layout(0x2026));
	CHECK(lb_needs_layout(0x3002));
	CHECK(lb_needs_layout(0xAC00));
	CHECK(lb_needs_layout(EMOJI_FIRST));
}

/* Decoding stops at len, and a bad byte is U+FFFD and one byte long */
static void check_utf8(void)
{
	static const char bad[] = "\xED\xA0\x80" /* a lone surrogate, U+D800 */
				  "\xC0\xAF" /* an overlong '/' */
				  "\xF4\x90\x80\x80" /* above U+10FFFF */
				  "\x80" /* a stray continuation byte */
				  "\xE4\xB8"; /* a truncated U+4E2D */
	/* Not terminated: nothing may read past it */
	static const char cut[2] = { '\xE4', '\xB8' };
	char out[64];
	size_t i = 0, n = 0;

	while (utf8_next(bad, sizeof(bad) - 1, &i) == 0xFFFD)
		n++;
	CHECK_EQ(i, sizeof(bad) - 1);
	CHECK_EQ(n, sizeof(bad) - 1);
	i = 0;
	CHECK_EQ(utf8_next(cut, sizeof(cut), &i), 0xFFFD);
	CHECK_EQ(i, 1);
	CHECK_EQ(utf8_next(cut, sizeof(cut), &i), 0xFFFD);
	CHECK_EQ(utf8_next(cut, sizeof(cut), &i), 0);
	CHECK_EQ(i, 2);
	i = 0;
	CHECK_EQ(utf8_next("\xF0\x9F\x98\x80", 4, &i), 0x1F600);
	CHECK_EQ(i, 4);
	/* Bytes that do not decode are kept and laid out one unit each, without a crash */
	CHECK_STR(layout(bad, SIZE_MAX, 100), bad);
	CHECK_STR(layout(cut, sizeof(cut), 100), "\xE4\xB8");
	CHECK_STR(layout(cut, sizeof(cut), 1), "\xE4\n\xB8");
	CHECK_STR(layout("\xE4\xB8\xAD\xE4", SIZE_MAX, 1), "\xE4\xB8\xAD\n\xE4");
	/* A buffer too small cuts at a whole code point */
	{
		struct lb_measure m = { unit_width, NULL, 0, 100 };

		CHECK_EQ(lb_layout("ab中", SIZE_MAX, &m, out, 5), 2);
		CHECK_STR(out, "ab");
	}
}

/* Letter spacing counts between glyphs, not after the last of a line */
static void check_letter_space(void)
{
	struct lb_measure m = { unit_width, NULL, 1, 5 };
	char out[32];

	/* Three characters and a letter space after each but the last are 5: they fit */
	lb_layout("一二三四", SIZE_MAX, &m, out, sizeof(out));
	CHECK_STR(out, "一二三\n四");
}

/* At most LB_MAX_BREAKS breaks: the rest is copied as it is, for LVGL */
static void check_bound(void)
{
	static char text[3 * (LB_MAX_BREAKS + 10) + 1], out[sizeof(text) + LB_MAX_BREAKS];
	struct lb_measure m = { unit_width, NULL, 0, 1 };
	size_t n = 0;

	for (size_t i = 0; i < LB_MAX_BREAKS + 10; i++) {
		memcpy(&text[3 * i], "一", 3);
	}
	text[sizeof(text) - 1] = '\0';
	lb_layout(text, SIZE_MAX, &m, out, sizeof(out));
	for (const char *p = out; *p; p++)
		n += *p == '\n';
	CHECK_EQ(n, LB_MAX_BREAKS);
	CHECK_EQ(strlen(out), strlen(text) + LB_MAX_BREAKS);
}

void test_break(void)
{
	check_cases();
	check_classes();
	check_utf8();
	check_letter_space();
	check_bound();
}
