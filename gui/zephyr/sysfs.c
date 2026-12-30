// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Drive S: merge user resources with the read-only system tree. An open
 * file keeps its original handle until the reader closes it.
 */
#include "trace/ui.h"
#include "resources/path.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "osal/osal.h"
#include "osal/log.h"
#include "zephyr/sysfs.h"
#include "zephyr/preload.h"

#include "lvgl.h"

#include <zephyr/fs/fs.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#define SYS_MOUNT "/sys"

#define USER_MOUNT "/user"
#define FULL_LEN   (sizeof(USER_MOUNT "/") + LV_FS_MAX_PATH_LENGTH)

static bool full_path(char *full, const char *mount, const char *path)
{
	int n = snprintf(full, FULL_LEN, "%s%s%s", mount, *path ? "/" : "", path);

	return n >= 0 && n < (int)FULL_LEN;
}

/* The open handle keeps the same contents across an atomic override replacement.
 * Record its length once. A trip to EOF on each TinyTTF seek evicts littlefs's
 * current read window even for adjacent bytes in the same font table.
 * A font backing's staged lease is an entry lease: it keeps the staged file
 * but no request, so a font that outlives its page holds no request slot,
 * document or pins. Another backing's lease is a request lease. */
struct backing {
	struct fs_file_t handle;
	struct staged_file *staged;
	off_t length, at;
	struct backing *next;
	unsigned int revision, refs;
	bool font, pending, streamable;
	/* An outline was read that is not staged, by a reader that cannot wait: logged once */
	bool warned;
	uint32_t retry;
	char path[];
};

static struct backing *fonts;

/* deferred: opened by gui_sys_create_font() for the font manager, which
 * probes every glyph before TinyTTF reads it and waits for what is not
 * staged. Any other reader, such as a TinyTTF font created directly, has
 * no such path and would draw zeros. */
struct sys_file {
	struct backing *source;
	off_t pos;
	const lv_font_t *font;
	struct sys_file *next;
	bool deferred;
};

/* GUI thread: gui_sys_create_font() is opening its file */
static bool creating;

/* GUI-thread only. Each TinyTTF instance owns one cursor even when the
 * backing file is shared. Link it on open and unlink it on close. */
static struct sys_file *font_cursors;

#define FONT_PAGE_SIZE 2048U

struct font_page {
	struct font_page *next;
	struct backing *owner;
	off_t offset;
	unsigned char data[FONT_PAGE_SIZE];
};

static struct font_page *pages;
static struct gui_font_stats stats;

void gui_sys_font_stats(struct gui_font_stats *out)
{
	out->files = 0;
	out->readers = 0;
	out->pages = stats.pages;
	out->hits = stats.hits;
	out->misses = stats.misses;
	for (struct backing *f = fonts; f; f = f->next) {
		out->files++;
		out->readers += f->refs;
	}
}

static void forget(struct backing *f)
{
	struct font_page **link = &pages;
	while (*link) {
		struct font_page *page = *link;

		if (page->owner == f) {
			*link = page->next;
			lv_free(page);
			stats.pages--;
		} else
			link = &page->next;
	}
}

static ssize_t read_at(struct backing *f, off_t pos, void *buf, uint32_t len)
{
	ssize_t n;
	uint32_t start = ui_trace_begin();

	if (pos != f->at && fs_seek(&f->handle, pos, FS_SEEK_SET)) {
		f->at = -1;
		return -EIO;
	}
	n = fs_read(&f->handle, buf, len);
	ui_trace_end(UI_IO, start, n > 0 ? (uint32_t)n : 0);
	if (f->font && pos == 0 && n >= 1024 && f->length > (off_t)STAGE_FONT_THRESHOLD)
		f->streamable = stage_font_layout(buf, n);
	f->at = n < 0 ? -1 : pos + n;
	return n;
}

/* Move hits to the head and reuse the tail on a miss. A failed fill
 * falls back to an ordinary read at the original logical position. */
