// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: a build that does not read the resources of /user, as a release
 * (resource_overrides()). What another build left there, each of which fails its reader in a build
 * that does (test_sys.c, test_source.c), makes no difference to any of them, and stays.
 */
#include "harness.h"

#include "gui/preload.h"
#include "resources/path.h"
#include "zephyr/font_catalog.h"

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#define PAGE   "apps/tapp/main.xml"
#define STAR   "images/test/img_star.bin"
#define FAMILY "fonts/instrument-sans"
/* A family of the face's own, on /sys too */
#define FACE "fontface"
#define OWN  "faces/" FACE "/fonts/instrument-sans"

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

static const char s_old_page[] = "<Page version='1'/>\n";
static const char s_bad_family[] = "family = Bad\nfile.0 = Bad.ttf\nfile.0.weight = abc\n";

static void put(const char *path, const char *text)
{
	struct fs_file_t f;

	fs_file_t_init(&f);
	CHECK_EQ(fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC), 0);
	CHECK_EQ(fs_write(&f, text, strlen(text)), (ssize_t)strlen(text));
	CHECK_EQ(fs_close(&f), 0);
}

/* Whether the file at path holds text and nothing else */
static bool holds(const char *path, const char *text)
{
	char buf[128];
	struct fs_file_t f;
	ssize_t n;

	fs_file_t_init(&f);
	if (fs_open(&f, path, FS_O_READ) != 0)
		return false;
	n = fs_read(&f, buf, sizeof(buf));
	fs_close(&f);
	return n == (ssize_t)strlen(text) && !memcmp(buf, text, n);
}

/* What another build left: a page of an old version, a directory where an image is, a face and an
 * app /sys does not have, a family without its description, and descriptions that do not parse */
static void leave_files(void)
{
	static const char *const dirs[] = {
		"/user/apps",
		"/user/apps/tapp",
		"/user/apps/old-app",
		"/user/images",
		"/user/images/test",
		"/user/" STAR,
		"/user/faces",
		"/user/faces/old-face",
		"/user/faces/" FACE,
		"/user/faces/" FACE "/fonts",
		"/user/" OWN,
		"/user/fonts",
		"/user/fonts/no-family",
		"/user/" FAMILY,
	};

	for (size_t i = 0; i < ARRAY_SIZE(dirs); i++)
		CHECK_EQ(fs_mkdir(dirs[i]), 0);
	put("/user/" PAGE, s_old_page);
	put("/user/" FAMILY "/family.txt", s_bad_family);
	put("/user/" OWN "/family.txt", s_bad_family);
	put("/user/fonts/stack.txt", "default\n");
	resource_changed();
}

/* Drive S: opens /sys's file, whatever /user has at its path */
static void check_open(const char *path)
{
	struct fs_dirent st;
	uint32_t size = 0;
	char full[64];
	lv_fs_file_t f;

	snprintf(full, sizeof(full), "/sys/%s", path);
	CHECK_EQ(fs_stat(full, &st), 0);
	snprintf(full, sizeof(full), "S:%s", path);
	if (lv_fs_open(&f, full, LV_FS_MODE_RD) != LV_FS_RES_OK) {
		CHECK(false);
		return;
	}
	CHECK_EQ(lv_fs_seek(&f, 0, LV_FS_SEEK_END), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_tell(&f, &size), LV_FS_RES_OK);
	CHECK_EQ(size, st.size);
	CHECK_EQ(lv_fs_close(&f), LV_FS_RES_OK);
}

/* How often dir's listing has name, a directory's with a '/' in front */
static unsigned int listed(const char *dir, const char *name)
{
	unsigned int n = 0;
	char fn[64];
	lv_fs_dir_t d;

	if (lv_fs_dir_open(&d, dir) != LV_FS_RES_OK)
		return 0;
	while (lv_fs_dir_read(&d, fn, sizeof(fn)) == LV_FS_RES_OK && fn[0] != '\0')
		n += strcmp(fn, name) == 0;
	lv_fs_dir_close(&d);
	return n;
}

static void check_ready(const char *path)
{
	const char *error;
	uint32_t line = 0;
	int owner = 0;

	if (wait_ready(&owner, path) != GUI_READY) {
		error = gui_preload_error(&owner, &line);
		printf("  FAIL %s: %s, line %u\n", path, error ? error : "no message",
		       (unsigned int)line);
		test_failures++;
	}
	gui_preload_release(&owner);
}

void test_sys_only(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	const struct flash_area *fa;
	struct fs_dirent st;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
	flash_area_close(fa);
	CHECK_EQ(fs_mount(mp), 0);
	leave_files();

	/* No request has staged them, so the drive opens them itself */
	check_open(PAGE);
	check_open(STAR);
	/* What /user alone has is not there, and its directories hide none of /sys's */
	CHECK_EQ(listed("S:", "/apps"), 1);
	CHECK_EQ(listed("S:apps", "/tapp"), 1);
	CHECK_EQ(listed("S:apps", "/old-app"), 0);
	CHECK_EQ(listed("S:faces", "/" FACE), 1);
	CHECK_EQ(listed("S:faces", "/old-face"), 0);

	/* The worker: a page, and the fonts of one, by the system's families and by a face's own */
	check_ready("S:" PAGE);
	check_ready("S:test/xml/v2_fonts.xml");
	check_ready("S:faces/" FACE "/face.xml");
	CHECK(!font_catalog_user(NULL));
	CHECK(!font_catalog_user(FACE));
	CHECK_EQ(font_catalog_member("S:" FAMILY "/InstrumentSans-w400.ttf"), FONTS_OK);

	/* All of it is as it was left */
	CHECK(holds("/user/" PAGE, s_old_page));
	CHECK(holds("/user/" FAMILY "/family.txt", s_bad_family));
	CHECK(holds("/user/" OWN "/family.txt", s_bad_family));
	CHECK(holds("/user/fonts/stack.txt", "default\n"));
	CHECK_EQ(fs_stat("/user/" STAR, &st), 0);
	CHECK_EQ(fs_stat("/user/faces/old-face", &st), 0);
	CHECK_EQ(fs_unmount(mp), 0);
}
