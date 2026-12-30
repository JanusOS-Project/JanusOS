// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Language packs, plurals, the order entries are looked up in, and the language following
 * settings/locale.language.
 */
#include "harness.h"

#include "gui/text.h"
#include "loader/loader.h"
#include "text/text.h"

static lv_subject_t *s_lang;
static char s_lang_buf[2][8];

static void test_pack(void)
{
	struct lang_pack *p = lang_pack_parse("x = 1\n"
					      "a = first\n"
					      "# a comment\n"
					      "a = second\n"
					      "m = {n} more\n");

	CHECK(p != NULL);
	if (p == NULL)
		return;
	/* A key given twice keeps its last value, and is there once */
	CHECK_STR(lang_pack_get(p, "a"), "second");
	CHECK_STR(lang_pack_get(p, "x"), "1");
	CHECK_STR(lang_pack_get(p, "m"), "{n} more");
	CHECK(lang_pack_get(p, "nope") == NULL);
	CHECK_EQ(p->n, 3);
	lang_pack_free(p);

	/* A broken line costs only itself */
	p = lang_pack_load("S:test/bad.txt");
	CHECK(p != NULL);
	if (p) {
		CHECK_STR(lang_pack_get(p, "bad.before"), "before");
		CHECK_STR(lang_pack_get(p, "bad.after"), "after");
		CHECK_EQ(p->n, 2);
		lang_pack_free(p);
	}
	CHECK(lang_pack_load("S:test/none.txt") == NULL);

	CHECK_STR(lang_plural("zh", 1), "other");
	CHECK_STR(lang_plural("en", 1), "one");
	CHECK_STR(lang_plural("en", 0), "other");
	CHECK_STR(lang_plural("en", 2), "other");
	CHECK_STR(lang_plural("fr", 0), "one");
}

/* The watch face's pack, then English: the system's are not there yet */
static void test_order(void)
{
	text_set_face_dir("S:test/face/");
	text_set_language("zh");
	CHECK_STR(text_language(), "zh");
	CHECK_STR(gui_tr("face.title"), "测试表盘");
	/* Chinese lacks it: English, the fallback, has it */
	CHECK_STR(gui_tr("face.only_en"), "only in English");
	/* Nobody has it: the key itself */
	CHECK_STR(gui_tr("no.such.key"), "no.such.key");
	CHECK(text_lookup("no.such.key") == NULL);

	/* A language without any pack is all English */
	text_set_language("fr");
	CHECK_STR(gui_tr("face.title"), "Test face");
	/* An empty language keeps the one there is */
	text_set_language("");
	CHECK_STR(text_language(), "fr");

	text_set_face_dir(NULL);
	text_set_language("en");
	CHECK_STR(gui_tr("face.title"), "face.title");
}

/* A picture's owner draws it again as it is told, in the new language already */
static void on_change(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(o);
	LV_UNUSED(s);
	CHECK_STR(gui_tr("lang.name"), strcmp(text_language(), "zh") ? "English" : "简体中文");
}

/* settings/locale.language decides, once there is such a subject */
static void test_setting(void)
{
	lv_subject_t *v = text_version(), *changes = gui_language_changes();
	lv_observer_t *o = lv_subject_add_observer(changes, on_change, NULL);
	int32_t before, count = lv_subject_get_int(changes);

	s_lang = lv_subject_create(LV_SUBJECT_TYPE_STRING);
	CHECK(s_lang != NULL);
	lv_subject_set_string_buffer_static(s_lang, s_lang_buf[0], s_lang_buf[1],
					    sizeof(s_lang_buf[0]));
	CHECK_EQ(loader_subject(NULL, "settings/locale.language", s_lang), 0);
	text_init();
	/* Not delivered yet: the language stays */
	CHECK_STR(text_language(), "en");

	CHECK_EQ(lv_subject_get_int(changes), count);

	before = lv_subject_get_int(v);
	lv_subject_set_string(s_lang, "zh");
	CHECK_STR(text_language(), "zh");
	/* Bound labels learn of it from the version */
	CHECK(lv_subject_get_int(v) != before);
	CHECK_EQ(lv_subject_get_int(changes), count + 1);
	/* The same again, or other packs of a face's, is no change of the language */
	text_set_language("zh");
	text_set_face_dir("S:test/face/");
	text_set_face_dir(NULL);
	CHECK_EQ(lv_subject_get_int(changes), count + 1);

	lv_subject_set_string(s_lang, "en");
	CHECK_STR(text_language(), "en");
	CHECK_EQ(lv_subject_get_int(changes), count + 2);
	lv_observer_remove(o);
}

void test_lang(void)
{
	test_pack();
	test_order();
	test_setting();
}
