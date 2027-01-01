// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: XML pages build into widgets, and a page with anything LVGL warns about does not
 * build at all. The pages are in sys/test/xml/, read from /sys.
 */
#include "harness.h"
#include "gui/preload.h"
#include "gui/text.h"
#include "trace/ui.h"
#include "osal/osal.h"

#include "loader/fonts.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "zephyr/sysfs.h"
#include "gui/gui.h"
#include "resources/path.h"

#include "lvgl.h"

#include <string.h>
#include <stdatomic.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>

static atomic_bool short_read;
atomic_uint test_read_bytes;

ssize_t __real_fs_read(struct fs_file_t *file, void *buf, size_t n);
ssize_t __wrap_fs_read(struct fs_file_t *file, void *buf, size_t n);

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
struct read_gate read_gate;

static bool take_credit(void)
{
	int credits = atomic_load(&read_gate.credits);

	while (credits > 0 &&
	       !atomic_compare_exchange_weak(&read_gate.credits, &credits, credits - 1))
		;
	return credits > 0;
}

/* Inert until test_staging.c names the thread it exempts. Every other
 * thread, the preload worker, is delayed or held before reading. */
static void pace(void)
{
	int delay;

	if (!read_gate.exempt || read_gate.exempt == (const void *)k_current_get())
		return;
	delay = atomic_load(&read_gate.delay_ms);
	if (delay)
		osal_sleep_ms(delay);
	if (!atomic_load(&read_gate.hold))
		return;
	atomic_fetch_add(&read_gate.waiting, 1);
	while (atomic_load(&read_gate.hold) && !take_credit())
		osal_sleep_ms(1);
	atomic_fetch_sub(&read_gate.waiting, 1);
}
#endif

ssize_t __wrap_fs_read(struct fs_file_t *file, void *buf, size_t n)
{
	ssize_t got;

#ifdef CONFIG_JANUS_PRELOAD_LEDGER
	pace();
#endif
	if (n && atomic_exchange(&short_read, false))
		n--;
	got = __real_fs_read(file, buf, n);
	if (got > 0)
		atomic_fetch_add(&test_read_bytes, (unsigned int)got);
	return got;
}

static struct {
	unsigned int calls;
	char user_data[8];
} s_pressed;

static void on_pressed(lv_event_t *e)
{
	const char *data = lv_event_get_user_data(e);

	s_pressed.calls++;
	strncpy(s_pressed.user_data, data ? data : "", sizeof(s_pressed.user_data) - 1);
}

static void check_ok(lv_obj_t *scr)
{
	lv_obj_t *page, *title, *press;

	CHECK_EQ(test_component("t_ok", "S:test/xml/ok.xml"), 0);
	page = loader_create(scr, "t_ok");
	CHECK(page != NULL);
	if (page == NULL)
		return;
	CHECK(lv_obj_get_parent(page) == scr);
	title = lv_obj_find_by_name(page, "title");
	press = lv_obj_find_by_name(page, "press");
	CHECK(title != NULL && press != NULL);
	if (title == NULL || press == NULL)
		goto out;
	CHECK(strcmp(lv_label_get_text(title), "Hello") == 0);

	/* Not an app's page: the callback is the one registered from C, as LVGL has it */
	lv_obj_send_event(press, LV_EVENT_CLICKED, NULL);
	CHECK_EQ(s_pressed.calls, 1);
	CHECK(strcmp(s_pressed.user_data, "data") == 0);
	lv_obj_send_event(press, LV_EVENT_PRESSED, NULL);
	CHECK_EQ(s_pressed.calls, 1);
out:
	lv_obj_delete(page);
	/* A file that fails replaces one that loaded: nothing is left under the name */
	CHECK_EQ(test_component("t_ok", "S:test/xml/broken.xml"), -1);
	CHECK(loader_create(scr, "t_ok") == NULL);
	CHECK_EQ(lv_obj_get_child_count(scr), 0);
}

/* A file that fails to register, or to build: nothing of it is left on the screen */
static bool fails(lv_obj_t *scr, const char *file)
{
	uint32_t children = lv_obj_get_child_count(scr);
	char path[64];
	lv_obj_t *page;

	lv_snprintf(path, sizeof(path), "S:test/xml/%s.xml", file);
	printf("  %s:\n", file);
	if (test_component(file, path) != 0) {
		CHECK(loader_create(scr, file) == NULL);
		return true;
	}
	page = loader_create(scr, file);
	CHECK_EQ(lv_obj_get_child_count(scr), children);
	loader_component_drop(file);
	if (page != NULL)
		lv_obj_delete(page);
	return page == NULL;
}

