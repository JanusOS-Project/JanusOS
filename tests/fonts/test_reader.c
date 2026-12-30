// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The font catalog's reader (gui/zephyr/font_catalog.c) on the volumes: the system's catalog on
 * /sys as the build puts it, and the overrides of a /user of the test's own, mounted over the
 * erased partition for this group and taken down after it. Every failure leaves no catalog, no
 * block and no file handle behind, and the reader fits the resource worker's stack.
 */
#include "harness.h"
#include "zephyr/font_catalog.h"

#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/util.h>

FS_FSTAB_DECLARE_ENTRY(DT_NODELABEL(user_fs));

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The resource worker's stack (gui/zephyr/preload.c) */
#define WORKER_STACK 12288
/* The bytes the reader reads of a file at a time (gui/zephyr/font_catalog.c) */
#define CHUNK	     1024u
#define FACE	     "reader-face"
#define FACE_FONT(f) "S:faces/" FACE "/fonts/noto-sans-sc/" f
#define FACE_INST(f) "S:faces/" FACE "/fonts/instrument-sans/" f
#define USER(f)	     "S:fonts/instrument-sans/" f

/* A file of a family description: the eight lines the catalog requires */
#define FILE(n, name, weight, tnum, scripts)                                                  \
	"file." #n " = " name "\nfile." #n ".weight = " #weight "\nfile." #n ".tnum = " #tnum \
	"\nfile." #n ".scripts = " scripts "\nfile." #n ".unitsPerEm = 1000\nfile." #n        \
	".ascent = 800\nfile." #n ".descent = -200\nfile." #n ".lineGap = 0\n"

/* Files of names and weights the system's family has not: a list with one is the user's */
static const char s_user_inst[] = "family = User Sans\n" FILE(0, "User400.ttf", 400, false, "Latn")
	FILE(1, "User600.ttf", 600, false, "Latn") FILE(2, "User600t.ttf", 600, true, "Latn");
static const char s_face_noto[] =
	"family = Face Noto\n" FILE(0, "Face400.ttf", 400, false, "Latn Hans")
		FILE(1, "Face600.ttf", 600, false, "Latn Hans");
static const char s_face_inst[] =
	"family = Face Sans\n" FILE(0, "FaceI500.ttf", 500, false, "Latn");
static const char s_icons[] = "family = User Icons\n" FILE(0, "UserIcon.ttf", 500, false, "Zsym");
static const char s_plain[] = "family = Plain\n" FILE(0, "Plain.ttf", 500, false, "Latn");
/* A weight that is no number, on line 3 */
static const char s_bad_noto[] = "family = Bad Noto\nfile.0 = Bad.ttf\nfile.0.weight = abc\n";
static const char s_bad_stack[] = "default = Latn Hans\nscript.Latn = no-such-family\n";
static const char s_bad_styles[] = "body.weight = 400\nbody.size = 0\n";
/* The system's stack with Latn and Hans swapped, and the scripts the pages use in the rest */
static const char s_user_stack[] = "default = Latn Hans Hant Jpan Kore Grek Cyrl\n"
				   "script.Latn = noto-sans-sc\nscript.Hans = instrument-sans\n"
				   "script.Zsym = material-symbols\n";
static const char s_user_styles[] =
	"body.weight = 600\nbody.size = 20\n"
	"numeral.weight = 700\nnumeral.size = 30\nnumeral.tnum = true\n";
/* A directory name the catalog has no id for */
#define LONG_ID "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
/* A face of /user whose fonts directory holds files only: entries no family */
#define SPARSE	   "files-only"
#define SPARSE_DIR "/user/faces/" SPARSE "/fonts"

static struct fs_mount_t *const s_user = &FS_FSTAB_ENTRY(DT_NODELABEL(user_fs));
static struct fonts_pack s_packs[2];
static char s_pack_paths[2][32];
static char *s_pack_bytes[2];
static char s_made[128][96];
static size_t s_made_count;
static bool s_user_mounted;

/* A read on a thread with the resource worker's stack */
static K_THREAD_STACK_DEFINE(s_worker_stack, WORKER_STACK);
static struct k_thread s_worker;
static enum font_catalog_status s_worker_status;

/* Asked s_stop_at times; s_asked counts how often the reader asks */
static unsigned int s_asked, s_stop_at;

/*
 * The reader's calls into the file system, through the linker (CMakeLists.txt wraps fs_open,
 * fs_read and fs_readdir): counted while the test watches, and fs_open fails with -EIO for the
 * one path the test names. So the test sees which files a read opens, where it stops, and what
 * it does when a file it chose will not open. The reads of one file of a watch more, the
 * target, are counted and measured on their own, through the handle of its successful open: a
 * stop among them is seen wherever it falls, whatever was read before it.
 */
int __real_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags);
int __wrap_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags);
ssize_t __real_fs_read(struct fs_file_t *file, void *buf, size_t size);
ssize_t __wrap_fs_read(struct fs_file_t *file, void *buf, size_t size);
int __real_fs_readdir(struct fs_dir_t *dir, struct fs_dirent *entry);
int __wrap_fs_readdir(struct fs_dir_t *dir, struct fs_dirent *entry);

static bool s_watch;
static const char *s_failing;
static unsigned int s_opens, s_reads, s_readdirs;
static char s_opened[16][96];
/* The file whose reads a watch counts on their own, the target, NULL for none: its handle
 * since its successful open, the reads of it since and their bytes, and all the reads there
 * were when it was opened; stop_reading() stops the read s_stop_chunks reads into it */
static const char *s_target;
static struct fs_file_t *s_target_handle;
static unsigned int s_target_reads, s_stop_chunks, s_reads_before;
static size_t s_target_bytes;

int __wrap_fs_open(struct fs_file_t *file, const char *path, fs_mode_t flags)
{
	int rc;

	if (s_failing && !strcmp(path, s_failing))
		return -EIO;
	if (s_watch) {
		if (s_opens < ARRAY_SIZE(s_opened))
			snprintf(s_opened[s_opens], sizeof(s_opened[0]), "%s", path);
		s_opens++;
	}
	rc = __real_fs_open(file, path, flags);
	if (s_watch && s_target) {
		/* A handle is one file's at a time: opened again at the same address for another
		 * file, it is no longer the target's */
		if (file == s_target_handle)
			s_target_handle = NULL;
		if (!rc && !strcmp(path, s_target)) {
			s_target_handle = file;
			s_reads_before = s_reads;
		}
	}
	return rc;
}

