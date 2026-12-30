// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Read the font catalog's descriptions from the resource volumes for the resource worker
 * (zephyr/font_catalog.h).
 */
#include "zephyr/font_catalog.h"
#include "resources/path.h"
#include <zephyr/fs/fs.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define USER_ROOT     "/user"
#define SYS_ROOT      "/sys"
#define FACES_DIR     "faces"
#define FONTS_DIR     "fonts"
#define FONTS_LOGICAL "S:fonts"
#define FAMILY_FILE   "family.txt"

/*
 * A RAM image has every family on /user. What /sys has may be another version's, whose descriptions
 * would fail this one's catalog, and /sys may not be there at all: its fonts are not looked at
 */
#define SYS_FONTS (!IS_ENABLED(CONFIG_JANUS_RAM_IMAGE))

/* Bytes read at a time from a file: between them the caller is asked whether to stop */
#define CHUNK 1024u

/* A path on a volume: the mount, "/faces/<id>/fonts" or "/fonts", a directory name of at most
 * MAX_FILE_NAME bytes and "/family.txt" */
#define PHYS_BYTES                                                                      \
	(sizeof(USER_ROOT "/" FACES_DIR "//" FONTS_DIR "//" FAMILY_FILE) + FONTS_NAME + \
	 MAX_FILE_NAME)

/*
 * One read's state, in one block of the allocator's: what the catalog's input points at, the
 * ids and the logical paths, lives here until the catalog is built, and the frames stay small
 * enough for the resource worker's stack.
 */
struct read {
	const struct fonts_memory *mem;
	font_catalog_cancelled_fn cancelled;
	void *context;
	/* cancelled() said to stop */
	bool halted;
	struct font_catalog_error *error;

	struct fonts_input input;
	struct fonts_source sources[FONTS_SOURCES];
	struct fonts_family_text families[FONTS_FAMILIES];
	/* stack.txt and styles.txt of each source */
	struct fonts_text stack[FONTS_SOURCES], styles[FONTS_SOURCES];
	/* Every block taken for a file, released at the end */
	char *blocks[FONTS_FAMILIES + 2u * FONTS_SOURCES];
	size_t block_count;
	/* The families selected so far, from the directories of higher precedence */
	size_t selected;
	/* What the input points at: the family.txt of family i, then stack.txt and styles.txt of
	 * source i at FONTS_FAMILIES + 2 i and FONTS_FAMILIES + 2 i + 1 */
	char ids[FONTS_FAMILIES][FONTS_NAME];
	char paths[FONTS_FAMILIES + 2u * FONTS_SOURCES][FONTS_PATH];
	/* The face's id, and its logical directory "S:faces/<id>/fonts"; empty without a face */
	char face[FONTS_NAME];
	char face_dir[FONTS_PATH];
};

/* Whether the caller said to stop; asked once at most */
static bool stopped(struct read *r)
{
	if (!r->halted && r->cancelled && r->cancelled(r->context))
		r->halted = true;
	return r->halted;
}

/* Note the first failure in e, when there is none yet: the first is the one kept */
static void note(struct font_catalog_error *e, enum fonts_error error, const char *path,
		 uint32_t line, int reason)
{
	if (e->error != FONTS_OK)
		return;
	*e = (struct font_catalog_error){ error, reason, line, "" };
	if (path && strlen(path) < FONTS_PATH)
		strcpy(e->path, path);
}

/* Note the first failure in the caller's error, when there is one: the first is the one kept.
 * -1 for the callers to return */
static int failed(struct read *r, enum fonts_error error, const char *path, uint32_t line,
		  int reason)
{
	note(r->error, error, path, line, reason);
	return -1;
}

/* A file system failure is the allocator's out of memory when that is what ran out, and a
 * directory or file that could not be used otherwise */
static enum fonts_error fs_error(int rc)
{
	return rc == -ENOMEM ? FONTS_MEMORY : FONTS_MISSING;
}

static int failed_fs(struct read *r, const char *path, int rc)
{
	return failed(r, fs_error(rc), path, 0, rc);
}