static void check_fonts(lv_obj_t *scr)
{
	lv_obj_t *page;

	CHECK_EQ(test_component("t_fonts", "S:test/xml/fonts.xml"), 0);
	page = loader_create(scr, "t_fonts");
	CHECK(page != NULL);
	if (page == NULL)
		return;
	CHECK(lv_obj_get_style_text_font(lv_obj_find_by_name(page, "text"), LV_PART_MAIN) ==
	      &lv_font_montserrat_16);
	lv_obj_delete(page);
	loader_component_drop("t_fonts");
}

/*
 * The TrueType font's cache of character pairs: pairs that go into one set all stay, up to the
 * set's size, and the one asked for longest ago is the one that goes. Asking again for what is
 * there does not read the font file again.
 */
static void check_glyph_cache(const lv_font_t *font, lv_obj_t *page)
{
	uint32_t pair[LOADER_GLYPH_WAYS + 1][2], misses;
	lv_font_glyph_dsc_t dsc;
	lv_obj_t *text = lv_obj_find_by_name(page, "text");
	size_t n = 0;

	/* Pairs of letters that go into the set "Aa" goes into */
	for (uint32_t a = 'A'; a <= 'z' && n < LOADER_GLYPH_WAYS + 1; a++) {
		for (uint32_t b = 'a'; b <= 'z' && n < LOADER_GLYPH_WAYS + 1; b++) {
			if (loader_glyph_set(a, b) != loader_glyph_set('A', 'a'))
				continue;
			pair[n][0] = a;
			pair[n][1] = b;
			n++;
		}
	}
	CHECK_EQ(n, LOADER_GLYPH_WAYS + 1);
	if (n != LOADER_GLYPH_WAYS + 1)
		return;
	for (size_t i = 0; i < LOADER_GLYPH_WAYS; i++)
		lv_font_get_glyph_dsc(font, &dsc, pair[i][0], pair[i][1]);
	misses = loader_glyph_misses(font);
	CHECK(misses > 0);
	for (size_t i = 0; i < LOADER_GLYPH_WAYS; i++)
		CHECK(lv_font_get_glyph_dsc(font, &dsc, pair[i][0], pair[i][1]));
	CHECK_EQ(loader_glyph_misses(font), misses);

	/* The first pair asked for again, a new one throws out the second */
	lv_font_get_glyph_dsc(font, &dsc, pair[0][0], pair[0][1]);
	lv_font_get_glyph_dsc(font, &dsc, pair[LOADER_GLYPH_WAYS][0], pair[LOADER_GLYPH_WAYS][1]);
	CHECK_EQ(loader_glyph_misses(font), misses + 1);
	lv_font_get_glyph_dsc(font, &dsc, pair[0][0], pair[0][1]);
	CHECK_EQ(loader_glyph_misses(font), misses + 1);
	lv_font_get_glyph_dsc(font, &dsc, pair[1][0], pair[1][1]);
	CHECK_EQ(loader_glyph_misses(font), misses + 2);

	/* The pairs of a page of text stay, but for a few of a set that more of them go into */
	for (int turn = 0; turn < 2; turn++) {
		misses = loader_glyph_misses(font);
		for (uint32_t a = 'A'; a <= 'D'; a++) {
			for (uint32_t b = 'a'; b <= 'z'; b++)
				lv_font_get_glyph_dsc(font, &dsc, a, b);
		}
	}
	CHECK(loader_glyph_misses(font) - misses <= 12);

	/* A word drawn again asks the font file for nothing */
	lv_label_set_text(text, "Minimal");
	lv_refr_now(NULL);
	misses = loader_glyph_misses(font);
	lv_obj_invalidate(text);
	lv_refr_now(NULL);
	CHECK_EQ(loader_glyph_misses(font), misses);
}

