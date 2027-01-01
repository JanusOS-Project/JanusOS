// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: pages of version 2, built by the GUI from the lists the resource worker resolved.
 * Each list is one view, by id for a <Font> and by name for a text style: the envelope of its
 * faces, in their order. textStyle gives an element its font and the style's spacing, and the
 * element's own letterSpacing or lineSpacing wins over the style's whatever the order of the
 * attributes. A page's root that names neither a text style nor a font takes the default style
 * body as a style of its own, which a Style the root names wins over and which the root of a
 * Use's component does not get. A plan prepares one thing a turn: a face, a view or a named
 * Style. The text of both scripts draws from the outlines the worker had staged at READY, a
 * file that is no TrueType font fails its page cleanly, and everything a page took is given
 * back, a builder cancelled half way included.
 */
#include "harness.h"

#include "gui/gui.h"
#include "loader/fonts.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "resources/path.h"
#include "src/stdlib/builtin/lv_tlsf.h"
#include "text/text.h"
#include "zephyr/preload.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#include <stdio.h>
#include <string.h>

/* As much of LVGL's memory out as before, but for the remainder of a block, too small to split off,
 * which differs with its neighbours. The number of blocks is compared exactly */
static bool same_size(const lv_mem_monitor_t *after, const lv_mem_monitor_t *before)
{
	int32_t split = (int32_t)(lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead());

	return LV_ABS((int32_t)before->free_size - (int32_t)after->free_size) < split;
}

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

#define INST(f)	     "S:fonts/instrument-sans/InstrumentSans-" f ".ttf"
#define NOTO(w)	     "S:fonts/noto-sans-sc/NotoSansSC-w" w "-gb2312.ttf"
#define FONTS	     "S:test/xml/v2_fonts.xml"
#define KINDS	     "S:test/xml/v2_kinds.xml"
#define DEFAULT	     "S:test/xml/v2_default.xml"
#define TEXT	     "S:test/xml/v2_text.xml"
#define FONT_ATTR    "S:test/xml/v2_font_attr.xml"
#define SPACING	     "S:test/xml/v2_spacing.xml"
#define BAD_FILE     "S:test/xml/v2_bad_file.xml"
#define ROOT_STYLE   "S:test/xml/v2_default_style.xml"
#define ROOT_FONT    "S:test/xml/v2_default_font.xml"
#define ROOT_BUILTIN "S:test/xml/v2_root_font.xml"
#define USE_PARENT   "S:test/xml/v2_use_parent.xml"
#define USE_CHILD    "S:test/xml/v2_use_child.xml"

/* The type scale of /user for the spacing rules: body a line height above what its fonts need
 * and a letter spacing, title a line height below what its fonts need, caption no spacing */
#define USER_STYLES                 \
	"title.weight = 600\n"      \
	"title.size = 30\n"         \
	"title.lineHeight = 30\n"   \
	"title.letterSpacing = 1\n" \
	"body.weight = 400\n"       \
	"body.size = 24\n"          \
	"body.lineHeight = 44\n"    \
	"body.letterSpacing = 2\n"  \
	"caption.weight = 400\n"    \
	"caption.size = 16\n"

/* A family of /user with one file for Latin text, which is no font */
#define BROKEN_FAMILY                \
	"family = Broken\n"          \
	"file.0 = broken.ttf\n"      \
	"file.0.weight = 400\n"      \
	"file.0.tnum = false\n"      \
	"file.0.scripts = Latn\n"    \
	"file.0.unitsPerEm = 1000\n" \
	"file.0.ascent = 970\n"      \
	"file.0.descent = -250\n"    \
	"file.0.lineGap = 0\n"

/* ------------------------------------------------------------------- helpers */

/* The font an element draws with: its own, or what it inherits */
static const lv_font_t *font_of(lv_obj_t *page, const char *name)
{
	return lv_obj_get_style_text_font(lv_obj_find_by_name(page, name), LV_PART_MAIN);
}

static int32_t letter_space(lv_obj_t *page, const char *name)
{
	return lv_obj_get_style_text_letter_space(lv_obj_find_by_name(page, name), LV_PART_MAIN);
}

static int32_t line_space(lv_obj_t *page, const char *name)
{
	return lv_obj_get_style_text_line_space(lv_obj_find_by_name(page, name), LV_PART_MAIN);
}

/* Whether an object has the property as one of its own, set by the page rather than coming
 * from a style or inherited */
static bool own(lv_obj_t *obj, lv_style_prop_t prop)
{
	lv_style_value_t value;

	return lv_obj_get_local_style_prop(obj, prop, &value, 0) == LV_STYLE_RES_FOUND;
}