ssize_t __wrap_fs_read(struct fs_file_t *file, void *buf, size_t size)
{
	ssize_t n = __real_fs_read(file, buf, size);

	if (s_watch) {
		s_reads++;
		if (file == s_target_handle) {
			s_target_reads++;
			if (n > 0)
				s_target_bytes += (size_t)n;
		}
	}
	return n;
}

int __wrap_fs_readdir(struct fs_dir_t *dir, struct fs_dirent *entry)
{
	if (s_watch)
		s_readdirs++;
	return __real_fs_readdir(dir, entry);
}

/* Count the reader's calls until watch_end(), the target's from nothing */
static void watch_begin(void)
{
	s_opens = s_reads = s_readdirs = 0;
	memset(s_opened, 0, sizeof(s_opened));
	s_target_handle = NULL;
	s_target_reads = 0;
	s_target_bytes = 0;
	s_reads_before = 0;
	s_watch = true;
}

static void watch_end(void)
{
	s_watch = false;
}

/* How often a file was opened since watch_begin(); a read with more opens than the log holds
 * is a failure of the test, as one not written down would pass for none */
static unsigned int opens_of(const char *path)
{
	unsigned int n = 0;

	if (s_opens > ARRAY_SIZE(s_opened)) {
		printf("  FAIL %u opens since watch_begin(), more than the %u the log holds\n",
		       s_opens, (unsigned int)ARRAY_SIZE(s_opened));
		test_failures++;
	}
	for (size_t i = 0; i < MIN(s_opens, ARRAY_SIZE(s_opened)); ++i)
		n += !strcmp(s_opened[i], path);
	return n;
}

/* The system's families, as tests/fonts/test_system.c names them */
#define INST(f) "S:fonts/instrument-sans/InstrumentSans-" f ".ttf"
#define NOTO(w) "S:fonts/noto-sans-sc/NotoSansSC-w" w "-gb2312.ttf"

static void resolve(const struct fonts_catalog *c, const char *lang, const char *style,
		    struct fonts_result *r)
{
	struct fonts_request q = { .lang = lang, .style = style, .path = "test", .line = 1 };

	CHECK_EQ(fonts_resolve(c, &q, r, NULL), FONTS_OK);
	CHECK_EQ(r->unmapped, 0);
}

/* The system's catalog: its styles and its lists, no override in effect */
static void check_system(const struct fonts_catalog *c)
{
	struct fonts_result r;

	CHECK_EQ(fonts_catalog_revision(c), 7);
	CHECK_EQ(fonts_style_count(c), 10);
	resolve(c, "en", "body", &r);
	CHECK_LIST(&r, 24, INST("w400"), NOTO("400"));
	resolve(c, "zh", "body", &r);
	CHECK_LIST(&r, 24, NOTO("400"), INST("w400"));
	resolve(c, "en", "numeral", &r);
	CHECK_LIST(&r, 26, INST("w600-tnum"), INST("w600"), NOTO("600"));
	resolve(c, "zh", "numeral", &r);
	CHECK_LIST(&r, 26, INST("w600-tnum"), NOTO("600"), INST("w600"));
	resolve(c, "en", "title", &r);
	CHECK_LIST(&r, 30, INST("w600"), NOTO("600"));
	resolve(c, "zh", "headline", &r);
	CHECK_LIST(&r, 28, NOTO("500"), INST("w550"));
	resolve(c, "en", "caption", &r);
	CHECK_LIST(&r, 16, INST("w400"), NOTO("400"));
}

/* The fixture with the face: the user's family replaces the system's whole, the face's Noto
 * the user's, and the system's stack and styles are the ones in effect */
static void check_face(const struct fonts_catalog *c)
{
	struct fonts_result r;

	CHECK_EQ(fonts_style_count(c), 10);
	resolve(c, "en", "body", &r);
	CHECK_LIST(&r, 24, USER("User400.ttf"), FACE_FONT("Face400.ttf"));
	resolve(c, "zh", "body", &r);
	CHECK_LIST(&r, 24, FACE_FONT("Face400.ttf"), USER("User400.ttf"));
	resolve(c, "en", "numeral", &r);
	CHECK_LIST(&r, 26, USER("User600t.ttf"), USER("User600.ttf"), FACE_FONT("Face600.ttf"));
	resolve(c, "en", "title", &r);
	CHECK_LIST(&r, 30, USER("User600.ttf"), FACE_FONT("Face600.ttf"));
}

/* The fixture without the face: the user's Instrument Sans and the system's Noto */
static void check_user(const struct fonts_catalog *c)
{
	struct fonts_result r;

	resolve(c, "en", "body", &r);
	CHECK_LIST(&r, 24, USER("User400.ttf"), NOTO("400"));
	resolve(c, "zh", "body", &r);
	CHECK_LIST(&r, 24, NOTO("400"), USER("User400.ttf"));
	resolve(c, "en", "numeral", &r);
	CHECK_LIST(&r, 26, USER("User600t.ttf"), USER("User600.ttf"), NOTO("600"));
}

/* The fixture with the user's stack.txt: the families of the scripts swapped */
static void check_swapped(const struct fonts_catalog *c)
{
	struct fonts_result r;

	resolve(c, "en", "body", &r);
	CHECK_LIST(&r, 24, NOTO("400"), USER("User400.ttf"));
	resolve(c, "zh", "body", &r);
	CHECK_LIST(&r, 24, USER("User400.ttf"), NOTO("400"));
}

/* The allocator's counts from here: nothing of the reads before may be live, a block kept
 * would be a leak, and the reset must not hide it */
static void alloc_reset(void)
{
	CHECK_EQ(test_alloc_live(), 0);
	test_alloc_reset();
}

/* Read the catalog with the system's packs, through the counting allocator */
static enum font_catalog_status read(const char *face, struct fonts_catalog **catalog,
				     struct font_catalog_error *error,
				     font_catalog_cancelled_fn cancelled, void *context)
{
	/* Whatever was there before must not survive a success or a cancellation */
	*error = (struct font_catalog_error){ FONTS_STYLE, -EIO, 99, "stale" };
	alloc_reset();
	return font_catalog_read(7, face, s_packs, ARRAY_SIZE(s_packs), &test_mem, cancelled,
				 context, catalog, error);
}