/* A TrueType font and an image read from /sys, at the size the page asks for */
static void check_media(lv_obj_t *scr, bool staged)
{
	const lv_font_t *font;
	lv_obj_t *page, *star;

	const char *path = "S:test/xml/media.xml";

	CHECK_EQ((staged ? loader_component : test_component)("t_media", path), 0);
	page = loader_create(scr, "t_media");
	CHECK(page != NULL);
	if (page == NULL)
		return;
	font = lv_obj_get_style_text_font(lv_obj_find_by_name(page, "text"), LV_PART_MAIN);
	/* Not one built in: Montserrat 40 is not turned on */
	CHECK(font != &lv_font_montserrat_16);
	CHECK(font->line_height >= 40);
	star = lv_obj_find_by_name(page, "star");
	/* The image's header, read from the file: LVGL's own example is 30x29 */
	lv_obj_update_layout(page);
	CHECK_EQ(lv_obj_get_width(star), 30);
	CHECK_EQ(lv_obj_get_height(star), 29);
	/* Drawn, the font's glyphs and the image decoded, without a warning */
	loader_capture_begin();
	lv_refr_now(NULL);
	CHECK_EQ(loader_capture_end(), 0);
	check_glyph_cache(font, page);
	lv_obj_delete(page);
	loader_component_drop("t_media");
}

static void check_preparation(lv_obj_t *scr)
{
	const char *path = "S:test/xml/media.xml";
	struct gui_font_stats before, after;
	lv_obj_t *view;

	int owner = 0;

	CHECK_EQ(wait_ready(&owner, path), GUI_READY);
	gui_font_stats(&before);
	for (int count = 1; count <= 5; count++) {
		for (int i = 0; i < count; i++)
			gui_component_prepare("t_stage", path);
		CHECK(lv_screen_active() == scr);
		CHECK_EQ(lv_obj_get_child_count(scr), 0);
		gui_component_release("t_stage");
		gui_font_stats(&after);
		/* No page uses a face any more. An idle one keeps its cursor for the next page;
		 * without it nothing is left open. */
		CHECK_EQ(after.faces_live, before.faces_live);
		font_trim();
		gui_font_stats(&after);
		CHECK_EQ(after.faces_idle, 0);
		CHECK_EQ(after.files, before.files);
		CHECK_EQ(after.readers, before.readers);
		CHECK_EQ(after.pages, before.pages);
	}

	gui_component_prepare("t_stage", path);
	gui_component_prepare("t_stage", path);
	view = gui_component_take(scr, "t_stage", path);
	CHECK(view != NULL);
	CHECK(lv_obj_get_parent(view) == scr);
	gui_component_release("t_stage");
	gui_font_stats(&after);
	/* media.xml's t_ttf (instrument-sans w400 @ 40) resolves to 2 faces (InstrumentSans-w400
	 * and NotoSansSC-w400 at 40 px), opening 2 S: readers. */
	CHECK_EQ(after.readers, before.readers + 2);
	lv_obj_delete(view);
	gui_component_release("t_stage");

	/* A new revision must never adopt an old tree. */
	gui_component_prepare("t_stage", path);
	gui_component_prepare("t_stage", path);
	gui_preload_release(&owner);
	resource_changed();
	CHECK(gui_component_take(scr, "t_stage", "S:test/xml/missing.xml") == NULL);
	/* What the gui does every turn: the idle face of the old revision goes */
	font_collect();
	gui_font_stats(&after);
	CHECK_EQ(after.files, before.files);
	CHECK_EQ(after.pages, before.pages);
}

#ifdef CONFIG_JANUS_GUI_PROFILE
static uint32_t to_us(uint32_t ms)
{
	return ms * 1000;
}
#endif