static struct font_page *page_at(struct backing *f, off_t offset)
{
	struct font_page **link = &pages;
	uint32_t start = ui_trace_begin();
	struct font_page *page;
	uint32_t len;

	while (*link) {
		page = *link;
		if (page->owner == f && page->offset == offset) {
			stats.hits++;
			ui_trace_end(UI_CACHE_HIT, start, 1);
			*link = page->next;
			goto front;
		}
		if (!page->next)
			break;
		link = &page->next;
	}
	stats.misses++;
	ui_trace_end(UI_CACHE_MISS, start, 1);
	if (stats.pages == CONFIG_JANUS_FONT_CACHE_PAGES) {
		page = *link;
		*link = NULL;
	} else {
		page = lv_malloc(sizeof(*page));
		if (!page)
			return NULL;
		stats.pages++;
	}
	len = MIN(FONT_PAGE_SIZE, (uint32_t)(f->length - offset));
	if (read_at(f, offset, page->data, len) != (ssize_t)len) {
		lv_free(page);
		stats.pages--;
		return NULL;
	}
	page->owner = f;
	page->offset = offset;
front:
	page->next = pages;
	pages = page;
	return page;
}

static ssize_t read_font(struct backing *f, off_t pos, void *buf, uint32_t len)
{
	uint32_t done = 0;

	len = MIN(len, (uint32_t)(f->length - pos));
	while (done < len) {
		uint32_t start = (pos + done) % FONT_PAGE_SIZE;
		uint32_t count = MIN(len - done, FONT_PAGE_SIZE - start);
		struct font_page *p = page_at(f, pos + done - start);

		if (!p)
			return read_at(f, pos, buf, len);
		memcpy((unsigned char *)buf + done, p->data + start, count);
		done += count;
	}
	return done;
}

static void *sys_open(lv_fs_drv_t *drv, const char *path, lv_fs_mode_t mode)
{
	char full[FULL_LEN];
	struct backing *f;
	struct sys_file *cursor;
	struct staged_file *staged;
	off_t length = 0;
	const char *ext;
	unsigned int revision = resource_revision();
	int rc = -ENOENT;

	LV_UNUSED(drv);
	while (*path == '/')
		path++;
	if (mode & LV_FS_MODE_WR || !resource_path(path) || strlen(path) > LV_FS_MAX_PATH_LENGTH)
		return NULL;
	cursor = lv_malloc_zeroed(sizeof(*cursor));
	if (!cursor)
		return NULL;
	ext = strrchr(path, '.');
	if (!ext || strcmp(ext, ".ttf"))
		ext = NULL;
	/* A font may outlive the request that staged it: keep the entry only. */
	staged = ext ? stage_open_entry(path, revision, &length) :
		       stage_open(path, revision, &length);
	if (length < 0) {
		lv_free(cursor);
		return NULL;
	}
	if (ext) {
		/* Leases on one path and revision share one staged entry, so pages
		 * staging the same font reuse one backing. A promoted backing has
		 * a private entry and a direct one none, so neither merges with a
		 * staged open. The kept backing's own lease stays; the new one is
		 * closed, never the entry's last reference. */
		for (f = fonts; f; f = f->next)
			if (!f->pending && revision == f->revision &&
			    (!staged || stage_entry(staged) == stage_entry(f->staged)) &&
			    !strcmp(f->path, path)) {
				if (staged)
					stage_close(staged);
				goto found;
			}
	}
	f = lv_malloc_zeroed(sizeof(*f) + (ext ? strlen(path) + 1 : 0));
	if (!f)
		goto fail;
	f->staged = staged;
	f->length = length;
	if (f->staged)
		goto loaded;
	fs_file_t_init(&f->handle);
	if (resource_overrides() && resource_root(path) && full_path(full, USER_MOUNT, path))
		rc = fs_open(&f->handle, full, FS_O_READ);
	/* Only an absent override, or a user volume that is not mounted, for which
	 * fs_open() finds no mount point, reports -ENOENT and uses the base file. Any
	 * other error is the override's own: the open fails rather than quietly
	 * reading the file it replaces. */
	if (rc && rc != -ENOENT) {
		LOG_WRN("%s: cannot open (%d), not using /sys", full, rc);
		goto fail;
	}
	if (rc && full_path(full, SYS_MOUNT, path)) {
		fs_file_t_init(&f->handle);
		rc = fs_open(&f->handle, full, FS_O_READ);
	}
	if (rc) {
		goto fail;
	}
	rc = fs_seek(&f->handle, 0, FS_SEEK_END);
	f->length = rc ? rc : fs_tell(&f->handle);
	if (f->length < 0 || fs_seek(&f->handle, 0, FS_SEEK_SET)) {
		fs_close(&f->handle);
		goto fail;
	}
loaded:
	if (ext) {
		f->font = true;
		strcpy(f->path, path);
		f->next = fonts;
		fonts = f;
		f->revision = revision;
	}
found:
	f->refs++;
	cursor->source = f;
	cursor->deferred = creating;
	if (f->font) {
		cursor->next = font_cursors;
		font_cursors = cursor;
	}
	return cursor;
fail:
	if (staged)
		stage_close(staged);
	lv_free(f);
	lv_free(cursor);
	return NULL;
}

