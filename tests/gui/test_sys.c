// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: drive S: reads the files of the test's own /sys, sys/, which the build makes into
 * its image, byte for byte, through LVGL's file API: text.txt, bytes.bin (byte i is i & 0xff,
 * 1000 of them), a file in sub/, and the pages of the XML tests in xml/; and lists its
 * directories. A file /user has but cannot open fails its open rather than reading /sys.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "resources/path.h"
#include "lvgl.h"

#include <string.h>
#include <zephyr/devicetree.h>
#include <zephyr/fs/fs.h>
#include <zephyr/storage/flash_map.h>

#define TEXT "Built in, read back as it is.\nNo newline at the end"

/* A file of the test's /sys under a resource root that no request stages before this group */
#define STAR "images/test/img_star.bin"

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

static void check_text(void)
{
	char buf[128];
	lv_fs_file_t f;
	uint32_t n = 0, pos = 0;

	CHECK_EQ(lv_fs_open(&f, "S:test/text.txt", LV_FS_MODE_RD), LV_FS_RES_OK);
	/* Asked for more than there is: it gets what there is */
	CHECK_EQ(lv_fs_read(&f, buf, sizeof(buf), &n), LV_FS_RES_OK);
	CHECK_EQ(n, strlen(TEXT));
	CHECK(memcmp(buf, TEXT, strlen(TEXT)) == 0);
	CHECK_EQ(lv_fs_read(&f, buf, sizeof(buf), &n), LV_FS_RES_OK);
	CHECK_EQ(n, 0);
	CHECK_EQ(lv_fs_tell(&f, &pos), LV_FS_RES_OK);
	CHECK_EQ(pos, strlen(TEXT));
	CHECK_EQ(lv_fs_close(&f), LV_FS_RES_OK);

	/* A leading slash is the same file */
	CHECK_EQ(lv_fs_open(&f, "S:/test/text.txt", LV_FS_MODE_RD), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_close(&f), LV_FS_RES_OK);
}

static void check_bytes(void)
{
	static uint8_t buf[1000];
	uint32_t n = 0, pos = 0;
	lv_fs_file_t f;
	bool same = true;

	CHECK_EQ(lv_fs_open(&f, "S:test/bytes.bin", LV_FS_MODE_RD), LV_FS_RES_OK);
	/* In two reads of odd sizes, so that the second starts mid-file */
	CHECK_EQ(lv_fs_read(&f, buf, 333, &n), LV_FS_RES_OK);
	CHECK_EQ(n, 333);
	CHECK_EQ(lv_fs_read(&f, buf + 333, sizeof(buf), &n), LV_FS_RES_OK);
	CHECK_EQ(n, 1000 - 333);
	for (int i = 0; i < 1000; i++)
		same = same && buf[i] == (uint8_t)i;
	CHECK(same);

	/* Seeking from each end, and past the end, which stops there */
	CHECK_EQ(lv_fs_seek(&f, 500, LV_FS_SEEK_SET), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_read(&f, buf, 1, &n), LV_FS_RES_OK);
	CHECK_EQ(buf[0], 500 & 0xff);
	CHECK_EQ(lv_fs_seek(&f, 10, LV_FS_SEEK_CUR), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_tell(&f, &pos), LV_FS_RES_OK);
	CHECK_EQ(pos, 511);
	CHECK_EQ(lv_fs_seek(&f, 0, LV_FS_SEEK_END), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_tell(&f, &pos), LV_FS_RES_OK);
	CHECK_EQ(pos, 1000);
	CHECK_EQ(lv_fs_seek(&f, 5000, LV_FS_SEEK_SET), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_tell(&f, &pos), LV_FS_RES_OK);
	CHECK_EQ(pos, 1000);
	CHECK_EQ(lv_fs_read(&f, buf, 1, &n), LV_FS_RES_OK);
	CHECK_EQ(n, 0);
	/* TinyTTF jumps back into the file, often by just a few bytes. */
	CHECK_EQ(lv_fs_seek(&f, 255, LV_FS_SEEK_SET), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_read(&f, buf, 2, &n), LV_FS_RES_OK);
	CHECK_EQ(n, 2);
	CHECK_EQ(buf[0], 255);
	CHECK_EQ(buf[1], 0);
	CHECK_EQ(lv_fs_seek(&f, UINT32_MAX, LV_FS_SEEK_CUR), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_tell(&f, &pos), LV_FS_RES_OK);
	CHECK_EQ(pos, 1000);
	CHECK_EQ(lv_fs_close(&f), LV_FS_RES_OK);
}