/* The catalog's own failure, its path copied before the input is released: the path of a
 * language pack is the caller's and may be longer than the catalog's paths */
static void failed_catalog(struct read *r, const struct fonts_diagnostic *d)
{
	failed(r, d->error, d->path && strlen(d->path) < FONTS_PATH ? d->path : NULL, d->line, 0);
}

/* Join the parts with "/" into out; false when it does not fit */
static bool join(char *out, size_t cap, const char *a, const char *b, const char *c)
{
	int n = c ? snprintf(out, cap, "%s/%s/%s", a, b, c) : snprintf(out, cap, "%s/%s", a, b);

	return n > 0 && (size_t)n < cap;
}

/* The length of the open file, when the catalog can hold it */
static int measure(struct read *r, struct fs_file_t *file, const char *path, size_t *size)
{
	off_t end;
	int rc = fs_seek(file, 0, FS_SEEK_END);

	if (!rc) {
		end = fs_tell(file);
		if (end < 0)
			rc = (int)end;
		else if ((size_t)end > FONTS_TEXT)
			return failed(r, FONTS_LIMIT, path, 0, 0);
	}
	if (!rc)
		rc = fs_seek(file, 0, FS_SEEK_SET);
	if (rc)
		failed_fs(r, path, rc);
	*size = rc ? 0 : (size_t)end;
	return rc ? -1 : 1;
}

/*
 * Read size bytes of the open file into one block, a chunk at a time, asking between them
 * whether to stop. A file that ends early, or goes on past its length, is not the one measured.
 */
static int read_all(struct read *r, struct fs_file_t *file, size_t size, const char *path,
		    char **bytes)
{
	char *buf = r->mem->alloc(size + 1);
	size_t at = 0;
	ssize_t n;

	if (!buf)
		return failed(r, FONTS_MEMORY, NULL, 0, 0);
	while (at < size && !stopped(r)) {
		n = fs_read(file, buf + at, MIN(CHUNK, size - at));
		if (n <= 0) {
			int reason = n < 0 ? (int)n : -EIO;

			r->mem->free(buf);
			return failed(r, fs_error(reason), path, 0, reason);
		}
		at += n;
	}
	if (at < size) {
		r->mem->free(buf);
		return -1;
	}
	n = fs_read(file, buf + size, 1);
	if (n) {
		int reason = n < 0 ? (int)n : 0;

		r->mem->free(buf);
		return n < 0 ? failed(r, fs_error(reason), path, 0, reason) :
			       failed(r, FONTS_LIMIT, path, 0, 0);
	}
	buf[size] = '\0';
	*bytes = buf;
	return 1;
}

/*
 * Read the file at physical whole, naming it by path when it fails: at most FONTS_TEXT bytes,
 * in one block of the allocator's. 1 read, 0 when there is no such file, -1 failed or stopped.
 */
static int slurp(struct read *r, const char *physical, const char *path, char **bytes, size_t *len)
{
	struct fs_file_t file;
	size_t size = 0;
	int rc, out;

	if (stopped(r))
		return -1;
	fs_file_t_init(&file);
	rc = fs_open(&file, physical, FS_O_READ);
	if (rc == -ENOENT)
		return 0;
	if (rc)
		return failed_fs(r, path, rc);
	out = measure(r, &file, path, &size);
	if (out > 0)
		out = read_all(r, &file, size, path, bytes);
	rc = fs_close(&file);
	if (rc) {
		if (out > 0)
			r->mem->free(*bytes);
		out = failed_fs(r, path, rc);
	}
	if (out > 0)
		*len = size;
	return out;
}

/* A source of the catalog's input at the end: its families are those selected from now on */
static struct fonts_source *source(struct read *r, const char *dir)
{
	struct fonts_source *src = &r->sources[r->input.source_count++];

	*src = (struct fonts_source){ .dir = dir, .families = &r->families[r->selected] };
	return src;
}