lv_font_t *gui_sys_create_font(const char *path, int32_t size, size_t glyphs)
{
	struct sys_file *previous = font_cursors;
	lv_font_t *font;

	creating = true;
	font = lv_tiny_ttf_create_file_ex(path, size, LV_FONT_KERNING_NORMAL, glyphs);
	creating = false;

	if (!font)
		return NULL;
	/* Require one new S: cursor. A renderer changing its file ownership
	 * must not attach a stream belonging to another live font. */
	if (!font_cursors || font_cursors == previous || font_cursors->next != previous) {
		lv_tiny_ttf_destroy(font);
		return NULL;
	}
	font_cursors->font = font;
	return font;
}

static struct backing *font_source(const lv_font_t *font)
{
	for (struct sys_file *c = font_cursors; c; c = c->next)
		if (font && font == c->font)
			return c->source;
	return NULL;
}

struct staged_file *gui_sys_font_stream(const lv_font_t *font)
{
	struct backing *f = font_source(font);
	return f ? f->staged : NULL;
}

/* Direct registration starts TinyTTF on its original file. When a label
 * first needs an outline, hand over at a frame boundary so a draw already
 * in progress can finish using its descriptors. */
int gui_sys_prepare_font(const lv_font_t *font, struct staged_file **out, bool request)
{
	struct backing *f = font_source(font);
	if (!f)
		return GUI_READY;
	if (f->staged) {
		*out = f->staged;
		return GUI_READY;
	}
	if (!f->streamable || (!request && !f->pending))
		return GUI_READY;
	if (f->retry && osal_time_ms() - f->retry < 100)
		return stage_retry();
	if (!f->pending) {
		f->pending = true;
		gui_wake();
	}
	return GUI_LOADING;
}

bool gui_sys_collect_fonts(void)
{
	bool changed = false;
	for (struct backing *f = fonts; f; f = f->next) {
		int state;
		if (!f->pending)
			continue;
		state = stage_promote(f, f->path, &f->handle, f->length, &f->staged);
		if (state == GUI_LOADING)
			continue;
		f->pending = false;
		if (state == GUI_READY)
			forget(f);
		else {
			f->at = -1;
			f->retry = osal_time_ms();
		}
		changed = true;
	}
	return changed;
}