static void check_many(const lv_font_t *font)
{
	static char corpus[680 * 3 + 1];
	struct gui_preload_stats a, b;
	lv_font_glyph_dsc_t dsc;
	bool ready = false;

	/* Include unmapped CJK code points and more than 256 distinct
	 * outlines. The active paragraph must settle without thrashing. */
	for (unsigned i = 0; i < 680; i++) {
		uint32_t cp = 0x4e00 + i;
		corpus[i * 3] = 0xe0 | (cp >> 12);
		corpus[i * 3 + 1] = 0x80 | ((cp >> 6) & 63);
		corpus[i * 3 + 2] = 0x80 | (cp & 63);
	}
	gui_preload_stats(&a);
	for (unsigned i = 0; i < 100 && !ready; i++) {
		ready = loader_text_ready(font, corpus);
		osal_sleep_ms(4);
		gui_step();
	}
	CHECK(ready);
	gui_preload_stats(&b);
	CHECK(b.glyph_reads > a.glyph_reads + 256);
	CHECK_EQ(b.glyph_errors, a.glyph_errors);
	CHECK(loader_text_ready(font, corpus));
	CHECK(lv_font_get_glyph_dsc(font, &dsc, 0x4e00, 0));
	CHECK(dsc.box_w > 0);
	osal_sleep_ms(300);
	gui_preload_stats(&a);
	CHECK_EQ(a.glyph_reads, b.glyph_reads);
	CHECK(!loader_text_ready(font, "葡萄柠檬荔枝草莓樱桃"));
	for (unsigned i = 0; i < 50; i++) {
		osal_sleep_ms(4);
		gui_step();
		if (loader_text_ready(font, "葡萄柠檬荔枝草莓樱桃"))
			break;
	}
	gui_preload_stats(&b);
	CHECK(b.glyph_evictions > a.glyph_evictions);
	CHECK(loader_text_ready(font, "葡萄柠檬荔枝草莓樱桃"));
	printf("CJK reflow: %u reads, %u evictions, %u bytes\n", b.glyph_reads, b.glyph_evictions,
	       (unsigned)b.used);
}

/* TinyTTF owns a distinct, independently closable cursor per font even if
 * the backing and its staged outlines are shared. Exercise both close orders. */
static void check_font_cursors(void)
{
	const char *path = "S:fonts/noto-sans-sc/NotoSansSC-w500-gb2312.ttf";
	struct gui_font_stats before, after;
	int owner = 0;

	gui_font_stats(&before);
	CHECK_EQ(wait_ready(&owner, "S:test/xml/stream.xml"), GUI_READY);
	for (int first = 0; first < 2; ++first) {
		lv_font_t *fonts[2];
		struct staged_file *file;
		lv_font_glyph_dsc_t dsc;

		fonts[0] = gui_sys_create_font(path, 18, LV_TINY_TTF_CACHE_GLYPH_CNT);
		CHECK(gui_sys_create_font("S:test/xml/no-such-file.ttf", 12,
					  LV_TINY_TTF_CACHE_GLYPH_CNT) == NULL);
		fonts[1] = gui_sys_create_font(path, 36, LV_TINY_TTF_CACHE_GLYPH_CNT);
		CHECK(fonts[0] && fonts[1]);
		if (!fonts[0] || !fonts[1]) {
			if (fonts[0] || fonts[1])
				lv_tiny_ttf_destroy(fonts[0] ? fonts[0] : fonts[1]);
			break;
		}
		file = gui_sys_font_stream(fonts[0]);
		CHECK(file && gui_sys_font_stream(fonts[1]) == file);
		CHECK(fonts[0]->line_height < fonts[1]->line_height);
		gui_font_stats(&after);
		CHECK_EQ(after.files, before.files + 1);
		CHECK_EQ(after.readers, before.readers + 2);
		if (first)
			gui_preload_release(&owner);
		lv_tiny_ttf_destroy(fonts[first]);
		CHECK(gui_sys_font_stream(fonts[!first]) == file);
		CHECK(lv_font_get_glyph_dsc(fonts[!first], &dsc, '1', 0));
		lv_tiny_ttf_destroy(fonts[!first]);
		gui_font_stats(&after);
		CHECK_EQ(after.files, before.files);
		CHECK_EQ(after.readers, before.readers);
	}
	gui_preload_release(&owner);
}