static const char *words(enum font_catalog_status status, const struct font_catalog_error *e)
{
	return status == FONT_CATALOG_READY	? "a catalog" :
	       status == FONT_CATALOG_CANCELLED ? "cancelled" :
						  fonts_message(e->error);
}

/* A read that must succeed, giving a catalog to destroy; NULL, with a failure, otherwise */
static struct fonts_catalog *read_ok(const char *face)
{
	struct font_catalog_error e;
	struct fonts_catalog *c = NULL;
	enum font_catalog_status status = read(face, &c, &e, NULL, NULL);

	if (status != FONT_CATALOG_READY) {
		printf("  FAIL the read for %s: %s at %s:%u\n", face ? face : "(no face)",
		       words(status, &e), e.path, e.line);
		test_failures++;
		return NULL;
	}
	CHECK(c != NULL);
	CHECK_EQ(e.error, FONTS_OK);
	CHECK_EQ(e.reason, 0);
	CHECK_STR(e.path, "");
	return c;
}

/* A read that must fail as said, leaving nothing behind */
static void read_fails(const char *face, enum fonts_error error, const char *path, uint32_t line,
		       int reason, const char *what)
{
	struct font_catalog_error e;
	struct fonts_catalog *c = NULL;
	enum font_catalog_status status = read(face, &c, &e, NULL, NULL);

	if (status != FONT_CATALOG_FAILED || e.error != error || e.line != line ||
	    e.reason != reason || strcmp(e.path, path)) {
		printf("  FAIL %s: %s at %s:%u (%d); wanted %s at %s:%u (%d)\n", what,
		       words(status, &e), e.path, e.line, e.reason, fonts_message(error), path,
		       line, reason);
		test_failures++;
	}
	CHECK(c == NULL);
	CHECK_EQ(test_alloc_live(), 0);
}

/* A path made by the test, to remove when the group is done; the fixture has room for a set
 * of paths the tests do not exceed, and a set beyond it is a failure of the test */
static void track(const char *path)
{
	if (s_made_count >= ARRAY_SIZE(s_made) || strlen(path) >= sizeof(s_made[0])) {
		printf("  FAIL the fixture's list of made paths is full at %s\n", path);
		test_failures++;
		return;
	}
	strcpy(s_made[s_made_count++], path);
}

static void mkdir(const char *path)
{
	int rc = fs_mkdir(path);

	if (rc == -EEXIST)
		return;
	if (rc)
		printf("  FAIL cannot make %s: %d\n", path, rc);
	CHECK_EQ(rc, 0);
	track(path);
}

static void put(const char *path, const char *text)
{
	struct fs_file_t f;
	size_t len = strlen(text);
	ssize_t n;
	int rc;

	fs_file_t_init(&f);
	rc = fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);
	if (!rc) {
		n = fs_write(&f, text, len);
		if (n != (ssize_t)len)
			rc = -EIO;
		if (fs_close(&f) && !rc)
			rc = -EIO;
	}
	if (rc)
		printf("  FAIL cannot write %s: %d\n", path, rc);
	CHECK_EQ(rc, 0);
	track(path);
}

static void rm(const char *path)
{
	CHECK_EQ(fs_unlink(path), 0);
}

/* Whether path ends with suffix */
static bool ends_with(const char *path, const char *suffix)
{
	size_t n = strlen(path), m = strlen(suffix);

	return n >= m && !strcmp(path + n - m, suffix);
}

/* Every handle of littlefs is free: open them all at once, and close them */
static void handles_free(const char *when)
{
	static const char *const of_dirs[] = { "/sys", "/sys/fonts", "/sys/lang", "/user" };
	const size_t dir_count = s_user_mounted ? 4u : 3u;
	struct fs_file_t files[CONFIG_FS_LITTLEFS_NUM_FILES];
	struct fs_dir_t dirs[ARRAY_SIZE(of_dirs)];
	size_t i, opened = 0;
	int rc = 0;

	for (i = 0; i < dir_count; ++i) {
		fs_dir_t_init(&dirs[opened]);
		rc = fs_opendir(&dirs[opened], of_dirs[i]);
		if (rc)
			break;
		opened++;
	}
	if (rc || opened != dir_count) {
		printf("  FAIL %s: %u of %u directory handles open (%d)\n", when, opened, dir_count,
		       rc);
		test_failures++;
	}
	while (opened)
		fs_closedir(&dirs[--opened]);
	opened = 0;
	for (i = 0; i < ARRAY_SIZE(files); ++i) {
		fs_file_t_init(&files[i]);
		rc = fs_open(&files[i], "/sys/fonts/stack.txt", FS_O_READ);
		if (rc)
			break;
		opened++;
	}
	if (rc || opened != ARRAY_SIZE(files)) {
		printf("  FAIL %s: %u of %u file handles open (%d)\n", when, opened,
		       ARRAY_SIZE(files), rc);
		test_failures++;
	}
	while (opened)
		fs_close(&files[--opened]);
}

static bool never(void *context)
{
	(void)context;
	return false;
}

static bool stop_at(void *context)
{
	(void)context;
	return ++s_asked == s_stop_at;
}

/* Once the traversal has read s_readdirs entries: stopped within the traversal */
static bool stop_traversing(void *context)
{
	(void)context;
	return s_readdirs >= 2;
}

/* Once the target has been read through s_stop_chunks reads: stopped within its read */
static bool stop_reading(void *context)
{
	(void)context;
	return s_target_reads >= s_stop_chunks;
}

/* The catalog with every override of the fixture, on the worker's stack */
static void worker(void *a, void *b, void *c)
{
	struct font_catalog_error e;
	struct fonts_catalog *catalog = NULL;

	(void)a;
	(void)b;
	(void)c;
	s_worker_status = font_catalog_read(7, FACE, s_packs, ARRAY_SIZE(s_packs), &test_mem, never,
					    NULL, &catalog, &e);
	fonts_catalog_destroy(catalog);
}

/* The bytes of the worker's stack the read left as the pattern put there before */
static size_t untouched(void)
{
	const uint8_t *p = (const uint8_t *)K_THREAD_STACK_BUFFER(s_worker_stack);
	size_t size = K_THREAD_STACK_SIZEOF(s_worker_stack), i;

	for (i = 0; i < size && p[i] == 0xaa; ++i)
		;
	return i;
}

