// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * This test uses the regular S: path and view loader. A nested read-only
 * volume keeps the additional packages out of the installed system. */
#include "lifecycle.h"
#include "apps/apps.h"
#include "datacenter/topics/face.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/transition.h"
#include "osal/osal.h"
#include "runtime/app.h"
#include "runtime/isolation/syscall.h"
#include "wm/app_manager.h"
#include "wm/display.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"
#include "wm/root.h"
#include <zephyr/fs/fs.h>
#include <zephyr/fs/fs_sys.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_REGISTER(lifecycle, CONFIG_JANUS_LIFECYCLE_LOG_LEVEL);

#define COUNT 128
#define BASE  4
#define MOUNT "/sys/apps/load"
#define XML   "S:apps/load/"
#define SIDE  32
struct badge {
	lv_image_header_t header;
	uint16_t pixels[SIDE * SIDE];
};
static struct badge badge = { .header = { .magic = LV_IMAGE_HEADER_MAGIC,
					  .cf = LV_COLOR_FORMAT_RGB565,
					  .w = SIDE,
					  .h = SIDE,
					  .stride = SIDE * 2 } };
/* Two consecutive blocks cover 160% of the viewport for the scroll check. */
static const char home[] =
	"<Page version=\"2\" as=\"Stack\" width=\"100%%\" height=\"100%%\" direction=\"column\""
	" background=\"0x000000\" textColor=\"0xffffff\" gap=\"0\">"
	"<Resources><Font id=\"title\" family=\"instrument-sans\" weight=\"600\" size=\"32\"/>"
	"<ImageSource id=\"badge\" src=\"apps/load/badge.bin\"/></Resources>"
	"<Label text=\"%s\" font=\"title\"/>"
	"<Image id=\"icon\" src=\"badge\"/>"
	"<Label id=\"counter\" bind=\"main.count\" format=\"value %%d\" font=\"montserrat_32\"/>"
	"<Button id=\"next\" page=\"second\"><Label text=\"Details\"/></Button>"
	"<Stack width=\"100%%\" height=\"100%%\"><Label text=\"Scroll\"/></Stack>"
	"<Stack width=\"100%%\" height=\"60%%\"/></Page>";
static const char details[] = "<Page version=\"2\" width=\"100%\" height=\"100%\">"
			      "<Label bind=\"main.count\" format=\"detail %d\"/></Page>";
struct cursor {
	size_t pos, size;
	const void *data;
	char xml[sizeof(home) + 32];
};

static int open_file(struct fs_file_t *file, const char *path, fs_mode_t mode)
{
	struct cursor *c;
	const char *leaf = strrchr(path, '/');
	if (mode != FS_O_READ || !leaf)
		return -ENOENT;
	c = osal_malloc(sizeof(*c));
	if (!c)
		return -ENOMEM;
	c->pos = 0;
	if (!strcmp(leaf, "/badge.bin")) {
		c->data = &badge;
		c->size = sizeof(badge);
	} else if (!strcmp(leaf, "/second.xml")) {
		c->data = details;
		c->size = sizeof(details) - 1;
	} else if (!strcmp(leaf, "/main.xml")) {
		char title[20];
		const char *name = path + sizeof(MOUNT);
		int len = leaf - name;
		if (len < 1 || len >= (int)sizeof(title))
			goto bad;
		memcpy(title, name, len);
		title[len] = 0;
		c->data = c->xml;
		c->size = snprintf(c->xml, sizeof(c->xml), home, title);
		if (c->size >= sizeof(c->xml))
			goto bad;
	} else
		goto bad;
	file->filep = c;
	return 0;
bad:
	osal_free(c);
	return -ENOENT;
}
static int close_file(struct fs_file_t *file)
{
	osal_free(file->filep);
	return 0;
}

static ssize_t read_file(struct fs_file_t *file, void *buf, size_t size)
{
	struct cursor *c = file->filep;
	size = MIN(size, c->size - c->pos);
	memcpy(buf, (const uint8_t *)c->data + c->pos, size);
	c->pos += size;
	return size;
}
static off_t tell(struct fs_file_t *file)
{
	return ((struct cursor *)file->filep)->pos;
}
static int seek(struct fs_file_t *file, off_t off, int origin)
{
	struct cursor *c = file->filep;
	if (origin == FS_SEEK_END)
		off += c->size;
	else if (origin == FS_SEEK_CUR)
		off += c->pos;
	if (off < 0 || (size_t)off > c->size)
		return -EINVAL;
	c->pos = off;
	return 0;
}
static int mount_volume(struct fs_mount_t *mp)
{
	(void)mp;
	return 0;
}
static const struct fs_file_system_t ops = { .mount = mount_volume,
					     .open = open_file,
					     .close = close_file,
					     .read = read_file,
					     .tell = tell,
					     .lseek = seek };
