// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The font catalog on fixtures: each language's lists, the weight table, tabular figures,
 * sources replacing each other, icon families, per-language settings, and every failure with
 * its path and line, none leaking.
 */
#include "harness.h"

#include <zephyr/kernel.h>

/* A file of a fixture family: metrics of a 1000 unit em */
#define META(n)                                                                                 \
	"file." #n ".unitsPerEm = 1000\nfile." #n ".ascent = 800\nfile." #n ".descent = -200\n" \
	"file." #n ".lineGap = 0\n"
/* Eight lines: the file, its weight, tnum, scripts and the four of META */
#define FILE_(n, name, weight, tnum, scripts)                                                 \
	"file." #n " = " name "\nfile." #n ".weight = " #weight "\nfile." #n ".tnum = " #tnum \
	"\nfile." #n ".scripts = " scripts "\n" META(n)

/* The design's families: Instrument Sans 400/550/600 with tabular 400 and 600, Noto Sans SC
 * 400/500/600, an icon family, and a family of 400 and 600 only */
static const char s_inst[] = "family = Instrument Sans\n" FILE_(0, "I400.ttf", 400, false, "Latn")
	FILE_(1, "I550.ttf", 550, false, "Latn") FILE_(2, "I600.ttf", 600, false, "Latn")
		FILE_(3, "I400t.ttf", 400, true, "Latn") FILE_(4, "I600t.ttf", 600, true, "Latn");
static const char s_noto[] = "family = Noto Sans SC\n" FILE_(0, "N400.ttf", 400, false, "Latn Hans")
	FILE_(1, "N500.ttf", 500, false, "Latn Hans") FILE_(2, "N600.ttf", 600, false, "Latn Hans");
static const char s_noto_tnum[] = "family = Noto Sans SC\n" FILE_(0, "N600.ttf", 600, false, "Hans")
	FILE_(1, "N600t.ttf", 600, true, "Hans");
static const char s_icons[] = "family = Icons\n" FILE_(0, "S.ttf", 500, false, "Zsym");
static const char s_pair[] = "family = Pair\n" FILE_(0, "P400.ttf", 400, false, "Latn")
	FILE_(1, "P600.ttf", 600, false, "Latn");

static const char s_stack[] = "default = Latn Hans Hant Jpan Kore Grek Cyrl\n"
			      "script.Latn = instrument-sans\n"
			      "script.Hans = noto-sans-sc\n"
			      "script.Zsym = material-symbols\n";
static const char s_styles[] = "# The design's type scale\n"
			       "title.weight = 600\ntitle.size = 30\n"
			       "headline.weight = 500\nheadline.size = 28\n"
			       "body.weight = 400\nbody.size = 24\nbody.lineHeight = 36\n"
			       "zh.body.lineHeight = 38\nzh.body.letterSpacing = 1\n"
			       "zh.title.weight = 500\n"
			       "numeral.weight = 600\nnumeral.size = 26\nnumeral.tnum = true\n";

#define I400  "S:fonts/instrument-sans/I400.ttf"
#define I550  "S:fonts/instrument-sans/I550.ttf"
#define I600  "S:fonts/instrument-sans/I600.ttf"
#define I400T "S:fonts/instrument-sans/I400t.ttf"
#define I600T "S:fonts/instrument-sans/I600t.ttf"
#define N400  "S:fonts/noto-sans-sc/N400.ttf"
#define N500  "S:fonts/noto-sans-sc/N500.ttf"
#define N600  "S:fonts/noto-sans-sc/N600.ttf"
#define N600T "S:fonts/noto-sans-sc/N600t.ttf"
#define P400  "S:fonts/pair/P400.ttf"
#define P600  "S:fonts/pair/P600.ttf"
#define ICONS "S:fonts/material-symbols/S.ttf"

#define MAX_FAMILIES (FONTS_FAMILIES + 2)
#define MAX_PACKS    (FONTS_PACKS + 2)

/* The inputs of one catalog, sources in precedence order */
struct fixture {
	struct fonts_family_text families[FONTS_SOURCES + 1][MAX_FAMILIES];
	size_t family_count[FONTS_SOURCES + 1];
	struct fonts_text stack[FONTS_SOURCES + 1];
	struct fonts_text styles[FONTS_SOURCES + 1];
	const char *dir[FONTS_SOURCES + 1];
	struct fonts_source sources[FONTS_SOURCES + 1];
	size_t source_count;
	struct fonts_pack packs[MAX_PACKS];
	size_t pack_count;
	uint32_t revision;
};

static struct fixture s_fx;

static struct fonts_text text(const char *path, const char *s)
{
	return (struct fonts_text){ path, s, s ? strlen(s) : 0 };
}

static void add_family(struct fixture *f, size_t source, const char *id, const char *path,
		       const char *body)
{
	f->families[source][f->family_count[source]++] =
		(struct fonts_family_text){ id, text(path, body) };
	if (source >= f->source_count)
		f->source_count = source + 1;
}

static void add_pack(struct fixture *f, const char *lang, const char *path, const char *body)
{
	f->packs[f->pack_count++] = (struct fonts_pack){ lang, text(path, body) };
}

/* /sys alone, as the design has it: the four families, the stack, the styles and two packs */
static struct fixture *system_fixture(void)
{
	struct fixture *f = &s_fx;