/* Whether listing dir gives name, among the rest */
static bool listed(const char *dir, const char *name)
{
	char fn[64];
	lv_fs_dir_t d;
	bool found = false;

	if (lv_fs_dir_open(&d, dir) != LV_FS_RES_OK)
		return false;
	while (lv_fs_dir_read(&d, fn, sizeof(fn)) == LV_FS_RES_OK && fn[0] != '\0') {
		if (strcmp(fn, name) == 0)
			found = true;
	}
	lv_fs_dir_close(&d);
	return found;
}

static void check_dirs(void)
{
	char fn[64];
	lv_fs_dir_t d;

	/* Directories with a '/' in front, as LVGL's own drivers give them */
	CHECK(listed("S:", "/test"));
	CHECK(listed("S:/", "/test"));
	CHECK(listed("S:test", "text.txt"));
	CHECK(listed("S:test", "/sub"));
	CHECK(listed("S:test", "/xml"));
	CHECK(!listed("S:test", "a.txt"));
	CHECK(!listed("S:test", "."));
	CHECK(!listed("S:test", ".."));

	/* sub/ has one file: then the end, and the end again */
	CHECK_EQ(lv_fs_dir_open(&d, "S:test/sub"), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_dir_read(&d, fn, sizeof(fn)), LV_FS_RES_OK);
	CHECK(strcmp(fn, "a.txt") == 0);
	CHECK_EQ(lv_fs_dir_read(&d, fn, sizeof(fn)), LV_FS_RES_OK);
	CHECK(fn[0] == '\0');
	CHECK_EQ(lv_fs_dir_read(&d, fn, sizeof(fn)), LV_FS_RES_OK);
	CHECK(fn[0] == '\0');
	CHECK_EQ(lv_fs_dir_close(&d), LV_FS_RES_OK);

	/* A directory that is not there, and a file, are not listed */
	CHECK(lv_fs_dir_open(&d, "S:test/missing") != LV_FS_RES_OK);
	CHECK(lv_fs_dir_open(&d, "S:test/text.txt") != LV_FS_RES_OK);
}

/* More logical readers than littlefs file slots. Closing one must leave the others usable. */
static void check_font_readers(void)
{
	lv_fs_file_t readers[6], fresh;
	struct gui_font_stats stats;
	uint32_t n, pos;
	unsigned char bytes[4], part[2];

	for (int i = 0; i < 6; i++) {
		CHECK_EQ(lv_fs_open(&readers[i], "S:fonts/test/Montserrat-Medium.ttf",
				    LV_FS_MODE_RD),
			 LV_FS_RES_OK);
		CHECK_EQ(lv_fs_seek(&readers[i], 2046 + i % 2, LV_FS_SEEK_SET), LV_FS_RES_OK);
	}
	gui_font_stats(&stats);
	CHECK_EQ(stats.files, 1);
	CHECK_EQ(stats.readers, 6);
	resource_changed();
	CHECK_EQ(lv_fs_open(&fresh, "S:fonts/test/Montserrat-Medium.ttf", LV_FS_MODE_RD),
		 LV_FS_RES_OK);
	gui_font_stats(&stats);
	CHECK_EQ(stats.files, 2);
	CHECK_EQ(lv_fs_close(&fresh), LV_FS_RES_OK);
	CHECK_EQ(lv_fs_read(&readers[0], bytes, sizeof(bytes), &n), LV_FS_RES_OK);
	CHECK_EQ(n, 4);
	/* Force eviction, then verify the other cursors still read the original bytes. */
	for (unsigned int i = 0; i <= CONFIG_JANUS_FONT_CACHE_PAGES; i++) {
		CHECK_EQ(lv_fs_seek(&readers[0], i * 2048U, LV_FS_SEEK_SET), LV_FS_RES_OK);
		CHECK_EQ(lv_fs_read(&readers[0], part, sizeof(part), &n), LV_FS_RES_OK);
		if (!n)
			break;
		gui_font_stats(&stats);
		CHECK(stats.pages <= CONFIG_JANUS_FONT_CACHE_PAGES);
	}
	CHECK_EQ(lv_fs_close(&readers[0]), LV_FS_RES_OK);
	for (int i = 1; i < 6; i++) {
		CHECK_EQ(lv_fs_tell(&readers[i], &pos), LV_FS_RES_OK);
		CHECK_EQ(pos, 2046 + i % 2);
		CHECK_EQ(lv_fs_read(&readers[i], part, 2, &n), LV_FS_RES_OK);
		CHECK_EQ(n, 2);
		CHECK_EQ(memcmp(part, bytes + i % 2, 2), 0);
		CHECK_EQ(lv_fs_close(&readers[i]), LV_FS_RES_OK);
	}
	gui_font_stats(&stats);
	CHECK_EQ(stats.files, 0);
	CHECK_EQ(stats.pages, 0);
	if (CONFIG_JANUS_FONT_CACHE_PAGES > 1)
		CHECK(stats.hits > 0);
}

