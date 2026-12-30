// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: line breaking and emoji on real fonts, through the font manager. Noto Sans SC and
 * Instrument Sans at 24 px: Chinese paragraphs break with punctuation kept off the wrong end
 * of a line, every line fits the label as LVGL measures it, Latin text reaches LVGL byte for
 * byte, and emoji draw as U+25A1 counted as placeholders. A page literal, a translation and a
 * bound value take the same path and reflow when the label's width changes.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/text.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "text/text.h"
#include "text/unicode.h"

#include "lvgl.h"
/* lv_text_get_width(), the width LVGL gives a line */
#include "src/misc/lv_text_private.h"

#include <zephyr/sys/util.h>

#include <string.h>

#define NOTO	   "S:fonts/test/NotoSansSC-w500-gb2312.ttf"
#define INSTRUMENT "S:fonts/test/InstrumentSans-w400.ttf"
/* The icon font, which has no U+25A1 */
#define ICONS "S:fonts/test/MaterialSymbolsRounded-janus.ttf"
#define PAGE  "S:test/xml/wrap.xml"

/* The paragraph of the page, the translation and the bound value */
#define PARAGRAPH "今天的天气非常好。我们去公园散步吧！"

static const lv_font_t *s_noto, *s_mixed;
static struct font_face *s_face_noto, *s_face_instrument;
/* The advance of a Han character in Noto Sans SC at 24 px */
static int32_t s_han;

static const lv_font_t *view_of(struct font_face *const *faces, unsigned n)
{
	return font_view_get(faces, n);
}

/* Turn the gui until the view can draw text as the normalizer makes it */
static bool ready(const lv_font_t *font, const char *text)
{
	char norm[256];

	text_normalize(text, SIZE_MAX, norm, sizeof(norm));
	for (unsigned i = 0; i < 1000; i++) {
		if (loader_text_ready(font, norm))
			return true;
		gui_step();
		osal_sleep_ms(2);
	}
	printf("  glyphs of \"%s\" not ready\n", test_ascii(text));
	return false;
}

/* A wrapping label of the given width, laid out, showing text through gui_text_set() */
static lv_obj_t *wrapped(const lv_font_t *font, int32_t width, const char *text)
{
	lv_obj_t *l = lv_label_create(lv_screen_active());

	lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
	lv_obj_set_width(l, width);
	lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
	lv_obj_update_layout(l);
	CHECK(ready(font, text));
	CHECK_EQ(gui_text_set(l, text), 0);
	lv_obj_update_layout(l);
	return l;
}

/* The code point at the start of s and the last one before end */
static uint32_t first_cp(const char *s, size_t n)
{
	size_t i = 0;

	return utf8_next(s, n, &i);
}

static uint32_t last_cp(const char *s, size_t n)
{
	size_t i = 0;
	uint32_t cp = 0;

	while (i < n)
		cp = utf8_next(s, n, &i);
	return cp;
}

/*
 * Each line of the label fits its content width as LVGL measures it, starts with no closing
 * mark and ends with no opening one, and LVGL wrapped none itself: the label is exactly as
 * high as its lines. Returns the number of lines.
 */
static unsigned check_lines(lv_obj_t *l)
{
	const lv_font_t *font = lv_obj_get_style_text_font(l, LV_PART_MAIN);
	int32_t width = lv_obj_get_content_width(l);
	const char *text = lv_label_get_text(l);
	lv_text_attributes_t attr;
	unsigned lines = 0;

	lv_text_attributes_init(&attr);
	attr.letter_space = lv_obj_get_style_text_letter_space(l, LV_PART_MAIN);
	for (const char *p = text;; lines++) {
		const char *nl = strchr(p, '\n');
		size_t n = nl ? (size_t)(nl - p) : strlen(p);
		int32_t w = lv_text_get_width(p, n, font, &attr);

		if (w > width) {
			printf("  FAIL line %u of \"%s\": %d px, wider than %d\n", lines,
			       test_ascii(text), (int)w, (int)width);
			test_failures++;
		}
		if (n && lines && lb_class(first_cp(p, n)) == LB_CL) {
			printf("  FAIL line %u of \"%s\" starts with a closing mark\n", lines,
			       test_ascii(text));
			test_failures++;
		}
		if (n && nl && lb_class(last_cp(p, n)) == LB_OP) {
			printf("  FAIL line %u of \"%s\" ends with an opening mark\n", lines,
			       test_ascii(text));
			test_failures++;
		}
		if (!nl) {
			lines++;
			break;
		}
		p = nl + 1;
	}
	CHECK_EQ(lv_obj_get_content_height(l),
		 (int32_t)lines * font->line_height +
			 ((int32_t)lines - 1) * lv_obj_get_style_text_line_space(l, LV_PART_MAIN));
	return lines;
}