/* The system's packs, as the worker stages them: borrowed for the reads */
static void packs(void)
{
	static const char *const langs[] = { "en", "zh" };
	struct fs_dirent st;
	struct fs_file_t f;
	char path[32];

	for (size_t i = 0; i < ARRAY_SIZE(s_packs); ++i) {
		snprintf(s_pack_paths[i], sizeof(s_pack_paths[i]), "S:lang/%s.txt", langs[i]);
		snprintf(path, sizeof(path), "/sys/lang/%s.txt", langs[i]);
		CHECK_EQ(fs_stat(path, &st), 0);
		s_pack_bytes[i] = k_malloc(st.size);
		CHECK(s_pack_bytes[i] != NULL);
		if (!s_pack_bytes[i])
			return;
		fs_file_t_init(&f);
		CHECK_EQ(fs_open(&f, path, FS_O_READ), 0);
		CHECK_EQ(fs_read(&f, s_pack_bytes[i], st.size), (ssize_t)st.size);
		CHECK_EQ(fs_close(&f), 0);
		s_packs[i] = (struct fonts_pack){ langs[i],
						  { s_pack_paths[i], s_pack_bytes[i], st.size } };
	}
}

static void erase_user(void)
{
	const struct flash_area *fa;
	int rc;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0) {
		CHECK(false);
		return;
	}
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	CHECK_EQ(rc, 0);
}

static void user_begin(void)
{
	erase_user();
	s_user_mounted = fs_mount(s_user) == 0;
	CHECK(s_user_mounted);
}

static void user_end(void)
{
	struct fs_dirent st;
	int rc = 0;

	/* What was made, latest first: a directory goes once it is empty */
	while (s_made_count) {
		int r = fs_unlink(s_made[--s_made_count]);

		if (r && r != -ENOENT) {
			printf("  FAIL cannot remove %s: %d\n", s_made[s_made_count], r);
			rc = r;
		}
	}
	CHECK_EQ(rc, 0);
	CHECK_EQ(fs_unmount(s_user), 0);
	s_user_mounted = false;
	CHECK(fs_stat("/user", &st) != 0);
	/* Leave the partition as it was found */
	erase_user();
}

/* The /user of the group: a family of the system's replaced whole, the face's own family and
 * the user's broken one under it, which the face shadows */
static void fixture(void)
{
	mkdir("/user/fonts");
	mkdir("/user/fonts/instrument-sans");
	put("/user/fonts/instrument-sans/family.txt", s_user_inst);
	mkdir("/user/faces");
	mkdir("/user/faces/" FACE);
	mkdir("/user/faces/" FACE "/fonts");
	mkdir("/user/faces/" FACE "/fonts/noto-sans-sc");
	put("/user/faces/" FACE "/fonts/noto-sans-sc/family.txt", s_face_noto);
	mkdir("/user/fonts/noto-sans-sc");
	put("/user/fonts/noto-sans-sc/family.txt", s_bad_noto);
}

/* The catalog without a face and with /user: the overrides of the global files, each on
 * its own, and the failures of a chosen file over the system's good one */
static void user_overrides(void)
{
	struct fonts_catalog *c;
	struct fonts_result r;

	/* stack.txt alone: the families of the scripts swapped, the system's styles. The system's
	 * stack.txt is replaced and never opened; its styles.txt is the one in effect */
	put("/user/fonts/stack.txt", s_user_stack);
	watch_begin();
	c = read_ok(NULL);
	watch_end();
	CHECK_EQ(opens_of("/user/fonts/stack.txt"), 1);
	CHECK_EQ(opens_of("/sys/fonts/stack.txt"), 0);
	CHECK_EQ(opens_of("/sys/fonts/styles.txt"), 1);
	if (c) {
		CHECK_EQ(fonts_style_count(c), 10);
		resolve(c, "en", "body", &r);
		CHECK_LIST(&r, 24, NOTO("400"), USER("User400.ttf"));
		resolve(c, "zh", "body", &r);
		CHECK_LIST(&r, 24, USER("User400.ttf"), NOTO("400"));
		fonts_catalog_destroy(c);
	}
	/* styles.txt with it: two styles, the swapped families still; neither of the system's
	 * global files is opened */
	put("/user/fonts/styles.txt", s_user_styles);
	watch_begin();
	c = read_ok(NULL);
	watch_end();
	CHECK_EQ(opens_of("/user/fonts/stack.txt"), 1);
	CHECK_EQ(opens_of("/user/fonts/styles.txt"), 1);
	CHECK_EQ(opens_of("/sys/fonts/stack.txt"), 0);
	CHECK_EQ(opens_of("/sys/fonts/styles.txt"), 0);
	if (c) {
		CHECK_EQ(fonts_style_count(c), 2);
		resolve(c, "en", "body", &r);
		CHECK_LIST(&r, 20, NOTO("600"), USER("User600.ttf"));
		resolve(c, "zh", "body", &r);
		CHECK_LIST(&r, 20, USER("User600.ttf"), NOTO("600"));
		fonts_catalog_destroy(c);
	}
	/* styles.txt alone: the system's order of families under the user's styles, and the
	 * system's stack.txt opened for it, its styles.txt not */
	rm("/user/fonts/stack.txt");
	watch_begin();
	c = read_ok(NULL);
	watch_end();
	CHECK_EQ(opens_of("/user/fonts/styles.txt"), 1);
	CHECK_EQ(opens_of("/sys/fonts/stack.txt"), 1);
	CHECK_EQ(opens_of("/sys/fonts/styles.txt"), 0);
	if (c) {
		CHECK_EQ(fonts_style_count(c), 2);
		resolve(c, "en", "body", &r);
		CHECK_LIST(&r, 20, USER("User600.ttf"), NOTO("600"));
		fonts_catalog_destroy(c);
	}
	/* A malformed one of either fails with its path and line, the system's not used */
	rm("/user/fonts/styles.txt");
	put("/user/fonts/stack.txt", s_bad_stack);
	read_fails(NULL, FONTS_FAMILY, "S:fonts/stack.txt", 2, 0, "a broken /user stack.txt");
	read_fails(FACE, FONTS_FAMILY, "S:fonts/stack.txt", 2, 0, "a broken /user stack.txt");
	rm("/user/fonts/stack.txt");
	put("/user/fonts/styles.txt", s_bad_styles);
	read_fails(NULL, FONTS_VALUE, "S:fonts/styles.txt", 2, 0, "a broken /user styles.txt");
	handles_free("after broken global files");
	/* The retry without them succeeds, with the system's styles and stack: both opened, the
	 * user's directories' descriptions the only ones read */
	rm("/user/fonts/styles.txt");
	watch_begin();
	c = read_ok(NULL);
	watch_end();
	CHECK_EQ(opens_of("/sys/fonts/stack.txt"), 1);
	CHECK_EQ(opens_of("/sys/fonts/styles.txt"), 1);
	CHECK_EQ(opens_of("/user/fonts/instrument-sans/family.txt"), 1);
	CHECK_EQ(opens_of("/sys/fonts/instrument-sans/family.txt"), 0);
	CHECK_EQ(opens_of("/sys/fonts/material-symbols/family.txt"), 1);
	if (c) {
		check_user(c);
		fonts_catalog_destroy(c);
	}
	/* A file beyond the catalog's text bound is not read: no block, no truncation */
	{
		char *big = k_malloc(FONTS_TEXT + 2);
		size_t len;

		CHECK(big != NULL);
		if (!big)
			return;
		len = strlen(s_user_stack);
		memcpy(big, s_user_stack, len);
		memset(big + len, '#', FONTS_TEXT + 1 - len);
		big[FONTS_TEXT + 1] = '\0';
		put("/user/fonts/stack.txt", big);
		k_free(big);
		read_fails(NULL, FONTS_LIMIT, "S:fonts/stack.txt", 0, 0, "a file beyond the bound");
		handles_free("after the size's limit");
		rm("/user/fonts/stack.txt");
	}
}