/* Turn the gui until the worker has nothing pending: what a release asks of it still */
static void idle(void)
{
	struct gui_preload_stats st;

	for (unsigned i = 0; i < 1000; i++) {
		gui_step();
		gui_preload_stats(&st);
		if (!st.pending)
			return;
		osal_sleep_ms(2);
	}
	CHECK_EQ(st.pending, 0);
}

/* Build a page from its registered plan; NULL on failure, as the GUI sees it */
static lv_obj_t *build(lv_obj_t *scr, const char *name)
{
	return loader_create(scr, name);
}

/* Delete a page and drop its plan: the labels are gone first, then their views */
static void drop(lv_obj_t *page, const char *name)
{
	lv_obj_delete(page);
	loader_component_drop(name);
}

/* Whether view has these faces, in this order: each one a file at a pixel size. The faces are
 * taken for the comparison and given back after it; the view holds its own references */
static bool has_faces(const lv_font_t *view, const char *const paths[], const int32_t *sizes,
		      unsigned count)
{
	struct font_face *faces[FONT_VIEW_FACES];
	bool ok = font_view_faces(view) == count;

	if (count > FONT_VIEW_FACES)
		return false;
	for (unsigned i = 0; i < count; i++)
		faces[i] = font_face_get(paths[i], sizes[i]);
	for (unsigned i = 0; ok && i < count; i++) {
		ok = faces[i] && font_view_face(view, i) == font_face_font(faces[i]);
	}
	for (unsigned i = 0; i < count; i++)
		font_face_put(faces[i]);
	return ok;
}

/* A view's line box is the envelope of its faces: the largest ascent above the largest descent */
static void check_envelope(const lv_font_t *view)
{
	int32_t ascent = 0, base = 0;

	for (unsigned i = 0; i < font_view_faces(view); i++) {
		const lv_font_t *face = font_view_face(view, i);

		ascent = LV_MAX(ascent, face->line_height - face->base_line);
		base = LV_MAX(base, face->base_line);
	}
	CHECK_EQ(view->line_height, ascent + base);
	CHECK_EQ(view->base_line, base);
}

/* Write a file of /user under a directory made for it */
static bool write_file(const char *path, const char *text)
{
	struct fs_file_t f;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC) != 0)
		return false;
	n = fs_write(&f, text, strlen(text));
	fs_close(&f);
	return n == (ssize_t)strlen(text);
}

/* The line spacing a style of minimum line pitch pitch gives its view: the pitch beyond what
 * the view's line box has, and never below 0 */
static int32_t pitch(const lv_font_t *view, int32_t line_height)
{
	return LV_MAX(0, line_height - view->line_height);
}

/* ------------------------------------------------------- lists, views, font= */

/*
 * Every list the worker resolved for v2_fonts is a view of the plan's: by name for a text
 * style, with the envelope's line box, and by id for a <Font>, in the order of the lists.
 * A view with faces of one file and size is shared by every element naming it.
 */
static void check_lists(lv_obj_t *scr)
{
	static const char *const latin600[] = { INST("w600"), NOTO("600") };
	static const int32_t at30[] = { 30, 30 };
	static const char *const numeral[] = { INST("w600-tnum"), INST("w600"), NOTO("600") };
	static const int32_t at84[] = { 84, 84, 84 };
	static const char *const body[] = { INST("w400"), NOTO("400") };
	static const int32_t at24[] = { 24, 24 };
	static const int32_t at16[] = { 16, 16 };
	lv_obj_t *page;

	CHECK_EQ(test_component("t_v2_fonts", FONTS), 0);
	page = build(scr, "t_v2_fonts");
	CHECK(page != NULL);
	if (!page)
		return;
	/* the root's text style is body, and the title's view is not body's */
	CHECK(has_faces(lv_obj_get_style_text_font(page, LV_PART_MAIN), body, at24, 2));
	CHECK(has_faces(font_of(page, "title"), latin600, at30, 2));
	CHECK(has_faces(font_of(page, "again"), latin600, at30, 2));
	CHECK(font_of(page, "title") == font_of(page, "again"));
	check_envelope(font_of(page, "title"));
	/* An element left to the root's text style inherits body, without a font of its own */
	CHECK(!own(lv_obj_find_by_name(page, "plain"), LV_STYLE_TEXT_FONT));
	CHECK(font_of(page, "plain") == lv_obj_get_style_text_font(page, LV_PART_MAIN));
	CHECK(has_faces(lv_obj_get_style_text_font(page, LV_PART_MAIN), body, at24, 2));
	drop(page, "t_v2_fonts");

	/* Fonts by font=: a text style with a size of its own is three faces at that size, a
	 * family with a weight two; font= sets the font and nothing else */
	CHECK_EQ(test_component("t_v2_font_attr", FONT_ATTR), 0);
	page = build(scr, "t_v2_font_attr");
	CHECK(page != NULL);
	if (!page)
		return;
	CHECK(has_faces(font_of(page, "big"), numeral, at84, 3));
	CHECK(font_view_faces(font_of(page, "big")) == 3);
	/* the label's letter and line spacing are what it inherits: font= touched neither */
	CHECK(!own(lv_obj_find_by_name(page, "big"), LV_STYLE_TEXT_LETTER_SPACE));
	CHECK(!own(lv_obj_find_by_name(page, "big"), LV_STYLE_TEXT_LINE_SPACE));
	CHECK_EQ(letter_space(page, "big"), 0);
	CHECK_EQ(line_space(page, "big"), 0);
	CHECK(has_faces(font_of(page, "spaced"), latin600, at30, 2));
	CHECK_EQ(letter_space(page, "spaced"), 3);
	/* a Font by a family and a text style of the same faces and size share one view */
	CHECK(font_of(page, "spaced") == font_of(page, "title"));
	CHECK_EQ(letter_space(page, "title"), 0);
	drop(page, "t_v2_font_attr");

	/* A Font and a text style named alike are two lists, and each name answers with its own
	 * kind only */
	CHECK_EQ(test_component("t_v2_kinds", KINDS), 0);
	page = build(scr, "t_v2_kinds");
	CHECK(page != NULL);
	if (!page)
		return;
	CHECK(has_faces(font_of(page, "heading"), latin600, at30, 2));
	/* the Font body is the style caption's files, at the caption's size */
	CHECK(has_faces(font_of(page, "byfont"), body, at16, 2));
	CHECK(font_of(page, "heading") != font_of(page, "byfont"));
	/* the root names neither, so it takes the default body, and not the Font named body */
	CHECK(has_faces(lv_obj_get_style_text_font(page, LV_PART_MAIN),
			(const char *const[]){ INST("w400"), NOTO("400") },
			(const int32_t[]){ 24, 24 }, 2));
	drop(page, "t_v2_kinds");
}

