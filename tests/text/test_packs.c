// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system's language packs on /sys: where they come in the lookup order, and that every
 * word is in every language on its own, English being the fallback would hide a word another
 * language lacks; and the list of them the build makes for the pages, lang/index.txt.
 */
#include "harness.h"

#include "gui/text.h"
#include "resources/path.h"
#include "text/text.h"

#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

/* The languages /sys has packs of, English first */
static const char *const s_langs[] = { "en", "zh" };

/* The system's pack of a language; NULL with a failure if there is none */
static struct lang_pack *load(const char *lang)
{
	char path[32];
	struct lang_pack *p;

	lv_snprintf(path, sizeof(path), "S:lang/%s.txt", lang);
	p = lang_pack_load(path);
	if (p == NULL) {
		printf("  FAIL cannot read %s\n", path);
		test_failures++;
	}
	return p;
}

/*
 * Whether a pack has key: a plural form, "<key>.one", may be missing where the language has
 * none, as Chinese has only "<key>.other"
 */
static bool has(const struct lang_pack *p, const char *key)
{
	size_t n = strlen(key);
	char other[64];

	if (lang_pack_get(p, key) != NULL)
		return true;
	if (n < 4 || strcmp(key + n - 4, ".one") != 0 || n - 4 + sizeof(".other") > sizeof(other))
		return false;
	lv_snprintf(other, sizeof(other), "%.*s.other", (int)(n - 4), key);
	return lang_pack_get(p, other) != NULL;
}

static void test_complete(void)
{
	struct lang_pack *packs[2];

	for (size_t i = 0; i < 2; i++)
		packs[i] = load(s_langs[i]);
	if (packs[0] == NULL || packs[1] == NULL)
		goto out;
	/* Not finding a dozen would mean the packs are not what they should be */
	CHECK(packs[0]->n > 12);
	for (size_t i = 0; i < 2; i++) {
		const struct lang_pack *p = packs[i];

		for (size_t k = 0; k < p->n; k++) {
			for (size_t j = 0; j < 2; j++) {
				if (j == i || has(packs[j], p->e[k].key))
					continue;
				printf("  FAIL \"%s\" of %s is not in %s\n", p->e[k].key,
				       s_langs[i], s_langs[j]);
				test_failures++;
			}
		}
	}
out:
	for (size_t i = 0; i < 2; i++)
		lang_pack_free(packs[i]);
}

/* The watch face's words first, then the system's, then English */
static void test_order(void)
{
	text_set_face_dir("S:test/face/");
	text_set_language("zh");
	CHECK_STR(gui_tr("weekday.2"), "星期二");
	CHECK_STR(gui_tr("weekday.3"), "周三");
	CHECK_STR(gui_tr("lang.name"), "简体中文");
	/* Chinese has no singular: English, the fallback, has */
	CHECK_STR(gui_tr("ago.minutes.one"), "1 minute ago");
	CHECK_STR(gui_tr("face.only_en"), "only in English");

	text_set_language("en");
	CHECK_STR(gui_tr("weekday.2"), "Tuesday");
	CHECK_STR(gui_tr("weekday.3"), "Wed");

	text_set_face_dir(NULL);
	CHECK_STR(gui_tr("weekday.2"), "Tue");
	text_set_language("zh");
	CHECK_STR(gui_tr("weekday.2"), "周二");
	/* A language /sys has no pack of is English */
	text_set_language("fr");
	CHECK_STR(gui_tr("weekday.2"), "Tue");
	text_set_language("en");
}

static bool write_user_file(const char *path, const char *text)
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

static void test_user_override(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	const struct flash_area *fa;
	int rc;

	text_set_face_dir(NULL);
	text_set_language("en");
	CHECK_STR(gui_tr("weekday.2"), "Tue");

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/lang"), 0);
	CHECK(write_user_file("/user/lang/en.txt", "weekday.2 = UserTue\n"));

	resource_changed();
	text_set_language("zh");
	text_set_language("en");
	CHECK_STR(gui_tr("weekday.2"), "UserTue");

	CHECK_EQ(fs_unlink("/user/lang/en.txt"), 0);
	CHECK_EQ(fs_unlink("/user/lang"), 0);
	CHECK_EQ(fs_unmount(mp), 0);

	resource_changed();
	text_set_language("zh");
	text_set_language("en");
	CHECK_STR(gui_tr("weekday.2"), "Tue");
}

/* One item a pack, by code, with the name the language has for itself: what a Repeat shows */
static void test_index(void)
{
	char want[128] = "# fields: code name\n";
	char *index = text_read_file("S:lang/index.txt", NULL);

	for (size_t i = 0; i < ARRAY_SIZE(s_langs); i++) {
		struct lang_pack *p = load(s_langs[i]);
		const char *name = p ? lang_pack_get(p, "lang.name") : NULL;
		size_t n = strlen(want);

		CHECK(name != NULL);
		lv_snprintf(want + n, sizeof(want) - n, "%s\t%s\n", s_langs[i], name ? name : "");
		lang_pack_free(p);
	}
	CHECK(index != NULL);
	if (index)
		CHECK_STR(index, want);
	lv_free(index);
}

void test_packs(void)
{
	test_complete();
	test_index();
	test_order();
	test_user_override();
}