/* A source that gave nothing is no source; it is the last one */
static void drop_if_empty(struct read *r, const struct fonts_source *src)
{
	if (!src->family_count && !src->stack && !src->styles)
		r->input.source_count--;
}

/* Whether name is a family already selected from a directory of higher precedence */
static bool selected(const struct read *r, const char *name)
{
	for (size_t i = 0; i < r->selected; ++i)
		if (!strcmp(r->ids[i], name))
			return true;
	return false;
}

/* Make the family description read the next family of src, with the id of its directory */
static void select(struct read *r, struct fonts_source *src, const char *id, const char *path,
		   char *bytes, size_t len)
{
	size_t n = r->selected++;
	struct fonts_family_text *family = &r->families[n];

	strcpy(r->ids[n], id);
	strcpy(r->paths[n], path);
	family->id = r->ids[n];
	family->text = (struct fonts_text){ r->paths[n], bytes, len };
	r->blocks[r->block_count++] = bytes;
	src->family_count++;
}

/* Whether the directory name of dir_path holds a family.txt, looked up without reading it: 1
 * there, else the file system's reason, a negative errno, -ENOENT when it is not there */
static int holds(const char *dir_path, const char *name)
{
	char file_path[PHYS_BYTES];
	struct fs_dirent st;
	int rc;

	if (!join(file_path, sizeof(file_path), dir_path, name, FAMILY_FILE))
		return -ENAMETOOLONG;
	rc = fs_stat(file_path, &st);
	return rc ? rc : 1;
}

bool font_catalog_user(const char *face)
{
	char dir[PHYS_BYTES];
	struct fs_dirent st;

	if (!resource_overrides())
		return false;
	if (fs_stat(USER_ROOT "/" FONTS_DIR, &st) != -ENOENT)
		return true;
	if (!face)
		return false;
	return snprintf(dir, sizeof(dir), USER_ROOT "/" FACES_DIR "/%s/" FONTS_DIR, face) >=
		       (int)sizeof(dir) ||
	       fs_stat(dir, &st) != -ENOENT;
}

/*
 * Whether a file of a list the catalog resolved may be staged from wherever the worker finds
 * it, or has to come from /user. path is as the catalog names it, S:fonts/<family>/<file> or
 * S:faces/<face>/fonts/<family>/<file>. A family of /user replaces the family of the system
 * image of the same id whole, as the reader selected it, so each of its files is /user's, and
 * one missing there is not taken from the system image, where a file of the same name may be:
 * a worker opening files by path alone falls back to it. The family is /user's when its
 * directory there holds family.txt, which a /user that is not mounted never does, and no family
 * is in a build that does not read overrides. FONTS_OK
 * when the file may be staged as any other, FONTS_MISSING when the family is /user's and the
 * file is not there, and what a lookup that failed otherwise says. Nothing is read.
 */
enum fonts_error font_catalog_member(const char *path)
{
	char dir[PHYS_BYTES];
	char file[PHYS_BYTES];
	struct fs_dirent st;
	const char *family, *name;
	int rc;

	/* What the path names below the volume root: "fonts/<family>/<file>" or
	 * "faces/<face>/fonts/<family>/<file>". Anything else is no family's file. */
	if (!strncmp(path, "S:" FONTS_DIR "/", sizeof("S:" FONTS_DIR "/") - 1)) {
		family = path + sizeof("S:" FONTS_DIR "/") - 1;
	} else {
		if (strncmp(path, "S:" FACES_DIR "/", sizeof("S:" FACES_DIR "/") - 1))
			return FONTS_OK;
		family = strstr(path, "/" FONTS_DIR "/");
		if (!family)
			return FONTS_OK;
		family += sizeof("/" FONTS_DIR "/") - 1;
	}
	name = strchr(family, '/');
	if (!name || !name[1])
		return FONTS_VALUE;
	if (!resource_overrides())
		return FONTS_OK;
	/* "/user/<family directory>" and the file after it */
	if (snprintf(dir, sizeof(dir), USER_ROOT "/%s", path + 2) >= (int)sizeof(dir))
		return FONTS_LIMIT;
	name = strrchr(dir, '/') + 1;
	*strrchr(dir, '/') = '\0';
	/* The family is /user's when its directory there holds family.txt, as the
	 * reader selected it; a /user that is not mounted is one without it */
	if (snprintf(file, sizeof(file), "%s/" FAMILY_FILE, dir) >= (int)sizeof(file))
		return FONTS_LIMIT;
	rc = fs_stat(file, &st);
	if (rc == -ENOENT)
		return FONTS_OK;
	if (rc)
		return fs_error(rc);
	if (snprintf(file, sizeof(file), "%s/%s", dir, name) >= (int)sizeof(file))
		return FONTS_LIMIT;
	rc = fs_stat(file, &st);
	return rc ? fs_error(rc) : FONTS_OK;
}