static void check_stream(lv_obj_t *scr, bool direct)
{
	const char *path = "S:test/xml/stream.xml";
	const char *text = "星空下的城市春夏秋冬东西南北花园湖水河山龙凤飞翔风雨晴天";
	struct gui_preload_stats before, after;
	uint32_t reads;
	lv_obj_t *page, *a, *b;
	const lv_font_t *font = NULL;
	struct font_face *face;
	int owner = 0;

#ifdef CONFIG_JANUS_GUI_PROFILE
	ui_trace_init(osal_time_ms, to_us);
#endif
	if (direct) {
		/* Exercise a standalone font with a live file handle. Janus page
		 * construction can no longer reach this path implicitly. No request
		 * stages the file, so the face opens it directly. */
		face = font_face_get("S:fonts/test/NotoSansSC-w500-gb2312.ttf", 24);
		font = face ? font_view_get(&face, 1) : NULL;
		font_face_put(face);
		CHECK(font != NULL);
		if (!font)
			return;
		page = lv_obj_create(scr);
		a = lv_label_create(page);
		b = lv_label_create(page);
		lv_obj_set_style_text_font(a, font, 0);
		lv_obj_set_style_text_font(b, font, 0);
		lv_label_set_text(a, "1");
		lv_label_set_text(b, "2");
	} else {
		CHECK_EQ(wait_ready(&owner, path), GUI_READY);
		CHECK_EQ(loader_component("t_stream", path), 0);
		page = loader_create(scr, "t_stream");
		gui_preload_release(&owner);
		CHECK(page != NULL);
		if (!page)
			return;
		a = lv_obj_find_by_name(page, "first");
		b = lv_obj_find_by_name(page, "second");
		CHECK(loader_text_ready(lv_obj_get_style_text_font(a, 0), "汉字"));
	}
	gui_preload_stats(&before);
	reads = ui_trace_total(UI_IO).count;
	if (direct)
		resource_changed();
	CHECK_EQ(gui_text_set(a, "星空"), 0);
	CHECK_EQ(gui_text_set(b, "星空"), 0);
	CHECK_EQ(gui_text_set(a, text), 0);
	CHECK(!strcmp(lv_label_get_text(a), "1"));
	CHECK(!strcmp(lv_label_get_text(b), "2"));
	/* A text of the page waits, and none of another tree */
	CHECK(!gui_text_settled(page));
	CHECK(!gui_text_settled(b));
	CHECK(gui_text_settled(lv_layer_top()));
	resource_changed();
	for (unsigned i = 0; i < 1000 && strcmp(lv_label_get_text(a), text); i++) {
		osal_sleep_ms(2);
		gui_step();
	}
	CHECK(!strcmp(lv_label_get_text(a), text));
	CHECK(!strcmp(lv_label_get_text(b), "星空"));
	CHECK(gui_text_settled(page));
	lv_refr_now(NULL);
	if (direct)
		check_many(lv_obj_get_style_text_font(a, LV_PART_MAIN));
	gui_preload_stats(&after);
	CHECK(after.glyph_reads > before.glyph_reads + 16);
	CHECK_EQ(before.glyph_errors, after.glyph_errors);
	CHECK_EQ(before.fallback, after.fallback);
	CHECK_EQ(reads, ui_trace_total(UI_IO).count);
	printf("dynamic font: %u outlines, %u bytes, %u GUI reads\n",
	       after.glyph_reads - before.glyph_reads, (unsigned)after.used,
	       ui_trace_total(UI_IO).count - reads);
	/* A short read must not publish a partial label. No new input or
	 * change of the template is needed for the retry to succeed. */
	atomic_store(&short_read, true);
	CHECK_EQ(gui_text_set(b, "测试用例"), 0);
	before = after;
	for (unsigned i = 0; i < 500; i++) {
		osal_sleep_ms(2);
		gui_step();
		gui_preload_stats(&after);
		if (after.glyph_errors != before.glyph_errors)
			break;
	}
	CHECK_EQ(after.glyph_errors, before.glyph_errors + 1);
	CHECK(!strcmp(lv_label_get_text(b), "星空"));
	for (unsigned i = 0; i < 500 && strcmp(lv_label_get_text(b), "测试用例"); i++) {
		osal_sleep_ms(2);
		gui_step();
	}
	CHECK(!strcmp(lv_label_get_text(b), "测试用例"));
	CHECK_EQ(reads, ui_trace_total(UI_IO).count);
	CHECK_EQ(gui_text_set(b, "蓝牙消息提示"), 0);
	lv_obj_delete(page);
	/* Either way the face is idle at an old revision and goes with its staged file */
	if (font)
		font_view_put(font);
	else
		loader_component_drop("t_stream");
	for (unsigned i = 0; i < 1000; i++) {
		osal_sleep_ms(2);
		gui_step();
		gui_preload_stats(&after);
		if (!after.used)
			break;
	}
	CHECK_EQ(after.used, 0);
#ifdef CONFIG_JANUS_GUI_PROFILE
	CHECK(ui_trace_total(UI_WORKER_IO).count > 16);
	ui_trace_init(NULL, NULL);
#endif
}