/* A file the selection chose that will not open fails the read with its path and the file
 * system's reason, the system's not used in its place, and the retry once it opens is clean.
 * The system's file it replaces failing makes no difference: it is never opened */
static void failing_chosen(void)
{
	struct fonts_catalog *c;

	put("/user/fonts/styles.txt", s_user_styles);
	s_failing = "/sys/fonts/styles.txt";
	c = read_ok(NULL);
	if (c) {
		CHECK_EQ(fonts_style_count(c), 2);
		fonts_catalog_destroy(c);
	}
	s_failing = "/user/fonts/styles.txt";
	read_fails(NULL, FONTS_MISSING, "S:fonts/styles.txt", 0, -EIO,
		   "a chosen styles.txt that will not open");
	s_failing = NULL;
	handles_free("after a file that will not open");
	c = read_ok(NULL);
	if (c) {
		CHECK_EQ(fonts_style_count(c), 2);
		fonts_catalog_destroy(c);
	}
	rm("/user/fonts/styles.txt");
	/* The system's, chosen for want of the user's: the same */
	s_failing = "/sys/fonts/stack.txt";
	read_fails(NULL, FONTS_MISSING, "S:fonts/stack.txt", 0, -EIO,
		   "the system's stack.txt that will not open");
	s_failing = NULL;
	handles_free("after the system's file that will not open");
	c = read_ok(NULL);
	if (c) {
		check_user(c);
		fonts_catalog_destroy(c);
	}
}

/* The count of families beyond the catalog's: one description more than FONTS_FAMILIES */
static void too_many(void)
{
	struct font_catalog_error e;
	struct fonts_catalog *c = NULL;
	size_t i;

	for (i = 0; i <= FONTS_FAMILIES; ++i) {
		char dir[48], path[64];

		snprintf(dir, sizeof(dir), "/user/fonts/limit-%02u", (unsigned int)i);
		mkdir(dir);
		snprintf(path, sizeof(path), "%s/family.txt", dir);
		put(path, s_plain);
	}
	e = (struct font_catalog_error){ 0 };
	CHECK_EQ(read(NULL, &c, &e, NULL, NULL), FONT_CATALOG_FAILED);
	CHECK(c == NULL);
	CHECK_EQ(e.error, FONTS_LIMIT);
	CHECK_EQ(e.line, 0);
	CHECK_EQ(e.reason, 0);
	CHECK(!strncmp(e.path, "S:fonts/limit-", sizeof("S:fonts/limit-") - 1));
	CHECK(ends_with(e.path, "/family.txt"));
	printf("  the limit at %s\n", e.path);
	CHECK_EQ(test_alloc_live(), 0);
	handles_free("after the count's limit");
	for (i = 0; i <= FONTS_FAMILIES; ++i) {
		char path[64];

		snprintf(path, sizeof(path), "/user/fonts/limit-%02u/family.txt", (unsigned int)i);
		CHECK_EQ(fs_unlink(path), 0);
		snprintf(path, sizeof(path), "/user/fonts/limit-%02u", (unsigned int)i);
		CHECK_EQ(fs_unlink(path), 0);
	}
	c = read_ok(NULL);
	if (c) {
		check_user(c);
		fonts_catalog_destroy(c);
	}
}

/* A stack.txt of about 8 KiB, its settings at the end: the block, its comment's length at *len
 * (the settings, their NUL included, follow) */
static char *big_stack(size_t *len)
{
	static const char line[] = "# a comment line that fills the file past many chunks\n";
	const size_t tail = sizeof(s_user_stack);
	char *big = k_malloc(8192);

	*len = 0;
	CHECK(big != NULL);
	if (!big)
		return NULL;
	/* Comment lines up to the room the settings, their NUL included, need after them */
	while (*len + tail + sizeof(line) <= 8192) {
		memcpy(big + *len, line, sizeof(line) - 1);
		*len += sizeof(line) - 1;
	}
	memcpy(big + *len, s_user_stack, tail);
	return big;
}

/* A file read in many chunks, with its settings at the end: whole, so the families are
 * swapped as its last lines say */
static void many_chunks(void)
{
	struct fonts_catalog *c;
	size_t len;
	char *big = big_stack(&len);

	if (!big)
		return;
	put("/user/fonts/stack.txt", big);
	k_free(big);
	c = read_ok(NULL);
	if (c) {
		check_swapped(c);
		fonts_catalog_destroy(c);
	}
	rm("/user/fonts/stack.txt");
}

/* The system image's directories that are no families, fonts/loose and one of a name too long
 * for an id (CMakeLists.txt): no difference at any read, and none at the count's bound. With
 * the count full and every system family replaced, the read succeeds; with one system family
 * left to stand for itself, it is the one too many, wherever the others come in the traversal */