/* Whether name is one safe path segment, as a family id has to be */
static bool segment(const char *name)
{
	return resource_path(name) && !strchr(name, '/');
}

/*
 * The family directories under <mount>/<relative>, in the file system's order, for source src;
 * logical is the directory's path in the catalog. A directory whose name is a family already
 * selected is passed over unread, and so is one whose name is not a safe path segment. A
 * directory without family.txt is no family on the system image, and one whose name or number
 * the catalog cannot hold is told apart from a family by a lookup of that file, not a read;
 * with user, a directory without family.txt fails the read: a family of /user stands on its
 * own. The caller is asked whether to stop at every entry, the ones no family too. 1 scanned,
 * 0 when the directory is not there and may not be, -1 failed or stopped.
 */
static int families(struct read *r, const char *mount, const char *relative, const char *logical,
		    bool user, bool optional, struct fonts_source *src)
{
	char dir_path[PHYS_BYTES];
	char file_path[PHYS_BYTES];
	char path[FONTS_PATH];
	struct fs_dir_t dir;
	struct fs_dirent entry;
	const char *at;
	char *bytes;
	size_t len;
	bool fits, named;
	int rc, out = 1;

	if (stopped(r))
		return -1;
	if (!join(dir_path, sizeof(dir_path), mount, relative, NULL))
		return failed(r, FONTS_LIMIT, logical, 0, 0);
	fs_dir_t_init(&dir);
	rc = fs_opendir(&dir, dir_path);
	if (rc == -ENOENT && optional)
		return 0;
	if (rc)
		return failed_fs(r, logical, rc);
	for (;;) {
		rc = fs_readdir(&dir, &entry);
		if (rc) {
			out = failed_fs(r, logical, rc);
			break;
		}
		if (!entry.name[0])
			break;
		if (stopped(r)) {
			out = -1;
			break;
		}
		if (entry.type != FS_DIR_ENTRY_DIR || selected(r, entry.name))
			continue;
		if (!segment(entry.name)) {
			/* Joined nowhere: a directory of /user that is no family fails the read */
			if (user) {
				out = failed(r, FONTS_VALUE, logical, 0, 0);
				break;
			}
			continue;
		}
		/* The description's logical path, when the catalog can hold it */
		fits = join(path, sizeof(path), logical, entry.name, FAMILY_FILE);
		at = fits ? path : logical;
		named = strlen(entry.name) < FONTS_NAME;
		if (!named || r->selected >= FONTS_FAMILIES) {
			/* Not a family the catalog can hold: with a description it is one too many,
			 * or one of an id too long, and is not read; without one it is no family on
			 * the system image, and of /user a family that lacks its description */
			rc = holds(dir_path, entry.name);
			if (rc > 0)
				out = failed(r,
					     r->selected >= FONTS_FAMILIES ? FONTS_LIMIT :
									     FONTS_VALUE,
					     at, 0, 0);
			else if (rc != -ENOENT)
				out = failed_fs(r, at, rc);
			else if (user)
				out = failed(r, FONTS_MISSING, at, 0, -ENOENT);
			if (out < 0)
				break;
			continue;
		}
		if (!join(file_path, sizeof(file_path), dir_path, entry.name, FAMILY_FILE)) {
			out = failed(r, FONTS_LIMIT, logical, 0, 0);
			break;
		}
		out = slurp(r, file_path, at, &bytes, &len);
		if (out < 0)
			break;
		if (!out && !user) {
			out = 1;
			continue;
		}
		if (!out) {
			out = failed(r, FONTS_MISSING, at, 0, -ENOENT);
			break;
		}
		select(r, src, entry.name, path, bytes, len);
	}
	rc = fs_closedir(&dir);
	if (rc && out > 0)
		out = failed_fs(r, logical, rc);
	return out;
}