/* ---------------------------------------------------------- the steps of a plan */

/*
 * A plan prepares one thing a turn: each face of a list, the last of a list included, then the
 * list's view in a turn of its own, and a named Style only once every list has its view, in a
 * turn of its own too. The page names title by its Style and body by default: two faces each.
 * Asked of the plan after each turn; a plan once ready stays ready.
 */
static void check_prepare(void)
{
	static const char *const latin600[] = { INST("w600"), NOTO("600") };
	static const char *const body[] = { INST("w400"), NOTO("400") };
	static const int32_t at30[] = { 30, 30 };
	static const int32_t at24[] = { 24, 24 };
	struct plan_text_style style;
	struct page_plan *p;
	int owner = 0;

	CHECK_EQ(wait_ready(&owner, ROOT_STYLE), GUI_READY);
	CHECK_EQ(loader_component("t_v2_steps", ROOT_STYLE), 0);
	p = plan_find("t_v2_steps");
	CHECK(p != NULL);
	if (!p)
		goto out;
	/* title, by the Style the root names: a face a turn, and its view in the third */
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(!plan_text_style(p, "title", &style));
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(!plan_text_style(p, "title", &style));
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(plan_text_style(p, "title", &style));
	CHECK(has_faces(style.view, latin600, at30, 2));
	/* body, the root's default, comes after: its last face is a turn of its own, so neither
	 * its view nor the Style is made in that turn */
	CHECK(!plan_text_style(p, "body", &style));
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(!plan_text_style(p, "body", &style));
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(!plan_text_style(p, "body", &style));
	CHECK(!plan_style(p, "titled"));
	/* the last view, alone in its turn: the Style the page names is not made yet */
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(plan_text_style(p, "body", &style));
	CHECK(has_faces(style.view, body, at24, 2));
	CHECK(!plan_style(p, "titled"));
	/* the Style in a turn of its own, then ready, and ready again */
	CHECK_EQ(plan_prepare(p), 0);
	CHECK(plan_style(p, "titled") != NULL);
	CHECK_EQ(plan_prepare(p), 1);
	CHECK(plan_style(p, "titled") != NULL);
	for (unsigned i = 0; i < 3; i++)
		CHECK_EQ(plan_prepare(p), 1);
	loader_component_drop("t_v2_steps");
	CHECK(plan_find("t_v2_steps") == NULL);
out:
	gui_preload_release(&owner);
}

/* ------------------------------------------------------------ the default */

/*
 * A root naming neither a text style nor a font takes body as a style added before any other,
 * never as a property of its own, and its text inherits it: [Instrument Sans, Noto] in English,
 * [Noto, Instrument Sans] in Chinese. A Style the root names, a Font the root names, and a
 * built-in font the root names each win over the default or take none. The root of a Use's
 * component gets none, and inherits the text style of the page's root.
 */