/* ---------------------------------------------------------------- Chinese paragraphs */

struct para {
	const char *text;
	/* Han characters a line holds */
	int per_line;
	const char *lines;
};

static const struct para s_paras[] = {
	/* A full stop that would start the second line takes the character before it along */
	{ PARAGRAPH, 8, "今天的天气非常\n好。我们去公园散\n步吧！" },
	{ PARAGRAPH, 5, "今天的天气\n非常好。我\n们去公园散\n步吧！" },
	/* An opening bracket that would end the first line goes down */
	{ "这是一个测试用「示例」结束。", 8, "这是一个测试用\n「示例」结束。" },
	/* A full-width comma at the boundary */
	{ "我们今天去了很多，然后回家了。", 8, "我们今天去了很\n多，然后回家了。" },
	/* An ellipsis pair at the boundary */
	{ "第一行内容很长啊……然后", 8, "第一行内容很长\n啊……然后" },
	/*
	 * Latin in Chinese breaks at its space. The GB2312 subset has no Hangul, U+2014 or U+201C:
	 * tests/text covers those with widths of its own.
	 */
	{ "设置Settings 关于About中文", 8, NULL },
};

static void check_paragraphs(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_paras); i++) {
		const struct para *p = &s_paras[i];
		const lv_font_t *font = p->lines ? s_noto : s_mixed;
		lv_obj_t *l = wrapped(font, p->per_line * s_han + s_han / 2, p->text);

		if (p->lines && strcmp(lv_label_get_text(l), p->lines) != 0) {
			printf("  FAIL paragraph %u at %d: \"%s\", expected \"%s\"\n",
			       (unsigned int)i, p->per_line, test_ascii(lv_label_get_text(l)),
			       test_ascii(p->lines));
			test_failures++;
		}
		CHECK(check_lines(l) > 1);
		lv_obj_delete(l);
	}
}

/* Latin text, which LVGL breaks, reaches the label byte for byte at every length */
static void check_latin(void)
{
	static const char *const texts[] = {
		"The quick brown fox jumps over the lazy dog. Settings, about.",
		"Don\u2019t split \u201Cquotes\u201D\u2026 or em\u2014dashes, please",
		"https://example.com/a/very/long/path/without/any/spaces",
	};
	char text[48];
	lv_obj_t *l;

	for (size_t i = 0; i < ARRAY_SIZE(texts); i++) {
		l = wrapped(s_mixed, 5 * s_han, texts[i]);
		CHECK_STR(lv_label_get_text(l), texts[i]);
		/* LVGL wrapped it, so the text did need breaking */
		CHECK(lv_obj_get_content_height(l) > 2 * s_mixed->line_height);
		lv_obj_delete(l);
	}
	/* A long word ending in a full stop: LVGL's own lines, even with the stop first */
	l = wrapped(&lv_font_montserrat_16, 60, "a");
	for (size_t n = 1; n + 2 < sizeof(text); n++) {
		memset(text, 'a', n);
		text[n] = '.';
		text[n + 1] = '\0';
		CHECK_EQ(gui_text_set(l, text), 0);
		CHECK_STR(lv_label_get_text(l), text);
	}
	lv_obj_delete(l);
}

/* ---------------------------------------------------------------- emoji */

/* Snapshots of two labels, byte for byte, and inked */
static bool same_pixels(lv_obj_t *a, lv_obj_t *b)
{
	lv_draw_buf_t *x, *y;
	bool same, inked = false;

	lv_obj_update_layout(a);
	lv_obj_update_layout(b);
	x = lv_snapshot_take(a, LV_COLOR_FORMAT_ARGB8888);
	y = lv_snapshot_take(b, LV_COLOR_FORMAT_ARGB8888);
	same = x && y && x->header.w == y->header.w && x->header.h == y->header.h &&
	       !memcmp(x->data, y->data, x->header.stride * x->header.h);
	for (uint32_t i = 3; x && i < x->header.stride * x->header.h; i += 4)
		inked |= x->data[i] != 0;
	printf("  pixels: %dx%d and %dx%d, %s, %s\n", x ? (int)x->header.w : -1,
	       x ? (int)x->header.h : -1, y ? (int)y->header.w : -1, y ? (int)y->header.h : -1,
	       same ? "same" : "DIFFERENT", inked ? "inked" : "BLANK");
	if (x)
		lv_draw_buf_destroy(x);
	if (y)
		lv_draw_buf_destroy(y);
	return same && inked;
}