static void wait_preload_idle(struct gui_preload_stats *out)
{
	for (int i = 0; i < 500; i++) {
		gui_preload_stats(out);
		if (out->pending == 0)
			return;
		osal_sleep_ms(2);
	}
}

static bool has_folder(const struct gui_folder *list, const char *name)
{
	for (const struct gui_folder *f = list; f; f = f->next) {
		if (strcmp(f->name, name) == 0)
			return true;
	}
	return false;
}

static void check_preload_folders(void)
{
	const struct gui_folder *list = NULL;
	struct gui_preload_stats before, after;
	enum gui_load rc;
	const char *data;
	size_t len = 0;
	int owner = 0;

	wait_preload_idle(&before);
	/* NULL out pointer is rejected cleanly without touching any slot. */
	CHECK_EQ(gui_preload_folders(&owner, "S:test", NULL), GUI_LOAD_FAILED);

	/* Cancel mid-listing: releasing owner while worker reads leaves no live leases. */
	rc = gui_preload_folders(&owner, "S:test", &list);
	CHECK(rc == GUI_LOADING || rc == GUI_READY);
	gui_preload_release(&owner);
	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);
	CHECK_EQ(after.used, before.used);

	/* Complete listing: subdirectories only, no files or dot entries. */
	for (int i = 0; i < 500; i++) {
		rc = gui_preload_folders(&owner, "S:test", &list);
		if (rc != GUI_LOADING)
			break;
		osal_sleep_ms(2);
	}
	CHECK_EQ(rc, GUI_READY);
	CHECK(has_folder(list, "sub"));
	CHECK(has_folder(list, "xml"));
	CHECK(!has_folder(list, "text.txt"));
	CHECK(!has_folder(list, "."));
	CHECK(!has_folder(list, ".."));
	gui_preload_release(&owner);
	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);
	CHECK_EQ(after.used, before.used);

	/* Missing directory reports a worker failure distinguishable from slot exhaustion. */
	for (int i = 0; i < 500; i++) {
		rc = gui_preload_folders(&owner, "S:test/missing", &list);
		if (rc != GUI_LOADING)
			break;
		osal_sleep_ms(2);
	}
	CHECK_EQ(rc, GUI_LOAD_FAILED);
	CHECK(gui_preload_error(&owner, NULL) != NULL);
	gui_preload_release(&owner);
	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);

	/* Non-XML staged file bytes are borrowed via gui_preload_data(). */
	for (int i = 0; i < 500; i++) {
		rc = gui_preload(&owner, "S:test/text.txt");
		if (rc != GUI_LOADING)
			break;
		osal_sleep_ms(2);
	}
	CHECK_EQ(rc, GUI_READY);
	data = gui_preload_data(&owner, &len);
	CHECK(data != NULL);
	CHECK_EQ(len, strlen(TEXT));
	if (data)
		CHECK(strcmp(data, TEXT) == 0);
	gui_preload_release(&owner);
	wait_preload_idle(&after);
	CHECK_EQ(after.live, before.live);
	CHECK_EQ(after.used, before.used);
}