static void check_preload(lv_obj_t *scr)
{
	const char *path = "S:test/xml/media.xml";
	struct gui_preload_stats a, b;
	lv_fs_file_t f;
	uint32_t n;
	char c;
	int one, two;

	CHECK_EQ(gui_preload(NULL, path), GUI_LOAD_FAILED);
	CHECK_EQ(gui_preload(&one, "S:../bad"), GUI_LOAD_FAILED);
	CHECK_EQ(gui_preload(&one, path), GUI_LOADING);
	gui_preload_release(&one);
	CHECK_EQ(wait_ready(&one, path), GUI_READY);
	CHECK_EQ(wait_ready(&two, "S:test/text.txt"), GUI_READY);
	gui_preload_stats(&a);
	CHECK(a.used > 0);
	check_media(scr, true);
	gui_preload_stats(&b);
	CHECK(b.hits >= a.hits + 3);
	CHECK_EQ(b.fallback, a.fallback);
	CHECK_EQ(lv_fs_open(&f, path, LV_FS_MODE_RD), LV_FS_RES_OK);
	resource_changed();
	CHECK_EQ(gui_preload(&one, path), GUI_LOADING);
	gui_preload_release(&one);
	gui_preload_release(&two);
	CHECK_EQ(lv_fs_read(&f, &c, 1, &n), LV_FS_RES_OK);
	CHECK_EQ(n, 1);
	CHECK_EQ(c, '<');
	lv_fs_close(&f);
	CHECK_EQ(wait_ready(&two, "S:test/xml/missing.xml"), GUI_LOAD_FAILED);
	gui_preload_release(&two);
	/* The idle face of t_media holds its staged font until a turn of the gui finds its
	 * revision replaced */
	for (unsigned i = 0; i < 1000; i++) {
		gui_step();
		osal_sleep_ms(2);
		gui_preload_stats(&b);
		if (!b.used)
			break;
	}
	CHECK_EQ(b.used, 0);
	CHECK(b.peak <= CONFIG_JANUS_PRELOAD_KB * 1024u);

	/* Preload budget exhaustion: staging two copies of the ~740 KiB non-streamable
	 * DejaVu font exceeds CONFIG_JANUS_PRELOAD_KB (1280 KiB) and fails cleanly. */
	CHECK_EQ(wait_ready(&one, "S:fonts/test/DejaVuSans.ttf"), GUI_READY);
	CHECK_EQ(wait_ready(&two, "S:fonts/test/DejaVuSans.ttf"), GUI_LOAD_FAILED);
	CHECK(gui_preload_error(&two, NULL) != NULL);
	gui_preload_release(&two);
	gui_preload_release(&one);
	for (unsigned i = 0; i < 1000; i++) {
		osal_sleep_ms(2);
		gui_preload_stats(&b);
		if (!b.used && !b.live)
			break;
	}
	CHECK_EQ(b.used, 0);
	CHECK_EQ(b.live, 0);
	CHECK(b.peak <= CONFIG_JANUS_PRELOAD_KB * 1024u);
}

void test_xml(void)
{
	lv_obj_t *scr = lv_screen_active();

	CHECK_EQ(loader_action("pressed_cb", on_pressed), 0);
	check_ok(scr);
	check_fonts(scr);
	check_preparation(scr);
	check_preload(scr);
	check_font_cursors();
	check_stream(scr, false);
	check_stream(scr, true);

	CHECK(fails(scr, "unknown_element"));
	CHECK(fails(scr, "bad_value"));
	CHECK(fails(scr, "no_subject"));
	CHECK(fails(scr, "no_callback"));
	CHECK(fails(scr, "bad_trigger"));
	CHECK(fails(scr, "broken"));
	CHECK(fails(scr, "missing"));
	/* Turned off in the tests' configuration */
	CHECK(fails(scr, "no_font"));
	/*
	 * Again and again: the font file each registration opens is closed as the component is
	 * dropped, or littlefs would run out of open files (CONFIG_FS_LITTLEFS_NUM_FILES, 4)
	 */
	for (int i = 0; i < 5; i++)
		check_media(scr, false);
	/* Leave no idle face behind for the memory checks of the next groups */
	font_trim();
}