static struct fs_mount_t volume = { .type = FS_TYPE_EXTERNAL_BASE,
				    .mnt_point = MOUNT,
				    .fs_data = &badge,
				    .flags = FS_MOUNT_FLAG_READ_ONLY };

struct load_app {
	struct apps_desc desc;
	struct apps_page pages[2];
	char id[12], path[2][48], topic_name[2][24];
	struct dc_topic state, event;
	struct dc_topic_rt *state_rt, *event_rt;
	const struct dc_topic *topics[1];
};
static struct load_app extra[COUNT - BASE];
static const struct apps_desc *catalog[COUNT];

/* Each instance owns a real domain, inbox and stack. Its timer, event
 * handler and state live entirely on its own stack in user mode. */
static void run(void *arg)
{
	struct rtm_event ev;
	int32_t value = 0;
	(void)arg;
	for (;;) {
		int rc;
		if (rtm_syscall(RTM_CALL_PUBLISH, (uintptr_t)"main", (uintptr_t)&value,
				sizeof(value), 0) != RTM_OK)
			return;
		rc = rtm_syscall(RTM_CALL_WAIT, (uintptr_t)&ev, sizeof(ev), 100, 0);
		if (rc == RTM_ETIMEOUT)
			value++;
		else if (rc == (int)sizeof(ev)) {
			if (ev.callback[0] == 'x')
				return;
			value += 1000;
		} else
			return;
	}
}

int lifecycle_register(void)
{
	if (apps_builtin_count < BASE)
		return -1;
	for (unsigned i = 0; i < SIDE * SIDE; i++)
		badge.pixels[i] = (i % SIDE < i / SIDE) ? 0x19df : 0x679c;
	for (unsigned i = 0; i < BASE; i++)
		catalog[i] = apps_builtin[i];
	for (unsigned i = BASE; i < COUNT; i++) {
		struct load_app *a = extra + i - BASE;
		snprintf(a->id, sizeof(a->id), "load%03u", i);
		a->desc = *apps_builtin[i % BASE];
		a->desc.name = a->desc.title = a->id;
		a->desc.pages = a->pages;
		/* The pages built below, main and second; not the builtin's count, which
		 * hello3's pickers page makes three */
		a->desc.npages = DC_ARRAY_SIZE(a->pages);
		a->desc.entry = run;
		/* Launched only: the strip is the builtin's */
		a->desc.flags = APP_RESTARTABLE | APP_NO_ROOT | (i % 16 == 0 ? APP_BACKGROUND : 0);
		for (unsigned j = 0; j < 2; j++) {
			const char *name = j ? "second" : "main";
			snprintf(a->path[j], sizeof(a->path[j]), XML "%s/%s.xml", a->id, name);
			a->pages[j] = (struct apps_page){ name, a->path[j] };
			snprintf(a->topic_name[j], sizeof(a->topic_name[j]), "%s/%s", a->id,
				 j ? "ui" : "main");
		}
		a->state = *a->desc.topics[0];
		a->state.name = a->topic_name[0];
		a->state.rt = &a->state_rt;
		a->topics[0] = &a->state;
		a->desc.topics = a->topics;
		a->event = *a->desc.events;
		a->event.name = a->topic_name[1];
		a->event.rt = &a->event_rt;
		a->desc.events = &a->event;
		catalog[i] = &a->desc;
	}
	if (fs_register(volume.type, &ops) || fs_mount(&volume))
		return -1;
	return apps_register(catalog, COUNT);
}

enum phase {
	BOOT,
	WARM,
	REQUEST,
	LOAD,
	PAINT,
	DATA,
	PUSH,
	EXIT,
	LOST,
	CLOSE,
	DRAIN,
	FINISHED
};
static enum phase phase;
static unsigned index_app, pass, opened, pushed, exits, cancelled;
static uint32_t start, deadline, began, maximum, total;
static nav_token_t token;
static int result;
static size_t baseline, lv_baseline, warmed;
static unsigned live_blocks;
static unsigned clock_digits;
static uint32_t last_digit;
static struct gui_preload_stats initial;
static uint32_t background_time;
static int32_t background_sample;
static unsigned background_checks;
static const struct apps_desc *background;