static void check_default(lv_obj_t *scr)
{
	static const char *const body[] = { INST("w400"), NOTO("400") };
	static const char *const body_zh[] = { NOTO("400"), INST("w400") };
	static const int32_t at24[] = { 24, 24 };
	static const char *const latin600[] = { INST("w600"), NOTO("600") };
	static const int32_t at30[] = { 30, 30 };
	struct gui_font_stats before, st;
	const lv_font_t *root_font;
	lv_obj_t *page, *child;
	char language[8];

	snprintf(language, sizeof(language), "%s", text_language());

	text_set_language("en");
	CHECK_EQ(test_component("t_v2_default", DEFAULT), 0);
	page = build(scr, "t_v2_default");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	root_font = lv_obj_get_style_text_font(page, LV_PART_MAIN);
	CHECK(has_faces(root_font, body, at24, 2));
	check_envelope(root_font);
	/* a style of the plan's, added before any other: not a property of the root */
	CHECK(!own(page, LV_STYLE_TEXT_FONT));
	CHECK(!own(page, LV_STYLE_TEXT_LETTER_SPACE));
	CHECK(!own(page, LV_STYLE_TEXT_LINE_SPACE));
	CHECK(font_of(page, "plain") == root_font);
	CHECK(!own(lv_obj_find_by_name(page, "plain"), LV_STYLE_TEXT_FONT));
	/* the system scale sets no spacing for body: the style names 0, so nothing leaks in
	 * from above a page */
	CHECK_EQ(letter_space(page, "plain"), 0);
	CHECK_EQ(line_space(page, "plain"), 0);
	drop(page, "t_v2_default");

	/* A root naming a Style with a text style: the Style's wins over the default */
	CHECK_EQ(test_component("t_v2_default_style", ROOT_STYLE), 0);
	page = build(scr, "t_v2_default_style");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	CHECK(has_faces(lv_obj_get_style_text_font(page, LV_PART_MAIN), latin600, at30, 2));
	CHECK(font_of(page, "plain") == lv_obj_get_style_text_font(page, LV_PART_MAIN));
	drop(page, "t_v2_default_style");

	/* A root naming a Font: the Font's, though the page names body elsewhere */
	CHECK_EQ(test_component("t_v2_default_font", ROOT_FONT), 0);
	page = build(scr, "t_v2_default_font");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	CHECK(has_faces(lv_obj_get_style_text_font(page, LV_PART_MAIN), latin600, at30, 2));
	CHECK_EQ(letter_space(page, "plain"), 0);
	CHECK(font_of(page, "plain") == lv_obj_get_style_text_font(page, LV_PART_MAIN));
	CHECK(has_faces(font_of(page, "body"), body, at24, 2));
	drop(page, "t_v2_default_font");

	/* A root naming a built-in font resolves no list, and takes the default never */
	gui_font_stats(&before);
	CHECK_EQ(test_component("t_v2_builtin", ROOT_BUILTIN), 0);
	page = build(scr, "t_v2_builtin");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	CHECK(lv_obj_get_style_text_font(page, LV_PART_MAIN) == &lv_font_montserrat_16);
	CHECK(font_of(page, "plain") == &lv_font_montserrat_16);
	gui_font_stats(&st);
	CHECK_EQ(st.views, before.views);
	drop(page, "t_v2_builtin");

	/* The root of a Use's component names nothing, and inherits the page's title */
	CHECK_EQ(test_component("t_v2_use_child", USE_CHILD), 0);
	CHECK_EQ(test_component("t_v2_use_parent", USE_PARENT), 0);
	page = build(scr, "t_v2_use_parent");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	child = lv_obj_find_by_name(page, "part");
	CHECK(child != NULL);
	if (!child)
		goto restore;
	CHECK(has_faces(font_of(page, "own"), latin600, at30, 2));
	CHECK(font_of(page, "leaf") == font_of(page, "own"));
	/* the component's root has no style of the default, which would come between its own
	 * (none) and the page's */
	CHECK(!own(child, LV_STYLE_TEXT_FONT));
	drop(page, "t_v2_use_parent");
	loader_component_drop("t_v2_use_child");

	text_set_language("zh");
	CHECK_EQ(test_component("t_v2_default", DEFAULT), 0);
	page = build(scr, "t_v2_default");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	CHECK(has_faces(lv_obj_get_style_text_font(page, LV_PART_MAIN), body_zh, at24, 2));
	drop(page, "t_v2_default");
restore:
	text_set_language(language);
}

/* -------------------------------------------------------------- the spacing */

/*
 * Under a type scale of /user that sets a line height and a letter spacing: text under a text
 * style takes the style's spacing and nothing else, neither spacing of the container above
 * reaches it, even when the style sets none. An explicit letterSpacing or lineSpacing on an
 * element or Style wins over its text style's whatever the order of the attributes, and a
 * Style with a text style gives it through style=. A line height below what the view's line
 * box needs gives a line spacing of 0.
 */