static void loose_at_bound(void)
{
	static const char *const ids[] = { "noto-sans-sc", "material-symbols" };
	static const char *const texts[] = { s_plain, s_icons };
	struct fonts_request q = { .lang = "en",
				   .family = "material-symbols",
				   .weight = 500,
				   .size = 54,
				   .path = "test",
				   .line = 1 };
	struct fonts_catalog *c;
	struct fonts_result r;
	struct fs_dirent st;
	size_t i;

	/* Both on /sys as the build puts them: readme.txt a file in each, family.txt in neither */
	CHECK_EQ(fs_stat("/sys/fonts/loose/readme.txt", &st), 0);
	CHECK_EQ(st.type, FS_DIR_ENTRY_FILE);
	CHECK_EQ(fs_stat("/sys/fonts/" LONG_ID "/readme.txt", &st), 0);
	CHECK_EQ(st.type, FS_DIR_ENTRY_FILE);
	CHECK_EQ(fs_stat("/sys/fonts/loose/family.txt", &st), -ENOENT);
	CHECK_EQ(fs_stat("/sys/fonts/" LONG_ID "/family.txt", &st), -ENOENT);
	/* With instrument-sans of the fixture that makes three; thirteen more fill the count */
	for (i = 0; i < ARRAY_SIZE(ids); ++i) {
		char dir[48], path[64];

		snprintf(dir, sizeof(dir), "/user/fonts/%s", ids[i]);
		mkdir(dir);
		snprintf(path, sizeof(path), "%s/family.txt", dir);
		put(path, texts[i]);
	}
	for (i = 0; i < FONTS_FAMILIES - 3; ++i) {
		char dir[48], path[64];

		snprintf(dir, sizeof(dir), "/user/fonts/limit-%02u", (unsigned int)i);
		mkdir(dir);
		snprintf(path, sizeof(path), "%s/family.txt", dir);
		put(path, s_plain);
	}
	c = read_ok(NULL);
	if (c) {
		q.family = "limit-05";
		q.size = 24;
		CHECK_EQ(fonts_resolve(c, &q, &r, NULL), FONTS_OK);
		CHECK_EQ(r.count, 3);
		CHECK_STR(r.faces[0].path, "S:fonts/limit-05/Plain.ttf");
		q.family = "material-symbols";
		q.size = 54;
		CHECK_EQ(fonts_resolve(c, &q, &r, NULL), FONTS_OK);
		CHECK_LIST(&r, 54, "S:fonts/material-symbols/UserIcon.ttf");
		fonts_catalog_destroy(c);
	}
	handles_free("with the families at the count");
	/* The user's icons gone and a fourteenth of the test's in their place: the count is full
	 * when the system's material-symbols, not replaced, is reached */
	rm("/user/fonts/material-symbols/family.txt");
	rm("/user/fonts/material-symbols");
	mkdir("/user/fonts/limit-13");
	put("/user/fonts/limit-13/family.txt", s_plain);
	read_fails(NULL, FONTS_LIMIT, "S:fonts/material-symbols/family.txt", 0, 0,
		   "the system's family beyond the count");
	handles_free("after the count's limit, once more");
	/* Gone, the catalog is the fixture's again */
	for (i = 0; i < FONTS_FAMILIES - 2; ++i) {
		char path[64];

		snprintf(path, sizeof(path), "/user/fonts/limit-%02u/family.txt", (unsigned int)i);
		CHECK_EQ(fs_unlink(path), 0);
		snprintf(path, sizeof(path), "/user/fonts/limit-%02u", (unsigned int)i);
		CHECK_EQ(fs_unlink(path), 0);
	}
	rm("/user/fonts/noto-sans-sc/family.txt");
	rm("/user/fonts/noto-sans-sc");
	c = read_ok(NULL);
	if (c) {
		check_user(c);
		fonts_catalog_destroy(c);
	}
}

/* Stopped within the traversal of a directory whose entries are no families: asked after its
 * second entry, the read ends there, with no file opened and nothing kept */
static void stopped_traversing(void)
{
	struct font_catalog_error e;
	struct fonts_catalog *c = NULL;
	enum font_catalog_status status;

	mkdir("/user/faces/" SPARSE);
	mkdir(SPARSE_DIR);
	put(SPARSE_DIR "/a.txt", "a");
	put(SPARSE_DIR "/b.txt", "b");
	put(SPARSE_DIR "/c.txt", "c");
	watch_begin();
	status = read(SPARSE, &c, &e, stop_traversing, NULL);
	watch_end();
	CHECK_EQ(status, FONT_CATALOG_CANCELLED);
	CHECK(c == NULL);
	CHECK_EQ(e.error, FONTS_OK);
	/* Asked at the second entry, which is no family, not at the directory's end */
	CHECK_EQ(s_readdirs, 2);
	CHECK_EQ(s_opens, 0);
	CHECK_EQ(test_alloc_live(), 0);
	handles_free("after a stop within a traversal");
}

/* Stopped within a file read in many chunks: the 8 KiB stack.txt, which the fixture's family is
 * read before, is stopped after one read of it and after three, 1024 bytes each and well before
 * its tail. At either stop no more of it is read, not even the probe for its end, nor is
 * anything else, and nothing of it is kept; the read after it, whole, takes the tail */
static void stopped_reading(void)
{
	static const unsigned int chunks[] = { 1, 3 };
	struct font_catalog_error e;
	struct fonts_catalog *c = NULL;
	enum font_catalog_status status;
	size_t len, i;
	char *big = big_stack(&len);

	if (!big)
		return;
	put("/user/fonts/stack.txt", big);
	k_free(big);
	CHECK(len > 4 * CHUNK);
	s_target = "/user/fonts/stack.txt";
	for (i = 0; i < ARRAY_SIZE(chunks); ++i) {
		unsigned int n = chunks[i];

		s_stop_chunks = n;
		watch_begin();
		status = read(NULL, &c, &e, stop_reading, NULL);
		watch_end();
		CHECK_EQ(status, FONT_CATALOG_CANCELLED);
		CHECK(c == NULL);
		CHECK_EQ(e.error, FONTS_OK);
		CHECK_EQ(e.reason, 0);
		CHECK_EQ(e.line, 0);
		CHECK_STR(e.path, "");
		/* Opened once, the family once before it; read n chunks of it and no more */
		CHECK_EQ(opens_of("/user/fonts/stack.txt"), 1);
		CHECK_EQ(opens_of("/user/fonts/instrument-sans/family.txt"), 1);
		CHECK(s_reads_before > 0);
		CHECK_EQ(s_target_reads, n);
		CHECK_EQ(s_target_bytes, n * CHUNK);
		CHECK_EQ(s_reads, s_reads_before + n);
		CHECK_EQ(test_alloc_live(), 0);
		printf("  stopped in stack.txt after %u reads, %u bytes\n", s_target_reads,
		       (unsigned int)s_target_bytes);
	}
	s_target = NULL;
	/* The read whole after the stops: the families swapped as the tail says */
	c = read_ok(NULL);
	if (c) {
		check_swapped(c);
		fonts_catalog_destroy(c);
	}
	rm("/user/fonts/stack.txt");
	handles_free("after stops within a read");
}