static void report(void)
{
	struct am_stats s;
	struct gui_preload_stats p;
	struct osal_heap_stats h = { 0 }, k = { 0 };
	lv_mem_monitor_t m;
	am_stats(&s);
	gui_preload_stats(&p);
	osal_heap_stats(&h);
	osal_kernel_heap_stats(&k);
	lv_mem_monitor(&m);
	LOG_INF("progress %u apps %u starts %u resident %u suspended %u "
		"background %u reclaimed %u failed %u",
		opened, (unsigned)s.registered, s.starts, (unsigned)s.resident,
		(unsigned)s.suspended, (unsigned)s.background, s.reclaimed, s.failures);
	LOG_INF("memory %u heap %u peak %u kernel %u peak %u lv %u peak %u stage %u peak %u",
		opened, (unsigned)h.used, (unsigned)h.max_used, (unsigned)k.used,
		(unsigned)k.max_used, (unsigned)(m.total_size - m.free_size), (unsigned)m.max_used,
		(unsigned)p.used, (unsigned)p.peak);
}

static int fail(int line)
{
	LOG_ERR("failed %u phase %u line %d", index_app, (unsigned)phase, line);
	report();
	phase = FINISHED;
	result = -1;
	return result;
}
#define REQUIRE(test)                          \
	do {                                   \
		if (!(test))                   \
			return fail(__LINE__); \
	} while (0)

static int send(const struct apps_desc *d, char action)
{
	struct rtm_event e = { .code = RTM_EVENT_CLICKED };
	e.callback[0] = action;
	return dc_publish(d->events, &e, sizeof(e));
}