static void check_spacing(lv_obj_t *scr)
{
	static const char *const w400[] = { INST("w400"), NOTO("400") };
	static const char *const latin600[] = { INST("w600"), NOTO("600") };
	static const int32_t at16[] = { 16, 16 };
	static const int32_t at24[] = { 24, 24 };
	static const int32_t at30[] = { 30, 30 };
	const lv_font_t *body, *title, *caption;
	lv_obj_t *page, *caption_obj;

	CHECK_EQ(test_component("t_v2_spacing", SPACING), 0);
	page = build(scr, "t_v2_spacing");
	CHECK(page != NULL);
	if (!page)
		return;
	body = lv_obj_get_style_text_font(page, LV_PART_MAIN);
	title = font_of(page, "styled");
	caption = font_of(page, "caption");
	caption_obj = lv_obj_find_by_name(page, "caption");
	CHECK(has_faces(body, w400, at24, 2));
	CHECK(has_faces(title, latin600, at30, 2));
	CHECK(has_faces(caption, w400, at16, 2));
	/* what the type scale asks is above and below what the views need */
	CHECK(44 > body->line_height);
	CHECK(30 < title->line_height);
	/* the default: body's spacing, as a style of the plan's */
	CHECK_EQ(letter_space(page, "plain"), 2);
	CHECK_EQ(line_space(page, "plain"), pitch(body, 44));
	CHECK(!own(page, LV_STYLE_TEXT_LETTER_SPACE));
	CHECK(!own(page, LV_STYLE_TEXT_LINE_SPACE));
	/* a text style sets both spacings, so nothing comes from above the element: not the
	 * container's letter or line spacing, and not body's line height */
	CHECK_EQ(letter_space(page, "styled"), 1);
	CHECK_EQ(line_space(page, "styled"), pitch(title, 30));
	CHECK_EQ(line_space(page, "styled"), 0);
	CHECK_EQ(letter_space(page, "lines"), 2);
	CHECK_EQ(line_space(page, "lines"), 6);
	/* explicit letterSpacing and lineSpacing on an element win in both attribute orders */
	CHECK_EQ(letter_space(page, "after"), 5);
	CHECK_EQ(line_space(page, "after"), 0);
	CHECK_EQ(letter_space(page, "before"), 5);
	CHECK_EQ(line_space(page, "before"), 0);
	CHECK_EQ(letter_space(page, "line_after"), 1);
	CHECK_EQ(line_space(page, "line_after"), 9);
	CHECK_EQ(letter_space(page, "line_before"), 1);
	CHECK_EQ(line_space(page, "line_before"), 9);
	/* the same through a Style: plain, letterSpacing and lineSpacing in both orders */
	CHECK_EQ(letter_space(page, "via"), 1);
	CHECK_EQ(line_space(page, "via"), 0);
	CHECK(font_of(page, "via") == title);
	CHECK_EQ(letter_space(page, "wide"), 4);
	CHECK_EQ(line_space(page, "wide"), 0);
	CHECK_EQ(letter_space(page, "wide_before"), 4);
	CHECK_EQ(line_space(page, "wide_before"), 0);
	CHECK_EQ(letter_space(page, "tall_after"), 1);
	CHECK_EQ(line_space(page, "tall_after"), 8);
	CHECK_EQ(letter_space(page, "tall_before"), 1);
	CHECK_EQ(line_space(page, "tall_before"), 8);
	/* a text style with no spacing still sets 0 locally or on its Style, so the container's
	 * spacing does not reach it */
	CHECK_EQ(letter_space(page, "caption"), 0);
	CHECK_EQ(line_space(page, "caption"), 0);
	CHECK(own(caption_obj, LV_STYLE_TEXT_LETTER_SPACE));
	CHECK(own(caption_obj, LV_STYLE_TEXT_LINE_SPACE));
	CHECK(has_faces(font_of(page, "caption_via"), w400, at16, 2));
	CHECK(font_of(page, "caption_via") == caption);
	CHECK_EQ(letter_space(page, "caption_via"), 0);
	CHECK_EQ(line_space(page, "caption_via"), 0);
	/* the container's own spacings are its own */
	CHECK_EQ(letter_space(page, "roomy"), 3);
	CHECK_EQ(line_space(page, "roomy"), 7);
	drop(page, "t_v2_spacing");
}

/* --------------------------------------------------- the glyphs, and a bad file */

/*
 * The outlines of both scripts are in the faces of the lists at READY: a CJK literal, an ASCII
 * Latin literal and a Latin-only literal draw in either language, from the face the script
 * belongs to, with no missing glyph or placeholder.
 */