/* One read with an argument the reader must refuse: no catalog, whatever *catalog held, the
 * error said, and no allocation for it */
static void refused(const struct fonts_pack *packs, size_t count, const struct fonts_memory *mem,
		    enum fonts_error error, const char *path, const char *what)
{
	/* Storage aligned for any object, standing in for a catalog the read must hand back none
	 * of */
	static max_align_t sentinel;
	struct font_catalog_error e = { FONTS_STYLE, -EIO, 99, "stale" };
	struct fonts_catalog *out = (struct fonts_catalog *)&sentinel;
	enum font_catalog_status status;

	alloc_reset();
	status = font_catalog_read(7, NULL, packs, count, mem, NULL, NULL, &out, &e);
	if (status != FONT_CATALOG_FAILED || out != NULL || e.error != error || e.line != 0 ||
	    e.reason != 0 || strcmp(e.path, path) || test_alloc_calls()) {
		printf("  FAIL %s: %s, catalog %s, %s at %s:%u (%d), %d allocations; wanted %s at "
		       "%s, no catalog, none\n",
		       what, status == FONT_CATALOG_FAILED ? "failed" : "not failed",
		       out ? "kept" : "none", words(status, &e), e.path, e.line, e.reason,
		       test_alloc_calls(), fonts_message(error), path);
		test_failures++;
	}
	CHECK_EQ(test_alloc_live(), 0);
}

/* Arguments the read cannot take: refused before anything is allocated, opened or read */
static void invalid_inputs(void)
{
	static struct fonts_pack packs[FONTS_PACKS + 1];
	const struct fonts_memory no_alloc = { NULL, test_mem.free };

	for (size_t i = 0; i < ARRAY_SIZE(packs); ++i)
		packs[i] = s_packs[0];
	watch_begin();
	refused(s_packs, 2, &no_alloc, FONTS_VALUE, "", "no allocator");
	refused(NULL, 1, &test_mem, FONTS_VALUE, "", "no pack array for a count");
	packs[0].text.bytes = NULL;
	packs[0].text.len = 4;
	refused(packs, 1, &test_mem, FONTS_VALUE, "S:lang/en.txt", "a pack without its bytes");
	packs[0] = s_packs[0];
	packs[0].text.len = FONTS_TEXT + 1;
	refused(packs, 1, &test_mem, FONTS_LIMIT, "S:lang/en.txt", "a pack beyond the text bound");
	packs[0] = s_packs[0];
	packs[0].lang = NULL;
	refused(packs, 1, &test_mem, FONTS_VALUE, "S:lang/en.txt", "a pack without a language");
	packs[0] = s_packs[0];
	refused(packs, FONTS_PACKS + 1, &test_mem, FONTS_LIMIT, "S:lang/en.txt",
		"a pack beyond the count");
	watch_end();
	CHECK_EQ(s_opens, 0);
	CHECK_EQ(s_reads, 0);
	CHECK_EQ(s_readdirs, 0);
}