	memset(f, 0, sizeof(*f));
	f->dir[0] = "S:fonts";
	add_family(f, 0, "instrument-sans", "S:fonts/instrument-sans/family.txt", s_inst);
	add_family(f, 0, "noto-sans-sc", "S:fonts/noto-sans-sc/family.txt", s_noto);
	add_family(f, 0, "material-symbols", "S:fonts/material-symbols/family.txt", s_icons);
	add_family(f, 0, "pair", "S:fonts/pair/family.txt", s_pair);
	f->stack[0] = text("S:fonts/stack.txt", s_stack);
	f->styles[0] = text("S:fonts/styles.txt", s_styles);
	add_pack(f, "en", "S:lang/en.txt", "lang.name = English\nlang.scripts = Latn\n");
	add_pack(f, "zh", "S:lang/zh.txt", "lang.name = x\nlang.scripts = Hans Latn\nok = y\n");
	return f;
}

static struct fonts_catalog *build(struct fixture *f, struct fonts_diagnostic *d)
{
	struct fonts_input in;

	for (size_t s = 0; s < f->source_count; s++) {
		f->sources[s] = (struct fonts_source){
			.dir = f->dir[s],
			.families = f->families[s],
			.family_count = f->family_count[s],
			.stack = f->stack[s].bytes ? &f->stack[s] : NULL,
			.styles = f->styles[s].bytes ? &f->styles[s] : NULL,
		};
	}
	in = (struct fonts_input){ f->sources, f->source_count, f->packs, f->pack_count,
				   f->revision };
	test_alloc_reset();
	return fonts_catalog_build(&in, &test_mem, d);
}

static enum fonts_error style(const struct fonts_catalog *c, const char *lang, const char *name,
			      uint16_t size, struct fonts_result *r)
{
	struct fonts_request q = {
		.lang = lang, .style = name, .size = size, .path = "page.xml", .line = 7
	};

	return fonts_resolve(c, &q, r, NULL);
}

static enum fonts_error family(const struct fonts_catalog *c, const char *lang, const char *id,
			       uint16_t weight, uint16_t size, bool tnum, struct fonts_result *r)
{
	struct fonts_request q = { .lang = lang,
				   .family = id,
				   .weight = weight,
				   .size = size,
				   .tnum = tnum,
				   .path = "page.xml",
				   .line = 9 };

	return fonts_resolve(c, &q, r, NULL);
}

/* Build f, which must fail with e at path and line, leaving nothing allocated */
#define CHECK_FAILS(f, e, path, line) check_fails(__LINE__, (f), (e), (path), (line))

static void check_fails(int at, struct fixture *f, enum fonts_error e, const char *path,
			uint32_t line)
{
	struct fonts_diagnostic d;
	struct fonts_catalog *c = build(f, &d);
	bool path_ok = path ? d.path && !strcmp(d.path, path) : d.path == NULL;

	if (c || d.error != e || !path_ok || d.line != line || test_alloc_live()) {
		printf("  FAIL %s:%d: built %s, %s (%d) at %s:%u, %d blocks live; wanted %s (%d) "
		       "at %s:%u\n",
		       __FILE__, at, c ? "a catalog" : "nothing", fonts_message(d.error), d.error,
		       d.path ? d.path : "(none)", d.line, test_alloc_live(), fonts_message(e), e,
		       path ? path : "(none)", line);
		test_failures++;
	}
	fonts_catalog_destroy(c);
}

/* ---------------------------------------------------------------- lists */