static void check_glyphs(lv_obj_t *scr)
{
	struct gui_font_stats before, st;
	lv_font_glyph_dsc_t g;
	lv_obj_t *page;
	char language[8];

	snprintf(language, sizeof(language), "%s", text_language());

	gui_font_stats(&before);
	text_set_language("en");
	CHECK_EQ(test_component("t_v2_text", TEXT), 0);
	page = build(scr, "t_v2_text");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	loader_capture_begin();
	lv_refr_now(NULL);
	CHECK_EQ(loader_capture_end(), 0);
	gui_font_stats(&st);
	CHECK_EQ(st.missing, before.missing);
	CHECK_EQ(st.placeholders, before.placeholders);
	/* U+5FC3 is Noto's, the second face in English; BPM and U+0151 are Instrument Sans's */
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font_of(page, "rate"), &g, 0x5FC3, 0));
	CHECK_EQ(g.gid.index >> 24, 1);
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font_of(page, "unit"), &g, 'B', 0));
	CHECK_EQ(g.gid.index >> 24, 0);
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font_of(page, "accent"), &g, 0x0151, 0));
	CHECK_EQ(g.gid.index >> 24, 0);
	drop(page, "t_v2_text");

	gui_font_stats(&before);
	text_set_language("zh");
	CHECK_EQ(test_component("t_v2_text", TEXT), 0);
	page = build(scr, "t_v2_text");
	CHECK(page != NULL);
	if (!page)
		goto restore;
	loader_capture_begin();
	lv_refr_now(NULL);
	CHECK_EQ(loader_capture_end(), 0);
	gui_font_stats(&st);
	CHECK_EQ(st.missing, before.missing);
	CHECK_EQ(st.placeholders, before.placeholders);
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font_of(page, "rate"), &g, 0x5FC3, 0));
	CHECK_EQ(g.gid.index >> 24, 0);
	/* Noto has the ASCII Latin letters too, so in Chinese both come from its face */
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font_of(page, "unit"), &g, 'B', 0));
	CHECK_EQ(g.gid.index >> 24, 0);
	/* Noto Sans SC GB2312 lacks U+0151, so in Chinese it falls back to Instrument Sans */
	memset(&g, 0, sizeof(g));
	CHECK(lv_font_get_glyph_dsc(font_of(page, "accent"), &g, 0x0151, 0));
	CHECK_EQ(g.gid.index >> 24, 1);
	drop(page, "t_v2_text");
restore:
	text_set_language(language);
}

/* ---------------------------------------------------------------- a bad file */

/*
 * Prepare the plan of the bad page to its failure: the Font before the bad one is made whole,
 * as a view the plan keeps, the bad one's face is where the preparation ends, for good, and
 * the lists after it are never made.
 */
static void bad_file_round(int *owner)
{
	static const char *const good[] = { INST("w400"), NOTO("400") };
	static const int32_t at24[] = { 24, 24 };
	struct plan_text_style style;
	struct page_plan *p;
	unsigned turns = 0;
	int rc = 0;

	CHECK_EQ(wait_ready(owner, BAD_FILE), GUI_READY);
	CHECK_EQ(loader_component("t_v2_bad", BAD_FILE), 0);
	p = plan_find("t_v2_bad");
	CHECK(p != NULL);
	if (!p)
		goto out;
	/* good: two faces and their view, a turn each; the bad Font's face fails the fourth */
	while (turns < 8 && !rc) {
		rc = plan_prepare(p);
		turns++;
	}
	CHECK_EQ(turns, 4);
	CHECK_EQ(rc, -1);
	CHECK(has_faces(plan_font(p, "good"), good, at24, 2));
	CHECK(plan_font(p, "bad") == NULL);
	CHECK(!plan_text_style(p, "body", &style));
	/* a failure is for good */
	CHECK_EQ(plan_prepare(p), -1);
	loader_component_drop("t_v2_bad");
	CHECK(plan_find("t_v2_bad") == NULL);
out:
	gui_preload_release(owner);
}

/*
 * A Font that is a family of /user whose file is no TrueType font fails its page, and only
 * its own: the list before it is made whole, the face that fails ends the preparation for good,
 * and no object is made. The plan let go and the request released, the second of two identical
 * rounds leaves LVGL's heap, the system heap, the views, the faces and the staging as the first
 * found them, and the three failures of the page leave no font backing and no reader behind.
 */
