// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Validate catalogs of applications and system surfaces, launcher placement, icon drawing and
 * offscreen icon caching, and the icons in another language.
 */
#include "harness.h"

#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "wm/app_manager.h"
#include "wm/launcher.h"
#include "wm/wm.h"
#include "launcher/icons.h"
#include "launcher/model.h"

#include <string.h>

static int refuse(void)
{
	return -1;
}

static void nothing(void)
{
}

static const struct apps_system s_controller = { .enter = refuse, .leave = nothing };
static const struct apps_system s_no_leave = { .enter = refuse };

static bool on_disk(const char *path)
{
	lv_fs_file_t file;

	if (lv_fs_open(&file, path, LV_FS_MODE_RD) != LV_FS_RES_OK)
		return false;
	return lv_fs_close(&file) == LV_FS_RES_OK;
}

static void invalid_manifests(void)
{
	struct apps_desc d = *apps_builtin[0];
	struct apps_page pages[] = { d.pages[0], d.pages[1] };
	const struct apps_desc *items[] = { &d, apps_builtin[1] };
	struct apps_catalog c = { items, 2 };
	const struct dc_topic *twice[] = { d.topics[0], d.topics[0] };

	CHECK(apps_validate(apps_catalog(), on_disk));
	CHECK(!apps_validate(NULL, NULL));
	items[1] = NULL;
	CHECK(!apps_validate(&c, NULL));
	items[1] = apps_builtin[1];
	d.pages = pages;
	pages[1].path = "S:apps/hello0/missing.xml";
	CHECK(apps_validate(&c, NULL));
	CHECK(!apps_validate(&c, on_disk));
	pages[1].path = "S:apps/../test.xml";
	CHECK(!apps_validate(&c, NULL));
	pages[1].path = items[1]->pages[0].path;
	CHECK(!apps_validate(&c, NULL));
	pages[1] = apps_builtin[0]->pages[1];
	pages[1].name = pages[0].name;
	CHECK(!apps_validate(&c, NULL));
	d = *apps_builtin[0];
	d.home = "bad";
	CHECK(!apps_validate(&c, NULL));
	d.home = NULL;
	d.root_page = "unknown";
	CHECK(!apps_validate(&c, NULL));
	d.root_page = NULL;
	d.events = d.topics[0];
	CHECK(!apps_validate(&c, NULL));
	d.events = NULL;
	d.topics = twice;
	d.ntopics = 2;
	CHECK(!apps_validate(&c, NULL));
	d.ntopics = 0;
	d.flags = APP_UNAVAILABLE;
	CHECK(apps_validate(&c, NULL));
	CHECK(!apps_resolve(&d, 0) && !apps_resolve(&d, 1));
	d.name = "1234567890123456";
	CHECK(!apps_validate(&c, NULL));
	d.name = items[1]->name;
	CHECK(!apps_validate(&c, NULL));
	CHECK_EQ(am_init(items, 2), -1);
	CHECK(!am_find(items[1]->name));
}

/*
 * A destination is an application, with an entry, or a system surface, with a controller, never
 * both or neither; an application's pages are under S:apps/, a surface's under S:system/<name>/
 */