int lifecycle_step(void)
{
	uint32_t now = lv_tick_get();
	const struct apps_desc *d;
	struct am_stats stats;
	struct dc_face_clock clock;
	struct gui_preload_stats staged;
	lv_mem_monitor_t m;
	lv_obj_t *host, *obj;
	int32_t n;
	int rc;

	if (phase == FINISHED)
		return result;
	if (phase == BOOT && !deadline)
		deadline = now + 5000;
	if ((int32_t)(now - deadline) > 0)
		return fail(__LINE__);
	d = catalog[index_app % COUNT];
	wm_display_used();
	if (background && lv_tick_elaps(background_time) > 240) {
		REQUIRE(dc_read(background->topics[0], &n, sizeof(n)) == DC_OK &&
			n > background_sample);
		background = NULL;
		background_checks++;
	}
	switch (phase) {
	case BOOT:
		/* A ready root retains its compiled page and font data across all
		 * app visits. Record the exact live set after its neighbour loads. */
		gui_preload_stats(&initial);
		if (!root_host(root_index()) || !root_host(1) || initial.pending)
			return 0;
		phase = WARM;
		deadline = now + 15000;
		break;
	case WARM:
		/* A covered face can skip a digit for several passes. Leave it visible
		 * for a full cycle before comparing glyph and application lifetimes. */
		if (dc_read(&dc_face_clock, &clock, sizeof(clock)) == DC_OK) {
			unsigned digit = 1U << (clock.second % 10);
			if (!(clock_digits & digit)) {
				clock_digits |= digit;
				last_digit = now;
			}
		}
		if (clock_digits != 0x3ff || lv_tick_elaps(last_digit) < 100)
			break;
		gui_preload_stats(&initial);
		start = now;
		index_app = BASE;
		deadline = now + 5000;
		phase = REQUEST;
		report();
		break;
	case REQUEST:
		if (!(index_app % 8)) {
			nav_token_t old = nav_predict(d->name);
			REQUIRE(old);
			nav_cancel(old);
			REQUIRE(!nav_host(old) && !nav_busy());
			cancelled++;
		}
		began = now;
		token = nav_predict(d->name);
		REQUIRE(token);
		phase = LOAD;
		break;
	case LOAD:
		rc = nav_continue(token);
		if (!rc)
			break;
		REQUIRE(rc == 1 && nav_host(token));
		REQUIRE(!am_foreground());
		REQUIRE(nav_commit(token) == 0 && am_foreground() == am_find(d->name));
		opened++;
		phase = PAINT;
		break;
	case PAINT:
		if (lv_tick_elaps(began) < 25)
			break;
		host = nav_host(token);
		obj = lv_obj_find_by_name(host, "icon");
		REQUIRE(obj && lv_image_get_src(obj) && lv_obj_get_width(obj) == SIDE);
		obj = lv_obj_get_parent(obj);
		REQUIRE(lv_obj_get_scroll_bottom(obj) > 32);
		lv_obj_scroll_to_y(obj, 32, LV_ANIM_OFF);
		REQUIRE(lv_obj_get_scroll_y(obj) == 32);
		REQUIRE(send(d, 'p') == DC_OK);
		phase = DATA;
		break;
	case DATA:
		if (dc_read(d->topics[0], &n, sizeof(n)) != DC_OK || n < 1000)
			break;
		obj = lv_obj_find_by_name(nav_host(token), "counter");
		REQUIRE(obj);
		if (strncmp(lv_label_get_text(obj), "value 1", 7))
			break;
		total += lv_tick_elaps(began);
		maximum = MAX(maximum, lv_tick_elaps(began));
		if (d->flags & APP_BACKGROUND) {
			if (!background) {
				background = d;
				background_time = now;
				background_sample = n;
			}
		}
		if (index_app % 8 == 4) {
			obj = lv_obj_find_by_name(nav_host(token), "next");
			REQUIRE(obj);
			lv_obj_send_event(obj, LV_EVENT_CLICKED, NULL);
			REQUIRE(pm_open_pending());
			phase = PUSH;
		} else
			phase = EXIT;
		break;
	case PUSH:
		if (pm_open_pending() || tr_busy())
			break;
		REQUIRE(pm_depth() == 1);
		pushed++;
		phase = EXIT;
		break;
	case EXIT:
		if (index_app % 32 == 7) {
			REQUIRE(send(d, 'x') == DC_OK);
			phase = LOST;
		} else
			phase = CLOSE;
		break;
	case LOST:
		am_collect();
		if (am_state(am_find(d->name)) != AM_FAILED)
			break;
		REQUIRE(!am_foreground() && nav_poll());
		exits++;
		phase = CLOSE;
		break;
	case CLOSE:
		REQUIRE(!nav_leave(token));
		REQUIRE(!nav_busy() && !am_foreground() && !pm_depth());
		am_stats(&stats);
		REQUIRE(stats.background <= CONFIG_JANUS_BACKGROUND_APPS &&
			stats.suspended <= CONFIG_JANUS_SUSPENDED_APPS);
		deadline = now + 5000;
		if (++index_app == COUNT) {
			am_trim(0);
			phase = DRAIN;
		} else {
			if (!(index_app & (index_app - 1)))
				report();
			phase = REQUEST;
		}
		break;
	case DRAIN:
		am_collect();
		am_stats(&stats);
		gui_preload_stats(&staged);
		if (staged.pending || staged.live != initial.live || staged.used != initial.used ||
		    stats.reclaiming || stats.resident != stats.background)
			break;
		report();
		lv_mem_monitor(&m);
		if (pass) {
			REQUIRE(osal_heap_used() <= baseline + 1024);
			/* TLSF's reported total excludes per-block headers and varies
			 * with splits. Compare live payload at the same quiescent point. */
			REQUIRE(m.total_size - m.free_size <= lv_baseline + 12288);
		} else {
			baseline = osal_heap_used();
			lv_baseline = m.total_size - m.free_size;
		}
		/* After the font cache has seen the changing clock digits, a
		 * second run of the same work must reach a steady state. */
		LOG_INF("drain %u blocks %u largest %u", pass + 1, (unsigned)m.used_cnt,
			(unsigned)m.free_biggest_size);
		if (pass == 2) {
			warmed = m.total_size - m.free_size;
			live_blocks = m.used_cnt;
		} else if (pass > 2) {
			REQUIRE(m.total_size - m.free_size <= warmed + 1024);
			REQUIRE(m.used_cnt <= live_blocks + 2);
		}
		if (++pass < 5) {
			index_app = BASE;
			phase = REQUEST;
		} else {
			REQUIRE(background_checks && !staged.failures && !staged.fallback);
			REQUIRE(stats.starts == opened && stats.unexpected == exits &&
				stats.reclaimed + stats.resident + exits == opened);
			LOG_INF("complete %u pushes %u exits %u cancel %u bg %u "
				"mean_ms %u max_ms %u total_ms %u",
				opened, pushed, exits, cancelled, background_checks, total / opened,
				maximum, lv_tick_elaps(start));
			phase = FINISHED;
			result = 1;
		}
		break;
	case FINISHED:
		break;
	}
	return result;
}