/* Whether reader r, at its start, reads exactly the bytes of the file at sys */
static bool same_as(lv_fs_file_t *r, const char *sys)
{
	static uint8_t want[512], got[512];
	struct fs_file_t f;
	uint32_t n = 0;
	ssize_t m;
	bool same = true;

	fs_file_t_init(&f);
	if (fs_open(&f, sys, FS_O_READ) != 0)
		return false;
	do {
		m = fs_read(&f, want, sizeof(want));
		same = m >= 0 && lv_fs_read(r, got, sizeof(got), &n) == LV_FS_RES_OK &&
		       n == (uint32_t)m && !memcmp(want, got, n);
	} while (same && m > 0);
	fs_close(&f);
	return same;
}

/*
 * A file /user has but cannot open, here a directory at its path, fails the open: the file of
 * the same path on /sys does not stand in for it, as only an absent override lets it. No request
 * has staged the path, so the drive opens it directly. Once the directory is gone the same path
 * opens from /sys. /user is left unmounted and erased.
 */
static void check_user_error(void)
{
	struct fs_mount_t *mp = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
	struct gui_preload_stats before, after;
	const struct flash_area *fa;
	lv_fs_file_t f;
	lv_fs_res_t res;
	int rc;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_mount(mp), 0);
	CHECK_EQ(fs_mkdir("/user/images"), 0);
	CHECK_EQ(fs_mkdir("/user/images/test"), 0);
	CHECK_EQ(fs_mkdir("/user/" STAR), 0);
	resource_changed();

	gui_preload_stats(&before);
	res = lv_fs_open(&f, "S:" STAR, LV_FS_MODE_RD);
	CHECK(res != LV_FS_RES_OK);
	if (res == LV_FS_RES_OK)
		lv_fs_close(&f);

	CHECK_EQ(fs_unlink("/user/" STAR), 0);
	resource_changed();
	res = lv_fs_open(&f, "S:" STAR, LV_FS_MODE_RD);
	CHECK_EQ(res, LV_FS_RES_OK);
	if (res == LV_FS_RES_OK) {
		CHECK(same_as(&f, "/sys/" STAR));
		CHECK_EQ(lv_fs_close(&f), LV_FS_RES_OK);
	}
	/* Neither open found the path staged */
	gui_preload_stats(&after);
	CHECK_EQ(after.hits, before.hits);

	CHECK_EQ(fs_unlink("/user/images/test"), 0);
	CHECK_EQ(fs_unlink("/user/images"), 0);
	CHECK_EQ(fs_unmount(mp), 0);
	if (flash_area_open(PARTITION_ID(user_partition), &fa) == 0) {
		CHECK_EQ(flash_area_erase(fa, 0, fa->fa_size), 0);
		flash_area_close(fa);
	} else {
		CHECK(false);
	}
	resource_changed();
}

void test_sys(void)
{
	lv_fs_file_t f;

	CHECK(gui_sys_mounted());
	check_text();
	check_bytes();
	check_font_readers();

	/* What is not there, a directory, a part of a name, or a file opened to write */
	CHECK(lv_fs_open(&f, "S:test/missing.txt", LV_FS_MODE_RD) != LV_FS_RES_OK);
	CHECK(lv_fs_open(&f, "S:test/sub", LV_FS_MODE_RD) != LV_FS_RES_OK);
	CHECK(lv_fs_open(&f, "S:test/text", LV_FS_MODE_RD) != LV_FS_RES_OK);
	CHECK(lv_fs_open(&f, "S:test/text.txt", LV_FS_MODE_WR) != LV_FS_RES_OK);
	CHECK(lv_fs_open(&f, "S:test/text.txt", LV_FS_MODE_WR | LV_FS_MODE_RD) != LV_FS_RES_OK);
	check_dirs();
	check_preload_folders();
	check_user_error();
}