/*
 * stack.txt and styles.txt of <mount>/<relative> for source src, the source of index i: each
 * on its own, one that is there replaces the lower source's whole. Only those still wanted, bit
 * k of *wanted for names[k], are opened: one a higher source gave is never read here. When
 * optional, one that is not there leaves the lower source's in place; else it must be there.
 */
static int globals(struct read *r, const char *mount, const char *relative, const char *logical,
		   bool optional, unsigned int *wanted, struct fonts_source *src)
{
	static const char *const names[] = { "stack.txt", "styles.txt" };
	const size_t i = src - r->sources;
	const struct fonts_text **slot[] = { &src->stack, &src->styles };
	struct fonts_text *text[] = { &r->stack[i], &r->styles[i] };
	char physical[PHYS_BYTES];
	char *bytes;
	size_t len;
	int out = 1;

	for (size_t k = 0; k < 2 && out > 0; ++k) {
		char *path = r->paths[FONTS_FAMILIES + 2u * i + k];

		if (!(*wanted & (1u << k)))
			continue;
		if (!join(physical, sizeof(physical), mount, relative, names[k]) ||
		    !join(path, FONTS_PATH, logical, names[k], NULL)) {
			out = failed(r, FONTS_LIMIT, logical, 0, 0);
			break;
		}
		out = slurp(r, physical, path, &bytes, &len);
		if (out > 0) {
			*text[k] = (struct fonts_text){ path, bytes, len };
			*slot[k] = text[k];
			*wanted &= ~(1u << k);
			r->blocks[r->block_count++] = bytes;
		} else if (!out && !optional) {
			out = failed(r, FONTS_MISSING, path, 0, -ENOENT);
		} else if (!out) {
			out = 1;
		}
	}
	return out;
}

/* Everything the catalog is built from, in the order of precedence: a face's own families,
 * then /user/fonts, then /sys/fonts; the global files come from /user where it has them. Without
 * overrides (resources/path.h) nothing of /user is looked at */
static int collect(struct read *r)
{
	char relative[FONTS_NAME + sizeof(FACES_DIR "/" FONTS_DIR "/")];
	struct fonts_source *src;
	unsigned int wanted = 3;
	int out = 0;

	if (r->face[0]) {
		/* Both fit: the id is one name shorter than FONTS_NAME */
		join(relative, sizeof(relative), FACES_DIR, r->face, FONTS_DIR);
		src = source(r, r->face_dir);
		if (resource_overrides())
			out = families(r, USER_ROOT, relative, r->face_dir, true, true, src);
		if (out >= 0 && SYS_FONTS)
			out = families(r, SYS_ROOT, relative, r->face_dir, false, true, src);
		if (out < 0)
			return -1;
		drop_if_empty(r, src);
	}
	if (resource_overrides()) {
		src = source(r, FONTS_LOGICAL);
		out = families(r, USER_ROOT, FONTS_DIR, FONTS_LOGICAL, true, true, src);
		if (out > 0)
			out = globals(r, USER_ROOT, FONTS_DIR, FONTS_LOGICAL, true, &wanted, src);
		if (out < 0)
			return -1;
		drop_if_empty(r, src);
	}
	if (!SYS_FONTS && !wanted)
		return 1;
	src = source(r, FONTS_LOGICAL);
	if (families(r, SYS_ROOT, FONTS_DIR, FONTS_LOGICAL, false, false, src) < 0)
		return -1;
	/* Both of /user: the system's files are not so much as opened */
	if (!wanted)
		return 1;
	return globals(r, SYS_ROOT, FONTS_DIR, FONTS_LOGICAL, false, &wanted, src);
}