static lv_fs_res_t sys_close(lv_fs_drv_t *drv, void *file)
{
	struct sys_file *cursor = file;
	struct backing *f = cursor->source;
	int rc = 0;

	if (f->font) {
		struct sys_file **link = &font_cursors;

		while (*link && *link != cursor)
			link = &(*link)->next;
		if (*link)
			*link = cursor->next;
	}
	if (!--f->refs) {
		struct backing **link = &fonts;
		while (*link && *link != f)
			link = &(*link)->next;
		if (*link) {
			if (f->pending)
				gui_preload_release(f);
			forget(f);
			*link = f->next;
		}
		if (f->staged)
			stage_close(f->staged);
		else if (f->handle.mp)
			rc = fs_close(&f->handle);
		lv_free(f);
	}

	LV_UNUSED(drv);
	lv_free(file);
	return rc == 0 ? LV_FS_RES_OK : LV_FS_RES_HW_ERR;
}

static lv_fs_res_t sys_read(lv_fs_drv_t *drv, void *file, void *buf, uint32_t btr, uint32_t *br)
{
	struct sys_file *cursor = file;
	struct backing *f = cursor->source;
	ssize_t n;

	if (f->staged) {
		n = stage_read(f->staged, cursor->pos, buf, btr);
		if (n == -EAGAIN && !cursor->deferred && !f->warned) {
			f->warned = true;
			LOG_WRN("S:%s: %u bytes at %u are not staged and the reader cannot wait",
				f->font ? f->path : "", (unsigned int)btr,
				(unsigned int)cursor->pos);
		}
	} else if (!f->handle.mp) {
		n = -EAGAIN;
	} else if (CONFIG_JANUS_FONT_CACHE_PAGES && f->font && btr < FONT_PAGE_SIZE) {
		n = read_font(f, cursor->pos, buf, btr);
	} else {
		n = read_at(f, cursor->pos, buf, btr);
	}
	LV_UNUSED(drv);
	if (n < 0) {
		f->at = -1;
		/* TinyTTF ignores short reads. Keep its parser deterministic. */
		memset(buf, 0, btr);
		*br = 0;
		return LV_FS_RES_HW_ERR;
	}
	cursor->pos += n;

	*br = (uint32_t)n;
	return LV_FS_RES_OK;
}

/*
 * Past the end stops at the end, as on any read-only drive: littlefs would let it go further and
 * read nothing there, but tell() would then say a place the file does not reach.
 */
static lv_fs_res_t sys_seek(lv_fs_drv_t *drv, void *file, uint32_t pos, lv_fs_whence_t whence)
{
	struct sys_file *cursor = file;
	struct backing *f = cursor->source;
	off_t base;

	LV_UNUSED(drv);
	switch (whence) {
	case LV_FS_SEEK_SET:
		base = 0;
		break;
	case LV_FS_SEEK_CUR:
		base = cursor->pos;
		break;
	case LV_FS_SEEK_END:
		base = f->length;
		break;
	default:
		return LV_FS_RES_INV_PARAM;
	}
	/* Clamp before adding so even a large unsigned offset cannot wrap. */
	base += MIN(pos, (uint32_t)(f->length - base));
	cursor->pos = base;
	return LV_FS_RES_OK;
}

static lv_fs_res_t sys_tell(lv_fs_drv_t *drv, void *file, uint32_t *pos)
{
	struct sys_file *cursor = file;
	LV_UNUSED(drv);
	*pos = cursor->pos;
	return LV_FS_RES_OK;
}

struct merged_dir {
	struct fs_dir_t user, base;
	bool has_user, has_base, in_user, root;
	char prefix[FULL_LEN];
};

static void *sys_dir_open(lv_fs_drv_t *drv, const char *path)
{
	char full[FULL_LEN];
	struct merged_dir *d;
	size_t n;

	LV_UNUSED(drv);
	while (*path == '/')
		path++;
	n = strlen(path);
	if (n > LV_FS_MAX_PATH_LENGTH)
		return NULL;
	memcpy(full, path, n + 1);
	if (n && full[n - 1] == '/')
		full[n - 1] = 0;
	if (*full && !resource_path(full))
		return NULL;
	d = osal_malloc(sizeof(*d));
	if (!d)
		return NULL;
	memset(d, 0, sizeof(*d));
	d->root = !*full;
	fs_dir_t_init(&d->user);
	fs_dir_t_init(&d->base);
	if (resource_overrides() && (d->root || resource_root(full)) &&
	    full_path(d->prefix, USER_MOUNT, full))
		d->has_user = fs_opendir(&d->user, d->prefix) == 0;
	d->in_user = d->has_user;
	if (full_path(full, SYS_MOUNT, path))
		d->has_base = fs_opendir(&d->base, full) == 0;
	if (!d->has_user && !d->has_base) {
		osal_free(d);
		return NULL;
	}
	return d;
}

