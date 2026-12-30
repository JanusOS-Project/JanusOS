// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system's font catalog as the build puts it on /sys: family.txt made by
 * tools/gen_font_family.py from assets/fonts/, stack.txt, styles.txt and the system packs'
 * lang.scripts. Every style resolves in English and Chinese to the design's lists.
 */
#include "harness.h"

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>

#define FAMILIES 3

static const char *const s_ids[FAMILIES] = { "instrument-sans", "noto-sans-sc",
					     "material-symbols" };

#define INST(f) "S:fonts/instrument-sans/InstrumentSans-" f ".ttf"
#define NOTO(w) "S:fonts/noto-sans-sc/NotoSansSC-w" w "-gb2312.ttf"

/* A whole file of /sys in a block of the heap, *len its length; NULL with a failure if not */
static char *slurp(const char *path, size_t *len)
{
	struct fs_dirent st;
	struct fs_file_t f;
	char *buf;
	ssize_t got;

	if (fs_stat(path, &st) || st.type != FS_DIR_ENTRY_FILE) {
		printf("  FAIL cannot find %s\n", path);
		test_failures++;
		return NULL;
	}
	buf = k_malloc(st.size + 1);
	fs_file_t_init(&f);
	if (!buf || fs_open(&f, path, FS_O_READ)) {
		printf("  FAIL cannot read %s\n", path);
		test_failures++;
		k_free(buf);
		return NULL;
	}
	got = fs_read(&f, buf, st.size);
	fs_close(&f);
	if (got != (ssize_t)st.size) {
		printf("  FAIL short read of %s\n", path);
		test_failures++;
		k_free(buf);
		return NULL;
	}
	*len = st.size;
	return buf;
}

static void resolve(const struct fonts_catalog *c, const char *lang, const char *style,
		    struct fonts_result *r)
{
	struct fonts_request q = { .lang = lang, .style = style, .path = "test", .line = 1 };

	CHECK_EQ(fonts_resolve(c, &q, r, NULL), FONTS_OK);
	CHECK_EQ(r->unmapped, 0);
}

static void check(const struct fonts_catalog *c)
{
	struct fonts_request q = { .lang = "zh", .path = "test", .line = 1 };
	struct fonts_result r;

	CHECK_EQ(fonts_style_count(c), 10);
	/* The design's table: text and tabular lists of English and Chinese */
	resolve(c, "en", "body", &r);
	CHECK_LIST(&r, 24, INST("w400"), NOTO("400"));
	resolve(c, "zh", "body", &r);
	CHECK_LIST(&r, 24, NOTO("400"), INST("w400"));
	resolve(c, "en", "numeral", &r);
	CHECK_LIST(&r, 26, INST("w600-tnum"), INST("w600"), NOTO("600"));
	resolve(c, "zh", "numeral", &r);
	CHECK_LIST(&r, 26, INST("w600-tnum"), NOTO("600"), INST("w600"));
	/* The other styles at their weights and sizes */
	resolve(c, "en", "title", &r);
	CHECK_LIST(&r, 30, INST("w600"), NOTO("600"));
	resolve(c, "zh", "headline", &r);
	CHECK_LIST(&r, 28, NOTO("500"), INST("w550"));
	resolve(c, "en", "headline", &r);
	CHECK_LIST(&r, 28, INST("w550"), NOTO("500"));
	resolve(c, "en", "button", &r);
	CHECK_LIST(&r, 25, INST("w600"), NOTO("600"));
	resolve(c, "zh", "footnote", &r);
	CHECK_LIST(&r, 19, NOTO("400"), INST("w400"));
	resolve(c, "en", "caption", &r);
	CHECK_LIST(&r, 16, INST("w400"), NOTO("400"));
	resolve(c, "zh", "numeralSmall", &r);
	CHECK_LIST(&r, 18, INST("w400-tnum"), NOTO("400"), INST("w400"));
	resolve(c, "zh", "numeralMedium", &r);
	CHECK_LIST(&r, 36, INST("w600-tnum"), NOTO("600"), INST("w600"));
	resolve(c, "en", "numeralLarge", &r);
	CHECK_LIST(&r, 52, INST("w600-tnum"), INST("w600"), NOTO("600"));
	/* No style has a minimum line height yet */
	for (size_t i = 0; i < fonts_style_count(c); i++) {
		resolve(c, "zh", fonts_style_name(c, i), &r);
		CHECK_EQ(r.line_height, 0);
	}
	/* The icon font alone */
	q.family = "material-symbols";
	q.weight = 500;
	q.size = 54;
	CHECK_EQ(fonts_resolve(c, &q, &r, NULL), FONTS_OK);
	CHECK_LIST(&r, 54, "S:fonts/material-symbols/MaterialSymbolsRounded-janus.ttf");
	/* A face's time: Instrument Sans 600 tabular, then the language's */
	q.family = "instrument-sans";
	q.weight = 600;
	q.size = 136;
	q.tnum = true;
	CHECK_EQ(fonts_resolve(c, &q, &r, NULL), FONTS_OK);
	CHECK_LIST(&r, 136, INST("w600-tnum"), INST("w600"), NOTO("600"));
}