static void check_emoji(void)
{
	struct gui_font_stats before, after;
	lv_font_glyph_dsc_t g, box;
	struct font_face *icons;
	const lv_font_t *bare;
	char norm[64];
	lv_obj_t *a, *b;

	/* Two emoji, each a sequence: two placeholders, nothing missing */
	gui_font_stats(&before);
	a = wrapped(s_mixed, 10 * s_han,
		    "A\U0001F468\u200D\U0001F469\u200D\U0001F467B\U0001F44D\U0001F3FD");
	lv_obj_invalidate(a);
	lv_refr_now(NULL);
	gui_font_stats(&after);
	printf("  placeholders %u -> %u, missing %u -> %u\n", (unsigned int)before.placeholders,
	       (unsigned int)after.placeholders, (unsigned int)before.missing,
	       (unsigned int)after.missing);
	CHECK_EQ(after.placeholders, before.placeholders + 2);
	CHECK_EQ(after.missing, before.missing);
	text_normalize("A\U0001F468\u200D\U0001F469\u200D\U0001F467B\U0001F44D\U0001F3FD", SIZE_MAX,
		       norm, sizeof(norm));
	CHECK_STR(lv_label_get_text(a), norm);
	lv_obj_delete(a);

	/* The placeholder is U+25A1 of the first face that has it, pixel for pixel */
	memset(&g, 0, sizeof(g));
	memset(&box, 0, sizeof(box));
	CHECK(lv_font_get_glyph_dsc(s_mixed, &g, EMOJI_FIRST + emoji_table.flag_first, 0));
	CHECK(lv_font_get_glyph_dsc(s_mixed, &box, 0x25A1, 0));
	CHECK_EQ(g.gid.index, box.gid.index);
	CHECK_EQ(g.adv_w, box.adv_w);
	CHECK(ready(s_mixed, "\u25A1\U0001F600"));
	a = lv_label_create(lv_screen_active());
	lv_obj_set_style_text_font(a, s_mixed, LV_PART_MAIN);
	CHECK_EQ(gui_text_set(a, "\U0001F600"), 0);
	b = lv_label_create(lv_screen_active());
	lv_obj_set_style_text_font(b, s_mixed, LV_PART_MAIN);
	lv_label_set_text(b, "\u25A1");
	CHECK(same_pixels(a, b));
	lv_obj_delete(a);
	lv_obj_delete(b);

	/* A view without U+25A1 counts the emoji as missing, not as a placeholder */
	icons = font_face_get(ICONS, 24);
	bare = icons ? view_of(&icons, 1) : NULL;
	font_face_put(icons);
	CHECK(bare != NULL);
	if (!bare)
		return;
	CHECK(ready(bare, "\u25A1\U0001F600"));
	CHECK(!lv_font_get_glyph_dsc(bare, &g, 0x25A1, 0));
	gui_font_stats(&before);
	CHECK(!lv_font_get_glyph_dsc(bare, &g, EMOJI_FIRST + 1, 0));
	gui_font_stats(&after);
	CHECK_EQ(after.placeholders, before.placeholders);
	CHECK_EQ(after.missing, before.missing + 1);
	font_view_put(bare);
}

/* ---------------------------------------------------------------- one path */

static char s_value_buf[2][128];

/*
 * A page literal, a translation and a bound value with the same paragraph and font show the
 * same lines, and reflow when their width changes
 */