/*
 * The packs, borrowed for the call: an array for the count, and each with a language and a text
 * the catalog can hold. What the catalog would say of one that is not, at the pack's path, is
 * said here before anything is allocated or read; 0 when there is nothing to say.
 */
static int check_packs(struct font_catalog_error *e, const struct fonts_pack *packs, size_t count)
{
	if (count && !packs) {
		note(e, FONTS_VALUE, NULL, 0, 0);
		return -1;
	}
	for (size_t i = 0; i < count; ++i) {
		const struct fonts_text *t = &packs[i].text;
		enum fonts_error error = FONTS_OK;

		if (!packs[i].lang)
			error = FONTS_VALUE;
		else if (i >= FONTS_PACKS)
			error = FONTS_LIMIT;
		else if (t->len && !t->bytes)
			error = FONTS_VALUE;
		else if (t->len > FONTS_TEXT)
			error = FONTS_LIMIT;
		if (error) {
			note(e, error, t->path, 0, 0);
			return -1;
		}
	}
	return 0;
}

enum font_catalog_status font_catalog_read(uint32_t revision, const char *face,
					   const struct fonts_pack *packs, size_t pack_count,
					   const struct fonts_memory *mem,
					   font_catalog_cancelled_fn cancelled, void *context,
					   struct fonts_catalog **catalog,
					   struct font_catalog_error *error)
{
	const struct font_catalog_error clear = { FONTS_OK, 0, 0, "" };
	struct font_catalog_error local = clear;
	struct fonts_diagnostic d;
	struct fonts_catalog *built = NULL;
	enum font_catalog_status status;
	struct read *r;

	if (error)
		*error = clear;
	if (!catalog) {
		if (error)
			note(error, FONTS_VALUE, NULL, 0, 0);
		return FONT_CATALOG_FAILED;
	}
	/* Nothing of the caller's survives a failure, whatever was there */
	*catalog = NULL;
	if (!mem || !mem->alloc || !mem->free) {
		if (error)
			note(error, FONTS_VALUE, NULL, 0, 0);
		return FONT_CATALOG_FAILED;
	}
	/* One name, a directory of faces/: no parent, no path separator and nothing longer
	 * than the catalog's names */
	if (face && (!resource_path(face) || strchr(face, '/') || strlen(face) >= FONTS_NAME)) {
		if (error)
			note(error, FONTS_VALUE, NULL, 0, 0);
		return FONT_CATALOG_FAILED;
	}
	if (check_packs(error ? error : &local, packs, pack_count))
		return FONT_CATALOG_FAILED;
	r = mem->alloc(sizeof(*r));
	if (!r) {
		if (error)
			*error = (struct font_catalog_error){ FONTS_MEMORY, 0, 0, "" };
		return FONT_CATALOG_FAILED;
	}
	memset(r, 0, sizeof(*r));
	r->mem = mem;
	r->cancelled = cancelled;
	r->context = context;
	r->error = error ? error : &local;
	r->input = (struct fonts_input){ .sources = r->sources,
					 .packs = packs,
					 .pack_count = pack_count,
					 .revision = revision };
	if (face) {
		strcpy(r->face, face);
		join(r->face_dir, sizeof(r->face_dir), "S:" FACES_DIR, face, FONTS_DIR);
	}
	if (collect(r) > 0 && !stopped(r)) {
		built = fonts_catalog_build(&r->input, mem, &d);
		if (!built)
			failed_catalog(r, &d);
		else if (stopped(r)) {
			fonts_catalog_destroy(built);
			built = NULL;
		}
	}
	status = built					  ? FONT_CATALOG_READY :
		 r->halted && r->error->error == FONTS_OK ? FONT_CATALOG_CANCELLED :
							    FONT_CATALOG_FAILED;
	for (size_t i = 0; i < r->block_count; ++i)
		mem->free(r->blocks[i]);
	mem->free(r);
	*catalog = built;
	return status;
}