static void check_bad_file(lv_obj_t *scr)
{
	lv_mem_monitor_t before, after;
	struct gui_font_stats fs, fs_before;
	struct gui_preload_stats st, st_before;
	unsigned children;
	size_t heap;
	int owner = 0;

	idle();
	font_trim();
	idle();
	gui_font_stats(&fs_before);
	gui_preload_stats(&st_before);
	/* Built as the GUI builds a page: failed, and with nothing on the screen */
	children = lv_obj_get_child_count(scr);
	CHECK_EQ(test_component("t_v2_bad", BAD_FILE), 0);
	CHECK(build(scr, "t_v2_bad") == NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	loader_component_drop("t_v2_bad");
	idle();
	font_trim();
	idle();

	/* The first round warms what the second compares */
	bad_file_round(&owner);
	idle();
	font_trim();
	idle();
	heap = osal_heap_used();
	lv_mem_monitor(&before);
	bad_file_round(&owner);
	idle();
	font_trim();
	idle();
	lv_mem_monitor(&after);
	gui_font_stats(&fs);
	gui_preload_stats(&st);
	CHECK(same_size(&after, &before));
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK_EQ(osal_heap_used(), heap);
	CHECK_EQ(fs.faces_live, fs_before.faces_live);
	CHECK_EQ(fs.faces_idle, fs_before.faces_idle);
	CHECK_EQ(fs.views, fs_before.views);
	/* the backings a failed face opened a reader of, and the readers, are all gone */
	CHECK_EQ(fs.files, fs_before.files);
	CHECK_EQ(fs.readers, fs_before.readers);
	CHECK_EQ(st.used, st_before.used);
	CHECK_EQ(st.live, st_before.live);
	CHECK_EQ(st.pending, st_before.pending);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
}

/* Build the default page and the text page, which name one body, and drop both: whether they
 * shared its view while they lived */
static bool two_pages(lv_obj_t *scr)
{
	lv_obj_t *a, *b;
	bool shared;

	if (test_component("t_v2_default", DEFAULT) || test_component("t_v2_text", TEXT))
		return false;
	a = build(scr, "t_v2_default");
	b = build(scr, "t_v2_text");
	shared = a && b &&
		 lv_obj_get_style_text_font(a, LV_PART_MAIN) ==
			 lv_obj_get_style_text_font(b, LV_PART_MAIN);
	if (a)
		drop(a, "t_v2_default");
	if (b)
		drop(b, "t_v2_text");
	return shared;
}

/* ------------------------------------------------------- sharing and teardown */

/*
 * Step a page until its root, still hidden, has elements of its own: whether that was reached
 * within the turns given, before the page was published. A page published first is left in out,
 * and nothing is otherwise.
 */
static bool into_elements(lv_obj_t *scr, const struct gui_app_page *page, unsigned turns,
			  lv_obj_t **out)
{
	unsigned children = lv_obj_get_child_count(scr);

	*out = NULL;
	for (unsigned i = 0; i < turns; i++) {
		lv_obj_t *root;

		if (gui_page_step(scr, page, out))
			return false;
		if (lv_obj_get_child_count(scr) == children)
			continue;
		root = lv_obj_get_child(scr, lv_obj_get_child_count(scr) - 1);
		/* shown while the builder was still at it: published before it was done */
		CHECK(lv_obj_is_hidden(root));
		if (lv_obj_get_child_count(root))
			return true;
	}
	return false;
}

/*
 * Cancelled twice over, then built whole. The plan's first face is the only thing made of the
 * page when the builder is let go, with no view and no object, and again among the elements,
 * under a root still hidden, which the page was never published with: that is asserted before
 * the page is let go. A retry on the same page is built whole, and deleted as a page is, and
 * the request is released.
 */
static void cancel_round(lv_obj_t *scr, const struct gui_app_page *page, unsigned children)
{
	struct gui_font_stats fs, before;
	lv_obj_t *out, *root;
	bool reached;
	int rc = 0;

	CHECK_EQ(wait_ready(page, FONTS), GUI_READY);
	/* registered, then one turn: a face of the first list is the plan's, and nothing else is */
	out = NULL;
	gui_font_stats(&before);
	CHECK_EQ(gui_page_step(scr, page, &out), 0);
	CHECK(out == NULL);
	CHECK_EQ(gui_page_step(scr, page, &out), 0);
	CHECK(out == NULL);
	gui_font_stats(&fs);
	CHECK_EQ(fs.faces_live, before.faces_live + 1);
	CHECK_EQ(fs.views, before.views);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	CHECK(plan_find(FONTS) != NULL);
	gui_page_cancel(page);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	CHECK(plan_find(FONTS) == NULL);

	/* again, among the elements */
	reached = into_elements(scr, page, 64, &out);
	root = lv_obj_get_child_count(scr) > children ?
		       lv_obj_get_child(scr, lv_obj_get_child_count(scr) - 1) :
		       NULL;
	CHECK(reached);
	CHECK(out == NULL);
	if (out) {
		/* published before the elements were seen: deleted as the page it is */
		gui_page_delete(out, page);
	} else {
		CHECK(root != NULL);
		if (root) {
			CHECK(lv_obj_is_hidden(root));
			CHECK(lv_obj_get_child_count(root) > 0);
		}
		CHECK_EQ(lv_obj_get_child_count(scr), children + 1);
		gui_page_cancel(page);
	}
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	CHECK(plan_find(FONTS) == NULL);

	/* a retry on the same page, built whole */
	for (unsigned i = 0; i < 64 && !out; i++)
		rc = gui_page_step(scr, page, &out);
	CHECK(out != NULL);
	CHECK_EQ(rc, 1);
	if (out)
		gui_page_delete(out, page);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	CHECK(plan_find(FONTS) == NULL);
	gui_preload_release(page);
}

/*
 * Two pages naming one body share its view. Built and dropped twice, the second of two
 * identical rounds leaves LVGL's heap, its block count, the system heap and the staging as the
 * first found them. A builder cancelled with the first face of its plan made, then one
 * cancelled among the elements, then a retry built whole and deleted: the second of two
 * identical rounds of the three leaves the same behind, which is nothing: no object, no plan,
 * no view, no face and no staged file.
 */
static void check_memory(lv_obj_t *scr)
{
	static const struct gui_app_page cancelled = { .path = FONTS, .app = "t_v2" };
	lv_mem_monitor_t before, after;
	struct gui_font_stats fs, fs_before;
	struct gui_preload_stats st, st_before;
	size_t heap;
	unsigned children;

	/* The first round warms what the second compares. Faces left idle keep their staged
	 * files, so each round ends with them trimmed and the worker idle */
	two_pages(scr);
	idle();
	font_trim();
	idle();
	gui_preload_stats(&st_before);
	gui_font_stats(&fs_before);
	heap = osal_heap_used();
	lv_mem_monitor(&before);
	CHECK(two_pages(scr));
	idle();
	font_trim();
	idle();
	lv_mem_monitor(&after);
	gui_font_stats(&fs);
	gui_preload_stats(&st);
	CHECK(same_size(&after, &before));
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK_EQ(osal_heap_used(), heap);
	CHECK_EQ(fs.faces_live, fs_before.faces_live);
	CHECK_EQ(fs.views, fs_before.views);
	CHECK_EQ(st.used, st_before.used);
	CHECK_EQ(st.live, st_before.live);

	children = lv_obj_get_child_count(scr);
	cancel_round(scr, &cancelled, children);
	idle();
	font_trim();
	idle();
	gui_font_stats(&fs_before);
	gui_preload_stats(&st_before);
	heap = osal_heap_used();
	lv_mem_monitor(&before);
	cancel_round(scr, &cancelled, children);
	idle();
	font_trim();
	idle();
	lv_mem_monitor(&after);
	gui_font_stats(&fs);
	gui_preload_stats(&st);
	CHECK(same_size(&after, &before));
	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK_EQ(osal_heap_used(), heap);
	CHECK_EQ(fs.faces_live, fs_before.faces_live);
	CHECK_EQ(fs.faces_idle, fs_before.faces_idle);
	CHECK_EQ(fs.views, fs_before.views);
	CHECK_EQ(st.used, st_before.used);
	CHECK_EQ(st.live, st_before.live);
	CHECK_EQ(st.pending, st_before.pending);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	CHECK(plan_find(FONTS) == NULL);
}

void test_page_v2(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	const struct flash_area *fa;
	lv_obj_t *scr = lv_screen_active();
	int rc;

	font_trim();
	idle();
	check_lists(scr);
	check_prepare();
	check_default(scr);

	/* /user carries the type scale of the spacing rules, and a family that is no font */
	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/fonts"), 0);
	CHECK_EQ(fs_mkdir("/user/fonts/broken"), 0);
	/* A family of /user whose one file is no font: the catalog takes the family, and the
	 * worker stages the file */
	CHECK(write_file("/user/fonts/broken/family.txt", BROKEN_FAMILY));
	CHECK(write_file("/user/fonts/broken/broken.ttf", "Not a font\n"));
	CHECK(write_file("/user/fonts/styles.txt", USER_STYLES));
	resource_changed();
	check_spacing(scr);
	check_bad_file(scr);
	check_glyphs(scr);
	CHECK_EQ(fs_unlink("/user/fonts/broken/family.txt"), 0);
	CHECK_EQ(fs_unlink("/user/fonts/broken/broken.ttf"), 0);
	CHECK_EQ(fs_unlink("/user/fonts/broken"), 0);
	CHECK_EQ(fs_unlink("/user/fonts/styles.txt"), 0);
	CHECK_EQ(fs_unlink("/user/fonts"), 0);
	CHECK_EQ(fs_unmount(mp), 0);
	resource_changed();
	idle();
	check_memory(scr);
	font_trim();
	idle();
}