static void check_one_path(void)
{
	static const char *const names[] = { "literal", "translated", "bound", "template" };
	static const char *const at8 = "今天的天气非常\n好。我们去公园散\n步吧！";
	static const char *const at5 = "今天的天气\n非常好。我\n们去公园散\n步吧！";
	lv_subject_t *value = lv_subject_create(LV_SUBJECT_TYPE_STRING);
	lv_obj_t *page = NULL, *l[ARRAY_SIZE(names)];
	bool shown = false;

	CHECK(value != NULL);
	if (!value)
		return;
	lv_subject_set_string_buffer_static(value, s_value_buf[0], s_value_buf[1],
					    sizeof(s_value_buf[0]));
	lv_subject_set_string(value, "");
	CHECK_EQ(loader_subject(NULL, "t.wrap_value", value), 0);
	text_set_language("en");
	text_set_face_dir("S:test/face/");
	CHECK_EQ(test_component("t_wrap", PAGE), 0);
	page = loader_create(lv_screen_active(), "t_wrap");
	CHECK(page != NULL);
	if (!page)
		goto out;
	lv_subject_set_string(value, PARAGRAPH);
	for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
		l[i] = lv_obj_find_by_name(page, names[i]);
		CHECK(l[i] != NULL);
		if (!l[i])
			goto out;
		lv_obj_set_width(l[i], 8 * s_han + s_han / 2);
	}
	/* A text whose glyphs are not staged yet shows when they are */
	for (unsigned k = 0; k < 1000 && !shown; k++) {
		lv_obj_update_layout(page);
		gui_step();
		shown = true;
		for (size_t i = 0; i < ARRAY_SIZE(names); i++)
			shown &= !strcmp(lv_label_get_text(l[i]), at8);
		if (!shown)
			osal_sleep_ms(2);
	}
	for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
		CHECK_STR(lv_label_get_text(l[i]), at8);
		check_lines(l[i]);
	}
	for (size_t i = 0; i < ARRAY_SIZE(names); i++)
		lv_obj_set_width(l[i], 5 * s_han + s_han / 2);
	lv_obj_update_layout(page);
	for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
		CHECK_STR(lv_label_get_text(l[i]), at5);
		check_lines(l[i]);
	}
out:
	if (page)
		lv_obj_delete(page);
	loader_component_drop("t_wrap");
	text_set_face_dir(NULL);
}

/* ---------------------------------------------------------------- what a binding costs */

/* LVGL heap bytes a label takes with lv_label_set_text() and with gui_text_set() */
static void check_cost(void)
{
	enum {
		N = 16
	};
	lv_obj_t *l[N];
	lv_mem_monitor_t m0, m1, m2;
	size_t direct, bound;

	lv_mem_monitor(&m0);
	for (int i = 0; i < N; i++) {
		l[i] = lv_label_create(lv_screen_active());
		lv_label_set_text(l[i], "Cancel");
	}
	lv_mem_monitor(&m1);
	for (int i = 0; i < N; i++)
		CHECK_EQ(gui_text_set(l[i], "Cancel"), 0);
	lv_mem_monitor(&m2);
	direct = (m0.free_size - m1.free_size) / N;
	bound = (m1.free_size - m2.free_size) / N;
	printf("binding: a label takes %u bytes of LVGL's heap, its binding %u more\n",
	       (unsigned int)direct, (unsigned int)bound);
	for (int i = 0; i < N; i++)
		lv_obj_delete(l[i]);
}

void test_wrap(void)
{
	struct font_face *both[2];
	lv_font_glyph_dsc_t g;

	s_face_noto = font_face_get(NOTO, 24);
	s_face_instrument = font_face_get(INSTRUMENT, 24);
	CHECK(s_face_noto && s_face_instrument);
	if (!s_face_noto || !s_face_instrument)
		goto out;
	both[0] = s_face_instrument;
	both[1] = s_face_noto;
	s_noto = view_of(&s_face_noto, 1);
	s_mixed = view_of(both, 2);
	CHECK(s_noto && s_mixed);
	if (!s_noto || !s_mixed)
		goto out;
	CHECK(ready(s_noto, "\u4E00\u3002\uFF08\u2026\u25A1"));
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(s_noto, &g, 0x4E00, 0));
	s_han = g.adv_w;
	printf("wrap: Han %d px", (int)s_han);
	for (size_t i = 0; i < 6; i++) {
		static const uint32_t cps[] = { 0x3002, 0xFF08, 0x2014, 0x2026, 0x201C, 0x25A1 };
		bool found = lv_font_get_glyph_dsc(s_noto, &g, cps[i], 0);

		printf(", U+%04X %d px%s", (unsigned int)cps[i], (int)g.adv_w,
		       found ? "" : " (missing)");
	}
	printf("\n");
	CHECK(s_han > 0);
	check_paragraphs();
	check_latin();
	check_emoji();
	check_one_path();
	check_cost();
out:
	font_view_put(s_noto);
	font_view_put(s_mixed);
	font_face_put(s_face_noto);
	font_face_put(s_face_instrument);
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