static void invalid_destinations(void)
{
	struct apps_page app_pages[2] = { apps_builtin[0]->pages[0], apps_builtin[0]->pages[1] };
	struct apps_page sys_page = { "root", "S:system/tsys/root.xml" };
	struct apps_desc d = *apps_builtin[0];
	struct apps_desc sys = {
		.name = "tsys", .pages = &sys_page, .npages = 1, .system = &s_controller
	};
	const struct apps_desc *items[] = { &d, &sys };
	struct apps_catalog c = { items, 2 };

	CHECK(apps_validate(&c, NULL));
	d.system = &s_controller;
	CHECK(!apps_validate(&c, NULL));
	/* A surface now, with the application's pages under S:apps/ */
	d.entry = NULL;
	CHECK(!apps_validate(&c, NULL));
	d.system = NULL;
	CHECK(!apps_validate(&c, NULL));
	d = *apps_builtin[0];
	sys.entry = apps_builtin[0]->entry;
	CHECK(!apps_validate(&c, NULL));
	sys.entry = NULL;
	sys.system = &s_no_leave;
	CHECK(!apps_validate(&c, NULL));
	sys.system = &s_controller;
	CHECK(apps_validate(&c, NULL));

	/* An application never names a page of the system's */
	d.pages = app_pages;
	app_pages[1].path = "S:system/hello0/second.xml";
	CHECK(!apps_validate(&c, NULL));
	app_pages[1].path = "S:system/tsys/second.xml";
	CHECK(!apps_validate(&c, NULL));
	d.pages = apps_builtin[0]->pages;

	/* A surface's pages are in its own directory of S:system/, never S:apps/ */
	sys_page.path = "S:apps/tsys/root.xml";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/other/root.xml";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/tsysx/root.xml";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/root.xml";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/tsys/.xml";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/tsys/../tsys/root.xml";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/tsys/root.txt";
	CHECK(!apps_validate(&c, NULL));
	sys_page.path = "S:system/tsys/sub/root.xml";
	CHECK(apps_validate(&c, NULL));
	sys_page.path = "S:system/tsys/root.xml";
	CHECK(apps_validate(&c, NULL));
	CHECK(!apps_validate(&c, on_disk));

	/* Its topics are named after it, as an application's */
	sys.events = apps_builtin[0]->events;
	CHECK(!apps_validate(&c, NULL));
	sys.events = NULL;
	/* Named as the application is, in a directory of that name */
	sys.name = d.name;
	sys_page.path = "S:system/hello0/root.xml";
	CHECK(!apps_validate(&c, NULL));
}

/*
 * A destination about something not every watch has: until the state it names has a value there is
 * none. No place of the launcher is its, no name finds it, and the one after it closes up
 */
static void only_on_some(void)
{
	static const struct apps_page page = { "root", "S:system/tonly/root.xml" };
	struct apps_desc only = {
		.name = "tonly",
		.pages = &page,
		.npages = 1,
		.system = &s_controller,
		.flags = APP_NO_ROOT,
		.only_with = &test_surface_there,
	};
	const struct apps_desc *items[] = { apps_builtin[0], &only, apps_builtin[1] };
	const struct apps_catalog c = { items, 3 };
	const struct test_there none = { 0 };
	struct launcher_model model = { 0 };

	CHECK(apps_validate(&c, NULL));
	CHECK(!apps_present(&only) && !apps_present(NULL) && apps_present(items[0]));
	CHECK(apps_find(&c, "tonly") == NULL);
	CHECK(apps_find(&c, items[2]->name) == items[2]);
	CHECK(launcher_model_open(&model, &c, 410, 494));
	CHECK_EQ(model.grid.count, 3);
	CHECK(launcher_slot(&model, 1) == items[0] && launcher_slot(&model, 2) == items[2]);
	launcher_model_close(&model);

	/* Any value will do */
	CHECK_EQ(dc_publish(&test_surface_there, &none, sizeof(none)), DC_OK);
	CHECK(apps_present(&only));
	CHECK(apps_find(&c, "tonly") == &only);
	CHECK(launcher_model_open(&model, &c, 410, 494));
	CHECK_EQ(model.grid.count, 4);
	CHECK(launcher_target(&model, 2) == &only && launcher_slot(&model, 3) == items[2]);
	launcher_model_close(&model);

	/* The strip is made before anybody knows, and only a state keeps its value */
	only.flags = 0;
	CHECK(!apps_validate(&c, NULL));
	only.flags = APP_NO_ROOT;
	only.only_with = &dc_settings_locale_set;
	CHECK(!apps_validate(&c, NULL));
}

/* Settings says so as well when it comes to the front, for the row about the heart rate */
static void check_settings(bool sensor)
{
	size_t nsys = 0;
	const struct apps_catalog c = { wm_system_surfaces(&nsys), 1 };
	const struct apps_desc *settings = apps_find(&c, "preferences");
	uint8_t has = 2;

	CHECK(settings != NULL);
	if (!settings)
		return;
	CHECK_EQ(settings->system->enter(), 0);
	for (size_t i = 0; i < settings->ntopics; i++)
		if (!strcmp(settings->topics[i]->name, "preferences/watch"))
			CHECK_EQ(dc_read(settings->topics[i], &has, sizeof(has)), DC_OK);
	CHECK_EQ(has, sensor);
	settings->system->leave();
}