void test_reader(void)
{
	static const char *const bad_faces[] = {
		"",
		".",
		"..",
		"../x",
		"a/b",
		"/a",
		".hidden",
		"a\\b",
		"a:b",
		"faces/",
		"abcdefghijklmnopqrstuvwxyz012345",
	};
	struct font_catalog_error e, kept;
	struct fonts_catalog *c, *other;
	struct fonts_request q = { .lang = "en",
				   .family = "material-symbols",
				   .weight = 500,
				   .size = 54,
				   .path = "test",
				   .line = 1 };
	struct fonts_result r;
	size_t asks, steps, i;

	packs();
	handles_free("before any read");
	invalid_inputs();

	/* Without /user, and with a face that has no fonts of its own: the system's catalog, its
	 * directories that are no families making no difference */
	c = read_ok(NULL);
	if (c) {
		check_system(c);
		fonts_catalog_destroy(c);
		CHECK_EQ(test_alloc_live(), 0);
	}
	c = read_ok(FACE);
	if (c) {
		check_system(c);
		fonts_catalog_destroy(c);
	}
	c = read_ok("minimal");
	if (c) {
		check_system(c);
		fonts_catalog_destroy(c);
	}
	/* A face that is not one safe name fails before anything is read, with no path */
	for (i = 0; i < ARRAY_SIZE(bad_faces); ++i)
		read_fails(bad_faces[i], FONTS_VALUE, "", 0, 0, "a bad face");

	user_begin();
	if (!s_user_mounted)
		goto out;
	handles_free("/user mounted");
	fixture();

	/* With the face: the face's Noto stands in for the user's broken one, unread */
	c = read_ok(FACE);
	if (c) {
		check_face(c);
		fonts_catalog_destroy(c);
		CHECK_EQ(test_alloc_live(), 0);
	}
	/* Without it: the user's broken one is the one chosen, over the system's good one, and
	 * its path and line are the error's, which stays the caller's through other reads */
	read_fails(NULL, FONTS_VALUE, "S:fonts/noto-sans-sc/family.txt", 3, 0,
		   "a broken /user family");
	alloc_reset();
	CHECK_EQ(font_catalog_read(7, NULL, s_packs, 2, &test_mem, NULL, NULL, &other, &kept),
		 FONT_CATALOG_FAILED);
	other = read_ok(FACE);
	fonts_catalog_destroy(other);
	CHECK_EQ(kept.error, FONTS_VALUE);
	CHECK_EQ(kept.line, 3);
	CHECK_STR(kept.path, "S:fonts/noto-sans-sc/family.txt");
	/* With no error wanted: nothing kept all the same */
	alloc_reset();
	CHECK_EQ(font_catalog_read(7, NULL, s_packs, 2, &test_mem, NULL, NULL, &other, NULL),
		 FONT_CATALOG_FAILED);
	CHECK(other == NULL);
	CHECK_EQ(test_alloc_live(), 0);
	handles_free("after a broken family");
	/* Gone, the user's family alone replaces the system's: face and fonts are apart */
	rm("/user/fonts/noto-sans-sc/family.txt");
	rm("/user/fonts/noto-sans-sc");
	c = read_ok(NULL);
	if (c) {
		check_user(c);
		fonts_catalog_destroy(c);
	}

	/* A directory of /user/fonts that is no family fails, over the system's good one; the
	 * description put there makes the retry succeed, with the family replaced */
	mkdir("/user/fonts/material-symbols");
	read_fails(NULL, FONTS_MISSING, "S:fonts/material-symbols/family.txt", 0, -ENOENT,
		   "a family without a description");
	handles_free("after a missing description");
	put("/user/fonts/material-symbols/family.txt", s_icons);
	c = read_ok(NULL);
	if (c) {
		CHECK_EQ(fonts_resolve(c, &q, &r, NULL), FONTS_OK);
		CHECK_LIST(&r, 54, "S:fonts/material-symbols/UserIcon.ttf");
		fonts_catalog_destroy(c);
	}
	rm("/user/fonts/material-symbols/family.txt");
	rm("/user/fonts/material-symbols");
	/* A directory name too long for a family id is no family, with its description */
	mkdir("/user/fonts/" LONG_ID);
	put("/user/fonts/" LONG_ID "/family.txt", s_icons);
	read_fails(NULL, FONTS_VALUE, "S:fonts/" LONG_ID "/family.txt", 0, 0, "a long id");
	rm("/user/fonts/" LONG_ID "/family.txt");
	rm("/user/fonts/" LONG_ID);
	/* The face's family without a description fails too, under its own path; with it, the
	 * face's Instrument Sans stands in for the user's */
	mkdir("/user/faces/" FACE "/fonts/instrument-sans");
	read_fails(FACE, FONTS_MISSING, "S:faces/" FACE "/fonts/instrument-sans/family.txt", 0,
		   -ENOENT, "a face's family without a description");
	put("/user/faces/" FACE "/fonts/instrument-sans/family.txt", s_face_inst);
	c = read_ok(FACE);
	if (c) {
		resolve(c, "en", "body", &r);
		CHECK_LIST(&r, 24, FACE_INST("FaceI500.ttf"), FACE_FONT("Face400.ttf"));
		fonts_catalog_destroy(c);
	}
	rm("/user/faces/" FACE "/fonts/instrument-sans/family.txt");
	rm("/user/faces/" FACE "/fonts/instrument-sans");

	user_overrides();
	failing_chosen();
	too_many();
	loose_at_bound();
	many_chunks();

	/* The reader asks whether to stop at every point of the traversal and of the reads;
	 * stopped at any of them it hands back no catalog, no block and a clear error */
	s_asked = 0;
	s_stop_at = 0;
	c = NULL;
	CHECK_EQ(read(FACE, &c, &e, stop_at, NULL), FONT_CATALOG_READY);
	if (c) {
		check_face(c);
		fonts_catalog_destroy(c);
	}
	asks = s_asked;
	CHECK(asks > 10);
	for (i = 1; i <= asks; ++i) {
		struct fonts_catalog *none = NULL;

		s_asked = 0;
		s_stop_at = (unsigned int)i;
		CHECK_EQ(read(FACE, &none, &e, stop_at, NULL), FONT_CATALOG_CANCELLED);
		CHECK(none == NULL);
		CHECK_EQ(e.error, FONTS_OK);
		CHECK_EQ(e.reason, 0);
		CHECK_STR(e.path, "");
		CHECK_EQ(test_alloc_live(), 0);
	}
	s_stop_at = 0;
	printf("  %u points to stop\n", asks);
	handles_free("after cancellations");
	/* And within the traversal itself, and within a read of many chunks */
	stopped_traversing();
	stopped_reading();

	/* The allocator failing at each of the read's allocations: no catalog, no block kept */
	c = read_ok(FACE);
	if (c) {
		fonts_catalog_destroy(c);
		steps = (size_t)test_alloc_calls();
		for (i = 0; i < steps; ++i) {
			struct fonts_catalog *none = NULL;

			alloc_reset();
			test_fail_at = (int)i;
			CHECK_EQ(font_catalog_read(7, FACE, s_packs, 2, &test_mem, never, NULL,
						   &none, &e),
				 FONT_CATALOG_FAILED);
			CHECK(none == NULL);
			CHECK_EQ(e.error, FONTS_MEMORY);
			CHECK_EQ(e.reason, 0);
			CHECK_STR(e.path, "");
			CHECK_EQ(test_alloc_live(), 0);
		}
		printf("  %u allocations in a read\n", (unsigned int)steps);
	}
	handles_free("after allocation failures");
	/* And a clean read after all of them, the catalog intact */
	c = read_ok(FACE);
	if (c) {
		check_face(c);
		fonts_catalog_destroy(c);
		CHECK_EQ(test_alloc_live(), 0);
	}

	/* The whole read on a thread with the resource worker's stack, over a pattern that
	 * tells how much of it the read touched */
	memset(K_THREAD_STACK_BUFFER(s_worker_stack), 0xaa, K_THREAD_STACK_SIZEOF(s_worker_stack));
	alloc_reset();
	k_thread_create(&s_worker, s_worker_stack, K_THREAD_STACK_SIZEOF(s_worker_stack), worker,
			NULL, NULL, NULL, 7, 0, K_NO_WAIT);
	CHECK_EQ(k_thread_join(&s_worker, K_FOREVER), 0);
	CHECK_EQ(s_worker_status, FONT_CATALOG_READY);
	CHECK_EQ(test_alloc_live(), 0);
	printf("  the read touched %u bytes of the worker's %u\n",
	       (unsigned int)(K_THREAD_STACK_SIZEOF(s_worker_stack) - untouched()),
	       (unsigned int)K_THREAD_STACK_SIZEOF(s_worker_stack));
	CHECK(untouched() > 4096);

out:
	user_end();
	/* /user gone again: the system's catalog, as before */
	c = read_ok(NULL);
	if (c) {
		check_system(c);
		fonts_catalog_destroy(c);
	}
	handles_free("at the end");
	for (i = 0; i < ARRAY_SIZE(s_pack_bytes); ++i)
		k_free(s_pack_bytes[i]);
}