/* The design's table of each language's families, text and tabular */
static void test_lists(void)
{
	struct fonts_catalog *c = build(system_fixture(), NULL);
	struct fonts_result r;

	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(style(c, "en", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, I400, N400);
	CHECK_EQ(r.unmapped, 0);
	CHECK_EQ(style(c, "zh", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, N400, I400);
	CHECK_EQ(style(c, "en", "numeral", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 26, I600T, I600, N600);
	CHECK_EQ(style(c, "zh", "numeral", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 26, I600T, N600, I600);
	/* headline is 500: Instrument Sans 550, Noto Sans SC 500 */
	CHECK_EQ(style(c, "en", "headline", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 28, I550, N500);
	CHECK_EQ(style(c, "zh", "headline", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 28, N500, I550);
	/* A language without a pack takes the default order */
	CHECK_EQ(style(c, "fr", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, I400, N400);
	CHECK_EQ(style(c, NULL, "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, I400, N400);
	/* A size given with the style, <Font textStyle="body" size="30"/> */
	CHECK_EQ(style(c, "en", "body", 30, &r), FONTS_OK);
	CHECK_LIST(&r, 30, I400, N400);
	/* A family declaration for text gets the language's families after it */
	CHECK_EQ(family(c, "zh", "instrument-sans", 600, 136, true, &r), FONTS_OK);
	CHECK_LIST(&r, 136, I600T, I600, N600);
	CHECK_EQ(family(c, "en", "pair", 600, 40, false, &r), FONTS_OK);
	CHECK_LIST(&r, 40, P600, I600, N600);
	CHECK_EQ(family(c, "zh", "pair", 400, 40, false, &r), FONTS_OK);
	CHECK_LIST(&r, 40, P400, N400, I400);
	CHECK_EQ(fonts_catalog_revision(c), 0);
	CHECK_EQ(fonts_style_count(c), 4);
	CHECK_STR(fonts_style_name(c, 0), "title");
	CHECK_STR(fonts_style_name(c, 3), "numeral");
	CHECK(fonts_style_name(c, 4) == NULL);
	fonts_catalog_destroy(c);
	CHECK_EQ(test_alloc_live(), 0);
}

/* The design's weight table: nearest, the lighter on a tie (not CSS Fonts 4 matching) */
static void test_weights(void)
{
	static const struct {
		uint16_t weight;
		const char *inst, *noto, *pair;
	} rows[] = {
		/* The design's rows */
		{ 400, I400, N400, P400 },
		{ 500, I550, N500, P400 },
		{ 550, I550, N500, P600 },
		{ 600, I600, N600, P600 },
		/* Beyond them: below and above every file, and ties of the lighter */
		{ 100, I400, N400, P400 },
		{ 900, I600, N600, P600 },
		{ 475, I400, N500, P400 },
		{ 450, I400, N400, P400 },
		{ 575, I550, N600, P600 },
		{ 525, I550, N500, P600 },
	};
	struct fonts_catalog *c = build(system_fixture(), NULL);
	struct fonts_result r;

	CHECK(c != NULL);
	if (!c)
		return;
	for (size_t i = 0; i < sizeof(rows) / sizeof(*rows); i++) {
		const char *want[] = { rows[i].inst, rows[i].noto, rows[i].pair };
		const char *ids[] = { "instrument-sans", "noto-sans-sc", "pair" };

		for (size_t k = 0; k < 3; k++) {
			CHECK_EQ(family(c, "en", ids[k], rows[i].weight, 20, false, &r), FONTS_OK);
			if (r.count == 0 || strcmp(r.faces[0].path, want[k])) {
				printf("  FAIL %s:%d: %s at %u is %s, wanted %s\n", __FILE__,
				       __LINE__, ids[k], rows[i].weight,
				       r.count ? r.faces[0].path : "nothing", want[k]);
				test_failures++;
			}
		}
	}
	fonts_catalog_destroy(c);
}

/* Each family's tnum file first, in family order, then the normal list */
static void test_tnum(void)
{
	struct fixture *f = system_fixture();
	struct fonts_catalog *c;
	struct fonts_result r;

	f->families[0][1].text = text("S:fonts/noto-sans-sc/family.txt", s_noto_tnum);
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(style(c, "zh", "numeral", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 26, N600T, I600T, N600, I600);
	CHECK_EQ(style(c, "en", "numeral", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 26, I600T, N600T, I600, N600);
	/* No tnum: no tnum file */
	CHECK_EQ(style(c, "zh", "title", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 30, N600, I550);
	/* tnum at 400: the tabular 400 */
	CHECK_EQ(family(c, "en", "instrument-sans", 400, 20, true, &r), FONTS_OK);
	CHECK_LIST(&r, 20, I400T, N600T, I400, N600);
	fonts_catalog_destroy(c);
}

/* ---------------------------------------------------------------- sources */

static const char s_user_noto[] =
	"family = Noto Sans SC\n" FILE_(0, "U500.ttf", 500, false, "Hans");
static const char s_user_inst[] =
	"family = Instrument Sans\n" FILE_(0, "U400.ttf", 400, false, "Latn");
static const char s_face_inst[] =
	"family = Instrument Sans\n" FILE_(0, "F600.ttf", 600, false, "Latn");

/* face, then /user, then /sys, a family replaced as a whole */
static void test_sources(void)
{
	struct fixture *f = system_fixture();
	struct fonts_catalog *c;
	struct fonts_result r;

	/* Move /sys to the third source */
	memmove(&f->families[2], &f->families[0], sizeof(f->families[0]));
	f->family_count[2] = f->family_count[0];
	f->stack[2] = f->stack[0];
	f->styles[2] = f->styles[0];
	f->dir[2] = "S:fonts";
	f->family_count[0] = f->family_count[1] = 0;
	f->stack[0] = f->styles[0] = (struct fonts_text){ 0 };
	f->dir[0] = "S:faces/f/fonts";
	f->dir[1] = "U:fonts";
	f->source_count = 3;
	add_family(f, 1, "noto-sans-sc", "U:fonts/noto-sans-sc/family.txt", s_user_noto);
	add_family(f, 1, "instrument-sans", "U:fonts/instrument-sans/family.txt", s_user_inst);
	add_family(f, 0, "instrument-sans", "S:faces/f/fonts/instrument-sans/family.txt",
		   s_face_inst);
	f->revision = 42;
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(fonts_catalog_revision(c), 42);
	/* Noto Sans SC is /user's one file, not /sys's 400 merged in; Instrument Sans is the
	 * face's, not /user's 400 */
	CHECK_EQ(style(c, "zh", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, "U:fonts/noto-sans-sc/U500.ttf",
		   "S:faces/f/fonts/instrument-sans/F600.ttf");
	CHECK_EQ(style(c, "en", "numeral", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 26, "S:faces/f/fonts/instrument-sans/F600.ttf",
		   "U:fonts/noto-sans-sc/U500.ttf");
	/* /sys's other families are still there */
	CHECK_EQ(family(c, "en", "material-symbols", 500, 30, false, &r), FONTS_OK);
	CHECK_LIST(&r, 30, ICONS);
	fonts_catalog_destroy(c);

	/* /user's stack and styles replace /sys's as a whole, never merged */
	f->stack[1] = text("U:fonts/stack.txt", "default = Latn\nscript.Latn = instrument-sans\n");
	f->styles[1] = text("U:fonts/styles.txt", "body.weight = 600\nbody.size = 20\n");
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(style(c, "zh", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 20, "S:faces/f/fonts/instrument-sans/F600.ttf");
	/* zh names Hans, which /user's stack has no family for */
	CHECK_EQ(r.unmapped, 1u << FONTS_HANS);
	CHECK_EQ(r.line_height, 0);
	CHECK_EQ(style(c, "zh", "title", 0, &r), FONTS_STYLE);
	CHECK_EQ(r.count, 0);
	fonts_catalog_destroy(c);

	/* An invalid /user family is an error with its path and line, never /sys's instead */
	f->stack[1] = f->styles[1] = (struct fonts_text){ 0 };
	f->families[1][0].text = text("U:fonts/noto-sans-sc/family.txt",
				      "family = U\nfile.0 = U.ttf\nfile.0.weight = 5000\n");
	CHECK_FAILS(f, FONTS_VALUE, "U:fonts/noto-sans-sc/family.txt", 3);
}

/* An icon family stands alone and is never part of a text list */
static void test_symbols(void)
{
	static const char *const styles[] = { "title", "headline", "body", "numeral" };
	static const char *const langs[] = { "en", "zh", "ko" };
	struct fixture *f = system_fixture();
	struct fonts_catalog *c;
	struct fonts_result r;

	add_pack(f, "ko", "S:lang/ko.txt", "lang.scripts = Kore Latn\n");
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	for (size_t l = 0; l < 3; l++) {
		CHECK_EQ(family(c, langs[l], "material-symbols", 500, 54, false, &r), FONTS_OK);
		CHECK_LIST(&r, 54, ICONS);
		CHECK_EQ(family(c, langs[l], "material-symbols", 400, 25, true, &r), FONTS_OK);
		CHECK_LIST(&r, 25, ICONS);
		for (size_t s = 0; s < 4; s++) {
			CHECK_EQ(style(c, langs[l], styles[s], 0, &r), FONTS_OK);
			for (unsigned int i = 0; i < r.count; i++)
				CHECK(strcmp(r.faces[i].path, ICONS) != 0);
		}
	}
	/* Korean has no family: logged by the caller, and the list goes on without it */
	CHECK_EQ(style(c, "ko", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, I400, N400);
	CHECK_EQ(r.unmapped, 1u << FONTS_KORE);
	fonts_catalog_destroy(c);
}

/*
 * Zsye, emoji, is a supported script: in the default order and in lang.scripts it is skipped as
 * any script without a family, which it cannot have yet (see s_bad); codes outside the set are
 * still rejected (s_bad).
 */
static void test_emoji_script(void)
{
	struct fixture *f = system_fixture();
	struct fonts_catalog *c;
	struct fonts_result r;

	f->stack[0] = text("S:fonts/stack.txt", "default = Latn Zsye Hans\n"
						"script.Latn = instrument-sans\n"
						"script.Hans = noto-sans-sc\n"
						"script.Zsym = material-symbols\n");
	add_pack(f, "ja", "S:lang/ja.txt", "lang.scripts = Zsye Hans\n");
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	/* In the default order: passed over, nothing to report */
	CHECK_EQ(style(c, "en", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, I400, N400);
	CHECK_EQ(r.unmapped, 0);
	/* In lang.scripts: passed over, and reported to the caller */
	CHECK_EQ(style(c, "ja", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, N400, I400);
	CHECK_EQ(r.unmapped, 1u << FONTS_ZSYE);
	CHECK_EQ(family(c, "ja", "pair", 400, 20, false, &r), FONTS_OK);
	CHECK_LIST(&r, 20, P400, N400, I400);
	CHECK_EQ(r.unmapped, 1u << FONTS_ZSYE);
	CHECK_STR(fonts_script_code(FONTS_ZSYE), "Zsye");
	fonts_catalog_destroy(c);
	CHECK_EQ(test_alloc_live(), 0);
}

/* A language's settings for a style */
static void test_overrides(void)
{
	struct fonts_catalog *c = build(system_fixture(), NULL);
	struct fonts_result r;

	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(style(c, "en", "body", 0, &r), FONTS_OK);
	CHECK_EQ(r.line_height, 36);
	CHECK_EQ(r.letter_spacing, 0);
	CHECK_EQ(style(c, "zh", "body", 0, &r), FONTS_OK);
	CHECK_EQ(r.line_height, 38);
	CHECK_EQ(r.letter_spacing, 1);
	CHECK_LIST(&r, 24, N400, I400);
	CHECK_EQ(style(c, "fr", "body", 0, &r), FONTS_OK);
	CHECK_EQ(r.line_height, 36);
	/* zh.title.weight = 500 */
	CHECK_EQ(style(c, "en", "title", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 30, I600, N600);
	CHECK_EQ(style(c, "zh", "title", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 30, N500, I550);
	fonts_catalog_destroy(c);
}

/*
 * A pack's other lines are not the catalog's: a section, lines that are not pairs, a line longer
 * than FONTS_LINE, one with a NUL byte
 */
static void test_packs(void)
{
	static const char head[] = "not a pair\n= nothing\nlong = ";
	static const char tail[] =
		"\nnul = a\0b\nlang.scripts = Hans\n[option.0]\nlang.scripts = Arab\n";
	static char pack[sizeof(head) + FONTS_LINE + sizeof(tail)];
	struct fixture *f = system_fixture();
	struct fonts_catalog *c;
	struct fonts_result r;
	size_t n = sizeof(head) - 1;

	memcpy(pack, head, n);
	memset(pack + n, 'x', FONTS_LINE);
	n += FONTS_LINE;
	memcpy(pack + n, tail, sizeof(tail) - 1);
	n += sizeof(tail) - 1;
	f->packs[0].text = (struct fonts_text){ "S:lang/en.txt", pack, n };
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(style(c, "en", "body", 0, &r), FONTS_OK);
	CHECK_LIST(&r, 24, N400, I400);
	fonts_catalog_destroy(c);
}

/* ---------------------------------------------------------------- failures */

enum slot {
	INST,
	NOTO,
	STACK,
	STYLES,
	PACK
};

static const char *const s_slot_path[] = {
	[INST] = "S:fonts/instrument-sans/family.txt",
	[NOTO] = "S:fonts/noto-sans-sc/family.txt",
	[STACK] = "S:fonts/stack.txt",
	[STYLES] = "S:fonts/styles.txt",
	[PACK] = "S:lang/en.txt",
};

#define ONE FILE_(0, "A.ttf", 400, false, "Latn")

static const struct bad {
	const char *what;
	enum slot slot;
	const char *text;
	enum fonts_error error;
	uint32_t line;
} s_bad[] = {
	{ "a line without =", INST, "family = A\nfile.0 A.ttf\n", FONTS_SYNTAX, 2 },
	{ "a key without a name", INST, "family = A\n = A.ttf\n", FONTS_SYNTAX, 2 },
	{ "a section", INST, "family = A\n[file]\n", FONTS_SYNTAX, 2 },
	{ "an unknown key", INST, "family = A\n" ONE "file.0.colour = red\n", FONTS_KEY, 10 },
	/* Code point ranges stay in the build's coverage.txt, never on /sys */
	{ "code point ranges", INST, "family = A\n" ONE "file.0.ranges = 0020-007E\n", FONTS_KEY,
	  10 },
	{ "an unknown top key", INST, "family = A\nfoundry = x\n", FONTS_KEY, 2 },
	{ "a file number with a zero", INST, "family = A\nfile.01 = A.ttf\n", FONTS_KEY, 2 },
	{ "family twice", INST, "family = A\nfamily = B\n", FONTS_DUPLICATE, 2 },
	{ "a duplicate file", INST, "family = A\n" ONE FILE_(1, "A.ttf", 600, false, "Latn"),
	  FONTS_DUPLICATE, 10 },
	{ "two files of one weight", INST, "family = A\n" ONE FILE_(1, "B.ttf", 400, false, "Latn"),
	  FONTS_DUPLICATE, 10 },
	{ "a property twice", INST, "family = A\n" ONE "file.0.weight = 500\n", FONTS_DUPLICATE,
	  10 },
	{ "weight 50", INST, "family = A\nfile.0 = A.ttf\nfile.0.weight = 50\n", FONTS_VALUE, 3 },
	{ "weight 950", INST, "family = A\nfile.0 = A.ttf\nfile.0.weight = 950\n", FONTS_VALUE, 3 },
	{ "weight 99", INST, "family = A\nfile.0 = A.ttf\nfile.0.weight = 99\n", FONTS_VALUE, 3 },
	{ "a weight in words", INST, "family = A\nfile.0 = A.ttf\nfile.0.weight = bold\n",
	  FONTS_VALUE, 3 },
	{ "a file in another directory", INST, "family = A\nfile.0 = ../A.ttf\n", FONTS_VALUE, 2 },
	{ "a file that is not .ttf", INST, "family = A\nfile.0 = A.otf\n", FONTS_VALUE, 2 },
	{ "an empty display name", INST, "family =\n", FONTS_VALUE, 1 },
	{ "tnum in words", INST, "family = A\nfile.0 = A.ttf\nfile.0.tnum = yes\n", FONTS_VALUE,
	  3 },
	{ "unitsPerEm 8", INST, "family = A\nfile.0 = A.ttf\nfile.0.unitsPerEm = 8\n", FONTS_VALUE,
	  3 },
	{ "an unsupported script", INST, "family = A\nfile.0 = A.ttf\nfile.0.scripts = Arab\n",
	  FONTS_SCRIPT, 3 },
	{ "a script twice", INST, "family = A\nfile.0 = A.ttf\nfile.0.scripts = Latn Latn\n",
	  FONTS_DUPLICATE, 3 },
	{ "file.8", INST, "family = A\nfile.8 = A.ttf\n", FONTS_LIMIT, 2 },
	{ "a file without metrics", INST, "family = A\nfile.0 = A.ttf\nfile.0.weight = 400\n",
	  FONTS_MISSING, 2 },
	{ "properties of a file never named", INST,
	  "family = A\nfile.0.weight = 400\nfile.0.tnum = false\n", FONTS_MISSING, 2 },
	{ "no display name", INST, ONE, FONTS_MISSING, 0 },
	{ "no file", INST, "family = A\n", FONTS_MISSING, 0 },

	{ "a missing family", STACK,
	  "default = Latn\nscript.Latn = instrument-sans\n"
	  "script.Kore = nanum-gothic\n",
	  FONTS_FAMILY, 3 },
	{ "an unsupported script", STACK, "default = Latn\nscript.Arab = noto-sans-sc\n",
	  FONTS_SCRIPT, 2 },
	{ "emoji, not yet supported", STACK, "default = Latn\nscript.Zsye = material-symbols\n",
	  FONTS_SCRIPT, 2 },
	{ "icons for text", STACK, "default = Latn\nscript.Latn = material-symbols\n", FONTS_SCRIPT,
	  2 },
	{ "text for icons", STACK, "default = Latn\nscript.Zsym = noto-sans-sc\n", FONTS_SCRIPT,
	  2 },
	{ "Zsym in the default order", STACK, "default = Latn Zsym\n", FONTS_SCRIPT, 1 },
	{ "an unknown script in the default order", STACK, "default = Latn Thai\n", FONTS_SCRIPT,
	  1 },
	{ "no default order", STACK, "script.Latn = instrument-sans\n", FONTS_MISSING, 0 },
	{ "the default order twice", STACK, "default = Latn\ndefault = Hans\n", FONTS_DUPLICATE,
	  2 },
	{ "a script twice", STACK,
	  "default = Latn\nscript.Latn = instrument-sans\n"
	  "script.Latn = noto-sans-sc\n",
	  FONTS_DUPLICATE, 3 },
	{ "an unknown key", STACK, "default = Latn\nfallback = noto-sans-sc\n", FONTS_KEY, 2 },

	{ "a style without size", STYLES, "body.weight = 400\nbody.lineHeight = 30\n",
	  FONTS_MISSING, 1 },
	{ "an unknown setting", STYLES, "body.weight = 400\nbody.size = 24\nbody.color = red\n",
	  FONTS_KEY, 3 },
	{ "a style weight of 1000", STYLES, "body.weight = 1000\nbody.size = 24\n", FONTS_VALUE,
	  1 },
	{ "size 0", STYLES, "body.weight = 400\nbody.size = 0\n", FONTS_VALUE, 2 },
	{ "a language's setting of an unknown style", STYLES,
	  "body.weight = 400\nbody.size = 24\nzh.caption.lineHeight = 30\n", FONTS_STYLE, 3 },
	{ "four parts", STYLES, "body.weight = 400\nbody.size = 24\nzh.body.line.height = 3\n",
	  FONTS_KEY, 3 },
	{ "one part", STYLES, "body = 400\n", FONTS_KEY, 1 },
	{ "a setting twice", STYLES, "body.weight = 400\nbody.weight = 500\n", FONTS_DUPLICATE, 2 },
	{ "a language's setting twice", STYLES,
	  "body.weight = 400\nbody.size = 24\nzh.body.size = 20\nzh.body.size = 21\n",
	  FONTS_DUPLICATE, 4 },
	{ "a style name in capitals", STYLES, "Body.weight = 400\n", FONTS_KEY, 1 },
	{ "a language code in capitals", STYLES,
	  "body.weight = 400\nbody.size = 24\n"
	  "ZH.body.size = 20\n",
	  FONTS_KEY, 3 },
	{ "letter spacing of 100", STYLES,
	  "body.weight = 400\nbody.size = 24\nbody.letterSpacing = 100\n", FONTS_VALUE, 3 },

	{ "an unsupported script", PACK, "lang.name = x\nlang.scripts = Arab\n", FONTS_SCRIPT, 2 },
	{ "icons as a language's script", PACK, "lang.scripts = Latn Zsym\n", FONTS_SCRIPT, 1 },
	{ "lang.scripts twice", PACK, "lang.scripts = Latn\nlang.scripts = Latn\n", FONTS_DUPLICATE,
	  2 },
	{ "a script twice", PACK, "lang.scripts = Latn Latn\n", FONTS_DUPLICATE, 1 },
};

static void test_bad_inputs(void)
{
	for (size_t i = 0; i < sizeof(s_bad) / sizeof(*s_bad); i++) {
		const struct bad *b = &s_bad[i];
		struct fixture *f = system_fixture();
		int before = test_failures;

		switch (b->slot) {
		case INST:
		case NOTO:
			f->families[0][b->slot].text = text(s_slot_path[b->slot], b->text);
			break;
		case STACK:
			f->stack[0] = text(s_slot_path[STACK], b->text);
			break;
		case STYLES:
			f->styles[0] = text(s_slot_path[STYLES], b->text);
			break;
		case PACK:
			f->packs[0].text = text(s_slot_path[PACK], b->text);
			break;
		}
		CHECK_FAILS(f, b->error, s_slot_path[b->slot], b->line);
		if (test_failures != before)
			printf("    (%s)\n", b->what);
	}
}

/* Failures of the input as a whole */
static void test_bad_sets(void)
{
	static const char nul[] = "family = A\nfile.0 = A\0.ttf\n";
	struct fixture *f;

	/* No stack.txt or styles.txt anywhere */
	f = system_fixture();
	f->stack[0] = (struct fonts_text){ 0 };
	CHECK_FAILS(f, FONTS_MISSING, NULL, 0);
	f = system_fixture();
	f->styles[0] = (struct fonts_text){ 0 };
	CHECK_FAILS(f, FONTS_MISSING, NULL, 0);
	/* A family id twice in one source */
	f = system_fixture();
	add_family(f, 0, "pair", "S:fonts/pair2/family.txt", s_pair);
	CHECK_FAILS(f, FONTS_DUPLICATE, "S:fonts/pair2/family.txt", 0);
	/* A family id that is not a directory name */
	f = system_fixture();
	f->families[0][3].id = "Pair";
	CHECK_FAILS(f, FONTS_VALUE, "S:fonts/pair/family.txt", 0);
	/* A language twice, and a language code that is not one */
	f = system_fixture();
	add_pack(f, "en", "S:lang/en2.txt", "lang.scripts = Latn\n");
	CHECK_FAILS(f, FONTS_DUPLICATE, "S:lang/en2.txt", 0);
	f = system_fixture();
	f->packs[1].lang = "chinese";
	CHECK_FAILS(f, FONTS_VALUE, "S:lang/zh.txt", 0);
	/* A NUL byte */
	f = system_fixture();
	f->families[0][3].text =
		(struct fonts_text){ "S:fonts/pair/family.txt", nul, sizeof(nul) - 1 };
	CHECK_FAILS(f, FONTS_SYNTAX, "S:fonts/pair/family.txt", 2);
}

/* Every limit, crossed by one */
static void test_limits(void)
{
	static char ids[FONTS_FAMILIES + 1][12];
	static char langs[FONTS_PACKS + 1][4];
	static char styles[FONTS_STYLES * 40 + 64];
	static char overrides[FONTS_OVERRIDES * 40 + 64];
	static char dir[FONTS_PATH];
	struct fixture *f;
	char *big;
	size_t n;

	/* One family too many */
	f = system_fixture();
	f->family_count[0] = 0;
	for (unsigned int i = 0; i <= FONTS_FAMILIES; i++) {
		snprintf(ids[i], sizeof(ids[i]), "f%u", i);
		add_family(f, 0, ids[i], i == FONTS_FAMILIES ? "S:fonts/last/family.txt" : "x",
			   s_pair);
	}
	f->stack[0] = text("S:fonts/stack.txt", "default = Latn\nscript.Latn = f0\n");
	CHECK_FAILS(f, FONTS_LIMIT, "S:fonts/last/family.txt", 0);

	/* One style too many: the first line of the last */
	f = system_fixture();
	n = 0;
	for (unsigned int i = 0; i <= FONTS_STYLES; i++)
		n += snprintf(styles + n, sizeof(styles) - n, "s%u.weight = 400\ns%u.size = 9\n", i,
			      i);
	f->styles[0] = text("S:fonts/styles.txt", styles);
	CHECK_FAILS(f, FONTS_LIMIT, "S:fonts/styles.txt", 2 * FONTS_STYLES + 1);

	/* One language setting too many */
	f = system_fixture();
	n = snprintf(overrides, sizeof(overrides), "body.weight = 400\nbody.size = 24\n");
	for (unsigned int i = 0; i <= FONTS_OVERRIDES; i++)
		n += snprintf(overrides + n, sizeof(overrides) - n, "%c%c.body.size = 20\n",
			      'a' + i / 26, 'a' + i % 26);
	f->styles[0] = text("S:fonts/styles.txt", overrides);
	CHECK_FAILS(f, FONTS_LIMIT, "S:fonts/styles.txt", 3 + FONTS_OVERRIDES);

	/* One pack too many */
	f = system_fixture();
	f->pack_count = 0;
	for (unsigned int i = 0; i <= FONTS_PACKS; i++) {
		snprintf(langs[i], sizeof(langs[i]), "a%c", 'a' + i);
		add_pack(f, langs[i], i == FONTS_PACKS ? "S:lang/last.txt" : "x",
			 "lang.scripts = Latn\n");
	}
	CHECK_FAILS(f, FONTS_LIMIT, "S:lang/last.txt", 0);

	/* One source too many */
	f = system_fixture();
	f->source_count = FONTS_SOURCES + 1;
	for (unsigned int i = 1; i <= FONTS_SOURCES; i++)
		f->dir[i] = "U:fonts";
	CHECK_FAILS(f, FONTS_LIMIT, NULL, 0);

	/* A path one byte too long: dir, '/', "instrument-sans", '/', "I400.ttf" and the NUL;
	 * then two bytes shorter, which the longest, I400t.ttf, fits */
	f = system_fixture();
	n = FONTS_PATH - (1 + 15 + 1 + 8 + 1) + 1;
	memset(dir, 'd', n);
	dir[n] = '\0';
	f->dir[0] = dir;
	CHECK_FAILS(f, FONTS_LIMIT, "S:fonts/instrument-sans/family.txt", 2);
	dir[n - 2] = '\0';
	{
		struct fonts_catalog *c = build(f, NULL);

		CHECK(c != NULL);
		fonts_catalog_destroy(c);
	}

	/* A line one byte too long, and a file one byte too long */
	big = k_malloc(FONTS_TEXT + 2);
	CHECK(big != NULL);
	if (!big)
		return;
	f = system_fixture();
	memset(big, '#', FONTS_TEXT + 1);
	memcpy(big, "family = A\n", 11);
	big[11 + FONTS_LINE + 1] = '\n';
	f->families[0][3].text =
		(struct fonts_text){ "S:fonts/pair/family.txt", big, 12 + FONTS_LINE + 1 };
	CHECK_FAILS(f, FONTS_LIMIT, "S:fonts/pair/family.txt", 2);
	big[11 + FONTS_LINE] = '\n';
	f->families[0][3].text.len = 11 + FONTS_LINE + 1;
	CHECK_FAILS(f, FONTS_MISSING, "S:fonts/pair/family.txt", 0);
	for (size_t i = 0; i < FONTS_TEXT + 1; i += 64)
		big[i] = '\n';
	f->families[0][3].text.len = FONTS_TEXT + 1;
	CHECK_FAILS(f, FONTS_LIMIT, "S:fonts/pair/family.txt", 0);
	k_free(big);
}

/* A list longer than FONTS_LIST: seven text families, each a normal and a tnum file */
static void test_list_limit(void)
{
	static const char *const scripts[] = { "Latn", "Grek", "Cyrl", "Hans",
					       "Hant", "Jpan", "Kore" };
	static const char body[] = "family = T\n" FILE_(0, "A.ttf", 400, false, "Latn")
		FILE_(1, "B.ttf", 400, true, "Latn");
	static char ids[7][12];
	static char stack[512];
	struct fixture *f = system_fixture();
	struct fonts_diagnostic d;
	struct fonts_catalog *c;
	struct fonts_request q = {
		.lang = "en", .style = "numeral", .path = "page.xml", .line = 12
	};
	struct fonts_result r;
	size_t n;

	f->family_count[0] = 0;
	n = snprintf(stack, sizeof(stack), "default = Latn Grek Cyrl Hans Hant Jpan Kore\n");
	for (unsigned int i = 0; i < 7; i++) {
		snprintf(ids[i], sizeof(ids[i]), "t%u", i);
		add_family(f, 0, ids[i], "x", body);
		n += snprintf(stack + n, sizeof(stack) - n, "script.%s = %s\n", scripts[i], ids[i]);
	}
	f->stack[0] = text("S:fonts/stack.txt", stack);
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_LIMIT);
	CHECK_STR(d.path, "page.xml");
	CHECK_EQ(d.line, 12);
	CHECK_EQ(r.count, 0);
	/* Without tnum the seven fit */
	q.style = "body";
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_OK);
	CHECK_EQ(r.count, 7);
	fonts_catalog_destroy(c);
}

/* Failures of a request */
static void test_bad_requests(void)
{
	struct fixture *f = system_fixture();
	struct fonts_request q = { .lang = "en", .path = "S:system/x.xml", .line = 5 };
	struct fonts_diagnostic d;
	struct fonts_catalog *c;
	struct fonts_result r;

	add_family(f, 0, "only-tnum", "S:fonts/only-tnum/family.txt",
		   "family = T\n" FILE_(0, "T.ttf", 400, true, "Latn"));
	c = build(f, NULL);
	CHECK(c != NULL);
	if (!c)
		return;
	/* An unknown style or family is an error, never a default */
	q.style = "subtitle";
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_STYLE);
	CHECK_EQ(d.error, FONTS_STYLE);
	CHECK_STR(d.path, "S:system/x.xml");
	CHECK_EQ(d.line, 5);
	CHECK_EQ(r.count, 0);
	q.style = NULL;
	q.family = "helvetica";
	q.weight = 400;
	q.size = 20;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_FAMILY);
	CHECK_EQ(d.line, 5);
	/* Weights and sizes out of range */
	q.family = "pair";
	q.weight = 99;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_VALUE);
	q.weight = 901;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_VALUE);
	q.weight = 400;
	q.size = 0;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_VALUE);
	q.size = 513;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_VALUE);
	/* Neither a style nor a family */
	q.family = NULL;
	q.size = 20;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_VALUE);
	/* A family with only a tnum file, asked for normal figures, and no text after it: an
	 * icon-like family would need Zsym; this one is text, so the language's lists follow */
	q.family = "only-tnum";
	q.lang = "en";
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_OK);
	CHECK_LIST(&r, 20, I400, N400);
	q.tnum = true;
	CHECK_EQ(fonts_resolve(c, &q, &r, &d), FONTS_OK);
	CHECK_LIST(&r, 20, "S:fonts/only-tnum/T.ttf", I400T, I400, N400);
	CHECK_EQ(fonts_resolve(NULL, &q, &r, &d), FONTS_VALUE);
	fonts_catalog_destroy(c);
	CHECK_EQ(test_alloc_live(), 0);
}

/* Allocation failure at every step, nothing leaking */
static void test_memory(void)
{
	struct fonts_diagnostic d;
	struct fonts_catalog *c = NULL;
	int steps;

	for (steps = 0; steps < 16; steps++) {
		struct fixture *f = system_fixture();
		struct fonts_input in;

		for (size_t s = 0; s < f->source_count; s++)
			f->sources[s] = (struct fonts_source){ f->dir[s], f->families[s],
							       f->family_count[s], &f->stack[s],
							       &f->styles[s] };
		in = (struct fonts_input){ f->sources, f->source_count, f->packs, f->pack_count,
					   7 };
		test_alloc_reset();
		test_fail_at = steps;
		c = fonts_catalog_build(&in, &test_mem, &d);
		if (c)
			break;
		CHECK_EQ(d.error, FONTS_MEMORY);
		CHECK(d.path == NULL);
		CHECK_EQ(test_alloc_live(), 0);
	}
	/* The scratch block and the catalog: two steps, each failed once above */
	CHECK_EQ(steps, 2);
	CHECK(c != NULL);
	CHECK_EQ(test_alloc_live(), 1);
	CHECK_EQ(fonts_catalog_revision(c), 7);
	fonts_catalog_destroy(c);
	CHECK_EQ(test_alloc_live(), 0);
	/* No allocator, or one without free */
	{
		struct fonts_memory half = { test_mem.alloc, NULL };
		struct fonts_input in = { 0 };

		CHECK(fonts_catalog_build(&in, NULL, &d) == NULL);
		CHECK_EQ(d.error, FONTS_VALUE);
		CHECK(fonts_catalog_build(&in, &half, &d) == NULL);
		CHECK_EQ(d.error, FONTS_VALUE);
	}
	test_fail_at = -1;
}

void test_catalog(void)
{
	test_lists();
	test_weights();
	test_tnum();
	test_sources();
	test_symbols();
	test_emoji_script();
	test_overrides();
	test_packs();
	test_bad_inputs();
	test_bad_sets();
	test_limits();
	test_list_limit();
	test_bad_requests();
	test_memory();
	CHECK_STR(fonts_script_code(FONTS_HANS), "Hans");
	CHECK(fonts_script_code(FONTS_SCRIPTS) == NULL);
	CHECK_STR(fonts_message(FONTS_LIMIT), "font catalog limit exceeded");
}