/* A firmware that gives no application out: an empty catalog is one, for all that reads it */
static void check_empty(void)
{
	static const struct apps_desc *const none[] = { NULL };
	const struct apps_catalog c = { none, 0 };
	struct launcher_model model = { 0 };

	CHECK(apps_validate(&c, on_disk));
	CHECK(!apps_validate(&(struct apps_catalog){ NULL, 0 }, NULL));
	CHECK(apps_find(&c, "hello0") == NULL);
	CHECK(launcher_model_open(&model, &c, 410, 494));
	CHECK(launcher_target(&model, 0) == NULL);
	CHECK(launcher_target(&model, 1) == NULL);
	launcher_model_close(&model);
}

/*
 * The launcher of the firmware given out, by the places on its screen: what a user has learned to
 * find in one is there in the next version too. So a new surface goes to the end of
 * wm_system_surfaces(), and of this table. The watch face is in the middle, whatever comes after
 * it.
 */
static const struct {
	const char *name;
	int x, y;
} places[] = {
	/* The watch face, and at its right */
	{ NULL, 205, 247 },
	{ "preferences", 293, 247 },
	/* Below them, from the right */
	{ "steps", 249, 323 },
	{ "breathe", 161, 323 },
	/* At the left of the watch face */
	{ "music", 117, 247 },
	/* Above it, only on a watch with the sensor, so that no other place depends on that */
	{ "heart", 161, 171 },
};

static void check_places(const struct launcher_model *model, bool sensor)
{
	size_t count = DC_ARRAY_SIZE(places) - !sensor;

	CHECK_EQ(model->grid.count, count);
	for (size_t i = 0; i < count; i++) {
		const struct apps_desc *app = launcher_target(model, i);
		struct honey_cell c = { 0 };

		CHECK(places[i].name ? app && !strcmp(app->name, places[i].name) : !app);
		CHECK(honey_cell_at(&model->grid, i, &c));
		CHECK(LV_ABS(c.x - places[i].x) <= 1 && LV_ABS(c.y - places[i].y) <= 1);
	}
	/* Where the two there were in version 0.0.1 had their middle, the watch face and Settings,
	 * is between two icons now: neither is taken for another */
	CHECK_EQ(honey_hit(&model->grid, 161, 247), -1);
	CHECK_EQ(honey_hit(&model->grid, 249, 247), -1);
}

/*
 * A firmware's catalog as main/ composes it, with so many of the applications of tests/apps: they
 * take the places after the watch face's in order, and the system surfaces those after them, in the
 * order of wm_system_surfaces(), Settings the first. Their root pages are on /sys. The last of
 * them, the heart rate, is none without the sensor.
 */
static void check_destinations(size_t apps, bool sensor)
{
	const struct apps_desc *items[12];
	struct apps_catalog c = { items, 0 };
	struct launcher_model model = { 0 };
	size_t nsys = 0, shown;
	const struct apps_desc *const *sys = wm_system_surfaces(&nsys);
	const struct apps_desc *settings = NULL;

	CHECK(apps <= apps_builtin_count && apps + nsys <= DC_ARRAY_SIZE(items));
	if (apps > apps_builtin_count || apps + nsys > DC_ARRAY_SIZE(items))
		return;
	for (size_t i = 0; i < apps; i++)
		items[c.count++] = apps_builtin[i];
	for (size_t i = 0; i < nsys; i++)
		items[c.count++] = sys[i];
	CHECK(apps_validate(&c, on_disk));
	CHECK((apps_find(&c, "heart") != NULL) == sensor);
	shown = nsys - !sensor;
	settings = apps_find(&c, "preferences");
	CHECK(settings != NULL && settings->system != NULL && !settings->entry);
	CHECK(launcher_model_open(&model, &c, 410, 494));
	if (!model.slots)
		return;
	CHECK_EQ(model.grid.count, 1 + apps + shown);
	CHECK(launcher_slot(&model, 0) == NULL);
	for (size_t i = 0; i < apps; i++) {
		bool opens = !(apps_builtin[i]->flags & APP_UNAVAILABLE);

		CHECK(launcher_slot(&model, 1 + i) == apps_builtin[i]);
		CHECK(launcher_target(&model, 1 + i) == (opens ? apps_builtin[i] : NULL));
	}
	CHECK(launcher_target(&model, 1 + apps) == settings);
	for (size_t i = 0; i < shown; i++)
		CHECK(launcher_target(&model, 1 + apps + i) == sys[i]);
	CHECK(launcher_slot(&model, 1 + apps + shown) == NULL);
	/* Seen whole, or panned, with the watch face in the middle: honeycomb.h */
	CHECK_EQ(model.grid.fits, model.grid.count <= 7);
	CHECK(!model.grid.x && !model.grid.y);
	CHECK_EQ(honey_hit(&model.grid, 205, 247), 0);
	if (!apps)
		check_places(&model, sensor);
	launcher_model_close(&model);
}