static lv_fs_res_t sys_dir_read(lv_fs_drv_t *drv, void *dir, char *fn, uint32_t fn_len)
{
	struct merged_dir *d = dir;
	struct fs_dirent e, other;
	char full[FULL_LEN];
	int n;

	LV_UNUSED(drv);
	if (!fn_len)
		return LV_FS_RES_INV_PARAM;
	fn[0] = 0;
	while (d->in_user || d->has_base) {
		if (fs_readdir(d->in_user ? &d->user : &d->base, &e))
			return LV_FS_RES_HW_ERR;
		if (!e.name[0]) {
			if (!d->in_user)
				break;
			d->in_user = false;
			continue;
		}
		if (e.name[0] == '.')
			continue;
		if (!d->root || resource_root(e.name)) {
			if (!d->in_user && d->has_user && full_path(full, d->prefix, e.name) &&
			    fs_stat(full, &other) == 0)
				continue;
		} else if (d->in_user) {
			continue;
		}
		n = snprintf(fn, fn_len, "%s%s", e.type == FS_DIR_ENTRY_DIR ? "/" : "", e.name);
		if (n >= 0 && (uint32_t)n < fn_len)
			return LV_FS_RES_OK;
		fn[0] = 0;
	}
	return LV_FS_RES_OK;
}

static lv_fs_res_t sys_dir_close(lv_fs_drv_t *drv, void *dir)
{
	struct merged_dir *d = dir;
	int rc = 0;

	LV_UNUSED(drv);
	if (d->has_user)
		rc = fs_closedir(&d->user);
	if (d->has_base && fs_closedir(&d->base))
		rc = -EIO;
	osal_free(d);
	return rc ? LV_FS_RES_HW_ERR : LV_FS_RES_OK;
}

/* The directory callbacks use only OSAL, Zephyr FS and the C library.
 * Call the same merge logic on the I/O queue without touching an LVGL
 * driver or triggering any display-thread callbacks. */
bool sys_folders(const char *path, bool (*visit)(void *, const char *), void *user)
{
	void *dir = sys_dir_open(NULL, path);
	char name[LV_FS_MAX_PATH_LENGTH + 2];
	bool ok;

	if (!dir)
		return false;
	while (true) {
		ok = sys_dir_read(NULL, dir, name, sizeof(name)) == LV_FS_RES_OK;
		if (!ok || !name[0])
			break;
		if (name[0] == '/' && !visit(user, name + 1)) {
			ok = false;
			break;
		}
	}
	return sys_dir_close(NULL, dir) == LV_FS_RES_OK && ok;
}

void gui_sys_register(void)
{
	static lv_fs_drv_t drv;

	lv_fs_drv_init(&drv);
	drv.letter = 'S';
	drv.open_cb = sys_open;
	drv.close_cb = sys_close;
	drv.read_cb = sys_read;
	drv.seek_cb = sys_seek;
	drv.tell_cb = sys_tell;
	drv.dir_open_cb = sys_dir_open;
	drv.dir_read_cb = sys_dir_read;
	drv.dir_close_cb = sys_dir_close;
	lv_fs_drv_register(&drv);
}

/* Zephyr's table of what is mounted: no file is opened, the flash is not read */
bool gui_sys_mounted(void)
{
	const char *name;
	int i = 0;

	while (fs_readmount(&i, &name) == 0) {
		if (strcmp(name, SYS_MOUNT) == 0)
			return true;
	}
	return false;
}