void test_system(void)
{
	char path[64];
	char *bufs[FAMILIES + 4] = { 0 };
	size_t lens[FAMILIES + 4] = { 0 };
	static char paths[FAMILIES][64];
	struct fonts_family_text fams[FAMILIES];
	struct fonts_text stack, styles;
	struct fonts_pack packs[2];
	struct fonts_source src;
	struct fonts_input in;
	struct fonts_diagnostic d;
	struct fonts_catalog *c;
	bool ok = true;

	for (size_t i = 0; i < FAMILIES; i++) {
		snprintf(path, sizeof(path), "/sys/fonts/%s/family.txt", s_ids[i]);
		snprintf(paths[i], sizeof(paths[i]), "S:fonts/%s/family.txt", s_ids[i]);
		bufs[i] = slurp(path, &lens[i]);
		fams[i] = (struct fonts_family_text){ s_ids[i], { paths[i], bufs[i], lens[i] } };
	}
	bufs[FAMILIES] = slurp("/sys/fonts/stack.txt", &lens[FAMILIES]);
	bufs[FAMILIES + 1] = slurp("/sys/fonts/styles.txt", &lens[FAMILIES + 1]);
	bufs[FAMILIES + 2] = slurp("/sys/lang/en.txt", &lens[FAMILIES + 2]);
	bufs[FAMILIES + 3] = slurp("/sys/lang/zh.txt", &lens[FAMILIES + 3]);
	for (size_t i = 0; i < FAMILIES + 4; i++)
		ok = ok && bufs[i];
	if (!ok)
		goto out;
	stack = (struct fonts_text){ "S:fonts/stack.txt", bufs[FAMILIES], lens[FAMILIES] };
	styles =
		(struct fonts_text){ "S:fonts/styles.txt", bufs[FAMILIES + 1], lens[FAMILIES + 1] };
	packs[0] =
		(struct fonts_pack){ "en",
				     { "S:lang/en.txt", bufs[FAMILIES + 2], lens[FAMILIES + 2] } };
	packs[1] =
		(struct fonts_pack){ "zh",
				     { "S:lang/zh.txt", bufs[FAMILIES + 3], lens[FAMILIES + 3] } };
	src = (struct fonts_source){ "S:fonts", fams, FAMILIES, &stack, &styles };
	in = (struct fonts_input){ &src, 1, packs, 2, 1 };
	test_alloc_reset();
	c = fonts_catalog_build(&in, &test_mem, &d);
	if (!c) {
		printf("  FAIL the system's catalog: %s at %s:%u\n", fonts_message(d.error),
		       d.path ? d.path : "(none)", d.line);
		test_failures++;
		goto out;
	}
	/* What the worker stages for each family: no code points, under 1 KiB whatever the number
	 * of glyphs (Noto Sans SC has 7,731) */
	for (size_t i = 0; i < FAMILIES; i++) {
		printf("  %s: %u bytes\n", paths[i], (unsigned int)lens[i]);
		CHECK(lens[i] < 1024);
	}
	check(c);
	fonts_catalog_destroy(c);
	CHECK_EQ(test_alloc_live(), 0);
out:
	for (size_t i = 0; i < FAMILIES + 4; i++)
		k_free(bufs[i]);
}