#if LV_USE_CANVAS
#define TILE_R 40

/* The icon of the cell index at radius r, into buf, 2 * r square: app's painted, or without app
 * what the open launcher draws there, from its cache when it has it, moving or at rest */
static void draw_cell(unsigned index, int r, const struct apps_desc *app, bool moving,
		      lv_draw_buf_t *buf)
{
	struct honey_cell cell = { r, r, r };
	lv_obj_t *canvas = lv_canvas_create(NULL);
	lv_layer_t layer;

	CHECK(canvas != NULL);
	if (!canvas)
		return;
	lv_draw_buf_clear(buf, NULL);
	lv_canvas_set_draw_buf(canvas, buf);
	lv_canvas_init_layer(canvas, &layer);
	if (app)
		launcher_icon_paint(&layer, &cell, app, LV_OPA_COVER);
	else
		launcher_icon_draw(&layer, index, &cell, LV_OPA_COVER, moving);
	lv_canvas_finish_layer(canvas, &layer);
	lv_obj_delete(canvas);
}

static void paint_cell(unsigned index, int r, const struct apps_desc *app, lv_draw_buf_t *buf)
{
	draw_cell(index, r, app, false, buf);
}

/* A destination's icon, painted into buf, 2 * TILE_R square */
static void paint(const struct apps_desc *app, lv_draw_buf_t *buf)
{
	paint_cell(7, TILE_R, app, buf);
}

/* Whether two destinations' icons are drawn the same */
static bool same_icon(const struct apps_desc *a, const struct apps_desc *b)
{
	lv_draw_buf_t *x =
		lv_draw_buf_create(2 * TILE_R, 2 * TILE_R, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	lv_draw_buf_t *y =
		lv_draw_buf_create(2 * TILE_R, 2 * TILE_R, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	bool same = false;

	CHECK(x && y);
	if (x && y) {
		paint(a, x);
		paint(b, y);
		same = !memcmp(x->data, y->data, x->data_size);
	}
	if (x)
		lv_draw_buf_destroy(x);
	if (y)
		lv_draw_buf_destroy(y);
	return same;
}

/*
 * An icon naming no symbol is a tile with the first letter of the translated title, or of the
 * name without a title; one naming a symbol is that symbol's, whatever the title
 */
static void check_letter_tiles(void)
{
	struct apps_desc a = { .name = "a", .title = "Zeta", .icon = "no-such-symbol" };
	struct apps_desc b = a, gear = a, gear_b = a;

	b.title = "Zulu";
	CHECK(same_icon(&a, &b));
	b.title = "Alpha";
	CHECK(!same_icon(&a, &b));
	b.icon = NULL;
	b.title = "Zebra";
	CHECK(same_icon(&a, &b));
	/* "@key": the entry of the language in use, here none, so the key itself, "zz.none" */
	a.title = "@zz.none";
	b.title = "zebra";
	CHECK(same_icon(&a, &b));
	a.title = NULL;
	a.name = "zed";
	CHECK(same_icon(&a, &b));
	b.title = "Zebra";
	CHECK(!same_icon(&a, &b));
	gear.icon = gear_b.icon = "gear";
	gear_b.title = "Alpha";
	CHECK(same_icon(&gear, &gear_b));
	CHECK(!same_icon(&gear, &b));
	/* An unavailable one has its drawing on another tile */
	gear_b.flags = APP_UNAVAILABLE;
	CHECK(!same_icon(&gear, &gear_b));
	gear.flags = APP_UNAVAILABLE;
	CHECK(same_icon(&gear, &gear_b));
	gear.icon = "wave";
	CHECK(!same_icon(&gear, &gear_b));
	gear.icon = NULL;
	CHECK(!same_icon(&gear, &gear_b));
}

/* How much of the icon its white symbol takes, in 1/255 of a pixel, and the middle of that in 1/16
 * of a pixel from the icon's */
struct symbol_size {
	int amount, x, y;
};

static struct symbol_size measure(int r, const struct apps_desc *app)
{
	struct symbol_size s = { 0 };
	int64_t x = 0, y = 0;
	lv_draw_buf_t *buf =
		lv_draw_buf_create(2 * r, 2 * r, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);

	CHECK(buf != NULL);
	if (!buf)
		return s;
	paint_cell(7, r, app, buf);
	for (int i = 0; i < 2 * r; i++) {
		const uint16_t *line = (const uint16_t *)(buf->data + i * buf->header.stride);

		for (int j = 0; j < 2 * r; j++) {
			/* The tile is of a blue that has hardly any red */
			int part = LV_MAX(0, (line[j] >> 11) - 3) * 255 / 28;

			s.amount += part;
			x += part * (2 * j + 1 - 2 * r);
			y += part * (2 * i + 1 - 2 * r);
		}
	}
	lv_draw_buf_destroy(buf);
	if (s.amount) {
		s.x = x * 8 / s.amount;
		s.y = y * 8 / s.amount;
	}
	return s;
}

/* A symbol takes the same share of its icon at every size, and stands in the same place */
static void check_symbol_sizes(void)
{
	const struct apps_desc music = { .name = "music", .icon = "music" };
	struct symbol_size full = measure(TILE_R, &music);

	CHECK(full.amount > 0);
	for (int r = 10; r < TILE_R; r++) {
		struct symbol_size s = measure(r, &music);
		/* The font has whole sizes, and one is drawn a pixel larger if it is built in */
		int size = r * 4 / 5;
		int least = full.amount / 32 * size / 32 * size;
		int most = full.amount / 32 * (size + 1) / 32 * (size + 1);
		bool right = s.amount > least * 19 / 20 && s.amount < most * 21 / 20 &&
			     LV_ABS(s.x - full.x * r / TILE_R) <= 6 &&
			     LV_ABS(s.y - full.y * r / TILE_R) <= 6;

		CHECK(right);
		if (!right)
			printf("radius %d: amount %d of %d to %d, middle %d %d for %d %d\n", r,
			       s.amount, least, most, s.x, s.y, full.x * r / TILE_R,
			       full.y * r / TILE_R);
	}
}
#endif

static void check_launcher(const struct apps_catalog *catalog)
{
	struct launcher_model model = { 0 };
	size_t before = osal_heap_used();
	unsigned live = 0;

	CHECK(launcher_model_open(&model, catalog, 410, 494));
	if (!model.slots)
		return;
	CHECK_EQ(model.grid.fits, catalog->count < 7);
	CHECK_EQ(honey_hit(&model.grid, 205, 247), 0);
	CHECK(launcher_target(&model, 0) == NULL);
	for (unsigned i = 0; i < model.grid.count; i++) {
		const struct apps_desc *app = launcher_target(&model, i);
		struct honey_cell cell;
		if (honey_cell_at(&model.grid, i, &cell)) {
			struct gui_transform closed = launcher_geometry(&model.grid, cell, 0);
			struct gui_transform open = launcher_geometry(&model.grid, cell, 1024);
			struct gui_transform small = launcher_geometry(&model.grid, cell, 96);
			CHECK_EQ(closed.bounds.x1, cell.x - cell.r);
			CHECK_EQ(closed.bounds.y1 + lv_area_get_height(&closed.bounds) / 2, cell.y);
			CHECK(closed.circular && small.circular && open.circular);
			CHECK(small.radius > closed.radius);
			CHECK(gui_transform_covers(&open, &open.bounds));
			CHECK_EQ(lv_area_get_width(&closed.bounds), 2 * cell.r);
			CHECK_EQ(closed.radius, cell.r);
			CHECK_EQ(closed.opacity, 0);
			CHECK(small.opacity > 0 && small.opacity < 128);
			CHECK_EQ(open.bounds.x1, 0);
			CHECK_EQ(open.bounds.y1, 0);
			CHECK_EQ(lv_area_get_width(&open.bounds), 410);
			CHECK_EQ(lv_area_get_height(&open.bounds), 494);
			CHECK_EQ(open.opacity, 255);
		}

		if (app) {
			CHECK(live < catalog->count && app == catalog->items[live]);
			live++;
		}
	}
	CHECK_EQ(live, catalog->count);
	CHECK(!launcher_target(&model, model.grid.count));
	model.grid.x = 13;
	model.grid.y = -17;
	launcher_model_close(&model);
	CHECK(launcher_model_open(&model, catalog, 410, 494));
	/* Where it was left is no place to open at */
	CHECK(!model.grid.x && !model.grid.y);
	CHECK_EQ(model.grid.zoom, HONEY_NORMAL_ZOOM);
	launcher_model_close(&model);
	CHECK_EQ(osal_heap_used(), before);
}

#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
static void count_damage(lv_event_t *event)
{
	unsigned *count = lv_event_get_user_data(event);

	(*count)++;
}

static void check_icon_damage(void)
{
	struct launcher_model model = { 0 };
	struct honey_motion pan = { 0 };
	lv_display_t *disp = lv_display_get_default();
	lv_obj_t *screen = lv_screen_active();
	unsigned dirty = 0;

	CHECK(launcher_model_open(&model, apps_catalog(), 410, 494));
	if (!model.slots)
		return;
	launcher_icons_open(screen, &model);
	lv_refr_now(disp);
	CHECK(lv_display_add_event_cb(disp, count_damage, LV_EVENT_INVALIDATE_AREA, &dirty));
	launcher_icons_update(&pan);
	run_for(60);
	CHECK(launcher_cache_read().entries > 0);
	CHECK(lv_screen_active() == screen);
	CHECK_EQ(dirty, 0);
	lv_display_remove_event_cb_with_user_data(disp, count_damage, &dirty);
	launcher_icons_close();
	CHECK_EQ(launcher_cache_read().used, 0);
	launcher_model_close(&model);
}

/* Draw an icon of a cell, moving or at rest. Returns whether it came from its tile; if exact is
 * not NULL, that is whether it is as painted anew */
static bool from_tile(const struct launcher_model *model, unsigned index,
		      const struct honey_cell *cell, bool moving, bool *exact)
{
	unsigned hits = launcher_cache_read().hits;
	lv_draw_buf_t *drawn = lv_draw_buf_create(2 * cell->r, 2 * cell->r, LV_COLOR_FORMAT_RGB565,
						  LV_STRIDE_AUTO);
	lv_draw_buf_t *anew = lv_draw_buf_create(2 * cell->r, 2 * cell->r, LV_COLOR_FORMAT_RGB565,
						 LV_STRIDE_AUTO);

	CHECK(drawn && anew);
	if (drawn && anew) {
		draw_cell(index, cell->r, NULL, moving, drawn);
		if (exact) {
			paint_cell(index, cell->r, launcher_slot(model, index), anew);
			*exact = !memcmp(drawn->data, anew->data, drawn->data_size);
		}
	}
	if (drawn)
		lv_draw_buf_destroy(drawn);
	if (anew)
		lv_draw_buf_destroy(anew);
	return launcher_cache_read().hits != hits;
}

/* The tiles once the worker is through, wherever the grid is: within the budget, and one for each
 * icon if it has room for them, or else for those in the middle. A moving icon comes from its tile
 * at any size. */
static void check_tiles(const struct launcher_model *model)
{
	int middle = honey_nearest(&model->grid), max = honey_max_radius(&model->grid);
	unsigned room = CONFIG_JANUS_LAUNCHER_ICON_KB * 1024U / (8 * max * max), found = 0;
	struct honey_cell c = { max, max, max };

	CHECK(launcher_cache_read().peak <= CONFIG_JANUS_LAUNCHER_ICON_KB * 1024U);
	CHECK_EQ(launcher_cache_read().entries, LV_MIN(room, model->grid.count));
	for (unsigned i = 0; i < model->grid.count; i++) {
		if (!from_tile(model, i, &c, false, NULL)) {
			CHECK((int)i != middle);
			continue;
		}
		found++;
		for (c.r = 2; c.r <= max; c.r += 3)
			CHECK(from_tile(model, i, &c, true, NULL));
		c.r = max + 1;
		CHECK(!from_tile(model, i, &c, true, NULL));
		c.r = max;
	}
	CHECK_EQ(found, launcher_cache_read().entries);
}

/*
 * One tile per icon serves the grid while it moves, at any of its sizes. At rest each icon is as if
 * painted anew, also one whose tile is larger. When the grid has gone aside, the icons in its
 * middle have tiles then, if need be instead of those it left.
 */
static void check_icon_tiles(const struct apps_catalog *catalog)
{
	struct launcher_model model = { 0 };
	struct honey_motion pan = { 0 };
	struct honey_cell c;
	unsigned shrunk = 0;

	CHECK(launcher_model_open(&model, catalog, 410, 494));
	if (!model.slots)
		return;
	launcher_icons_open(lv_screen_active(), &model);
	launcher_icons_update(&pan);
	run_for(2000);
	check_tiles(&model);
	for (unsigned i = 1; i < model.grid.count; i++) {
		bool exact = false;

		if (!honey_cell_at(&model.grid, i, &c) || c.r < 2)
			continue;
		from_tile(&model, i, &c, false, &exact);
		CHECK(exact);
		shrunk += c.r < honey_max_radius(&model.grid);
	}
	CHECK(shrunk > 0);
	model.grid.x = -150;
	model.grid.y = 90;
	honey_bound(&model.grid, 0);
	CHECK(honey_nearest(&model.grid) > 0);
	launcher_icons_update(&pan);
	run_for(2000);
	check_tiles(&model);
	launcher_icons_close();
	CHECK_EQ(launcher_cache_read().used, 0);
	launcher_model_close(&model);
}

/* The middle of two icons of radius r is the same: the letter, without the circle's edge */
static bool same_middle(const lv_draw_buf_t *a, const lv_draw_buf_t *b, int r)
{
	for (int y = r / 2; y < 3 * r / 2; y++) {
		size_t at = (size_t)y * a->header.stride + r / 2 * sizeof(uint16_t);

		if (memcmp(a->data + at, b->data + at, r * sizeof(uint16_t)))
			return false;
	}
	return true;
}

/*
 * Another language while the launcher is there, shown or under what it opened: its cached letter
 * is the title's in that language at once, the screen is drawn again, and what is kept of a
 * whole viewport is told apart. In English the title begins with an A, in Chinese with a
 * character the launcher's font lacks.
 */
static void check_icon_language(void)
{
	static const struct apps_desc app = { .name = "a", .title = "@settings.about" };
	const struct apps_desc *items[] = { &app };
	const struct apps_catalog catalog = { items, 1 };
	struct launcher_model model = { 0 };
	struct honey_motion pan = { 0 };
	struct honey_cell cell = { 0 };
	lv_display_t *disp = lv_display_get_default();
	lv_draw_buf_t *drawn, *english, *chinese;
	unsigned index = 0, dirty = 0, hits, artwork;

	publish_language("en");
	run_for(20);
	CHECK(launcher_model_open(&model, &catalog, 410, 494));
	if (!model.slots)
		return;
	while (index < model.grid.count && launcher_target(&model, index) != &app)
		index++;
	CHECK(honey_cell_at(&model.grid, index, &cell));
	drawn = lv_draw_buf_create(2 * cell.r, 2 * cell.r, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	english =
		lv_draw_buf_create(2 * cell.r, 2 * cell.r, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	chinese =
		lv_draw_buf_create(2 * cell.r, 2 * cell.r, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
	CHECK(drawn && english && chinese);
	launcher_icons_open(lv_screen_active(), &model);
	launcher_icons_update(&pan);
	run_for(100);
	if (drawn && english && chinese) {
		hits = launcher_cache_read().hits;
		paint_cell(index, cell.r, NULL, drawn);
		CHECK_EQ(launcher_cache_read().hits, hits + 1);
		paint_cell(index, cell.r, &app, english);
		CHECK(same_middle(drawn, english, cell.r));

		artwork = launcher_artwork();
		CHECK(lv_display_add_event_cb(disp, count_damage, LV_EVENT_INVALIDATE_AREA,
					      &dirty));
		publish_language("zh");
		run_for(20);
		lv_display_remove_event_cb_with_user_data(disp, count_damage, &dirty);
		CHECK(dirty > 0);
		CHECK(launcher_artwork() != artwork);
		paint_cell(index, cell.r, &app, chinese);
		CHECK(!same_middle(english, chinese, cell.r));
		paint_cell(index, cell.r, NULL, drawn);
		CHECK(same_middle(drawn, chinese, cell.r));
		/* and from the cache again */
		run_for(100);
		hits = launcher_cache_read().hits;
		paint_cell(index, cell.r, NULL, drawn);
		CHECK_EQ(launcher_cache_read().hits, hits + 1);
		CHECK(same_middle(drawn, chinese, cell.r));
	}
	launcher_icons_close();
	CHECK_EQ(launcher_cache_read().used, 0);
	launcher_model_close(&model);
	if (drawn)
		lv_draw_buf_destroy(drawn);
	if (english)
		lv_draw_buf_destroy(english);
	if (chinese)
		lv_draw_buf_destroy(chinese);
	/* Closed: the next change finds no launcher to draw again */
	publish_language("en");
	run_for(20);
}
#endif

/* Once a page has been built: the gui follows the language from then on */
void test_launcher_language(void)
{
#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
	check_icon_language();
#endif
}

/* Needs no finger */
void test_launcher_icons(void)
{
#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
	/* More than there is room for */
	static const struct apps_desc app = { .name = "a", .title = "Zeta" };
	static const struct apps_desc *many[60];

	for (size_t i = 0; i < DC_ARRAY_SIZE(many); i++)
		many[i] = &app;
	check_icon_damage();
	check_icon_tiles(apps_catalog());
	check_icon_tiles(&(struct apps_catalog){ many, DC_ARRAY_SIZE(many) });
#endif
}

void test_registry(void)
{
	static struct apps_desc desc[256];
	static struct apps_page pages[256];
	static const struct apps_desc *items[256];
	static char ids[256][10], paths[256][28];
	const size_t sizes[] = { 4, 16, 32, 64, 128, 256 };
	const struct dc_health_hr_measure measure = { .state = DC_HR_IDLE };

	invalid_manifests();
	invalid_destinations();
	only_on_some();
	check_empty();
	for (int sensor = 0; sensor < 2; sensor++) {
		check_destinations(0, sensor);
		check_destinations(3, sensor);
		check_destinations(apps_builtin_count, sensor);
		check_settings(sensor);
		/* As the health service does on a watch with a sensor for the heart rate, and it
		 * stays so for the groups after this one */
		if (!sensor)
			CHECK_EQ(dc_publish(&dc_health_hr_measure, &measure, sizeof(measure)),
				 DC_OK);
	}
#if LV_USE_CANVAS
	check_letter_tiles();
	check_symbol_sizes();
#endif
	for (unsigned i = 0; i < 256; i++) {
		snprintf(ids[i], sizeof(ids[i]), "app%u", i);
		snprintf(paths[i], sizeof(paths[i]), "S:apps/%s/main.xml", ids[i]);
		pages[i] = (struct apps_page){ "main", paths[i] };
		desc[i] = (struct apps_desc){
			.name = ids[i],
			.pages = &pages[i],
			.npages = 1,
			.entry = apps_builtin[0]->entry,
		};
		items[i] = &desc[i];
	}
	for (size_t k = 0; k < DC_ARRAY_SIZE(sizes); k++) {
		struct apps_catalog c = { items, sizes[k] };

		CHECK(apps_validate(&c, NULL));
		check_launcher(&c);
		for (size_t i = 0; i < c.count; i++) {
			CHECK(apps_find(&c, ids[i]) == items[i]);
			CHECK(apps_resolve(items[i], 0) == pages + i);
			CHECK(!am_find(ids[i]));
		}
		CHECK(!apps_find(&c, "missing"));
		printf("catalog %u descriptors checked\n", (unsigned)c.count);
	}
	{
		struct apps_catalog c = { items, 256 };
		struct launcher_model model = { 0 };

		desc[0].flags = APP_HIDDEN;
		desc[1].flags = APP_UNAVAILABLE;
		CHECK(launcher_model_open(&model, &c, 410, 494));
		CHECK_EQ(model.grid.count, 256);
		CHECK(!launcher_target(&model, 0));
		CHECK(!launcher_target(&model, 1));
		CHECK(launcher_slot(&model, 1) == items[1]);
		CHECK(launcher_target(&model, 2) == items[2]);
		launcher_model_close(&model);
	}
}
