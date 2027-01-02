// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Draw launcher icons using the active theme and application catalog.
 */
#include "icons.h"
#include "letters.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/text.h"
#include "datacenter/topics/time.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "wm/launcher.h"

#include <string.h>

static void tile(lv_layer_t *layer, int x, int y, int w, int h, int r, uint32_t color, lv_opa_t opa)
{
	lv_draw_rect_dsc_t rect;
	lv_area_t a = { x - w / 2, y - h / 2, x - w / 2 + w - 1, y - h / 2 + h - 1 };
	lv_draw_rect_dsc_init(&rect);
	rect.bg_color = lv_color_hex(color);
	rect.bg_opa = opa;
	rect.radius = r;
	lv_draw_rect(layer, &rect, &a);
}

static void hand(lv_layer_t *layer, const struct honey_cell *cell, int length, int angle, int width,
		 uint32_t color, lv_opa_t opa)
{
	lv_draw_line_dsc_t line;
	lv_draw_line_dsc_init(&line);
	line.p1.x = cell->x;
	line.p1.y = cell->y;
	line.p2.x = cell->x + length * lv_trigo_sin(angle) / 32768;
	line.p2.y = cell->y - length * lv_trigo_sin(angle + 90) / 32768;
	line.width = width;
	line.round_start = line.round_end = 1;
	line.color = lv_color_hex(color);
	line.opa = opa;
	lv_draw_line(layer, &line);
}

static unsigned launcher_minute(void)
{
	struct dc_time_clock now = { 0 };
	dc_read(&dc_time_clock, &now, sizeof(now));
	return now.hour * 60 + now.minute;
}

unsigned launcher_artwork(void)
{
	lv_subject_t *changes = gui_language_changes();
	unsigned languages = changes ? (unsigned)lv_subject_get_int(changes) : 0;

	return languages * 24 * 60 + launcher_minute();
}

static void home_face(lv_layer_t *layer, const struct honey_cell *cell, lv_opa_t opa)
{
	struct dc_time_clock now = { 0 };
	int r = cell->r, x = cell->x, y = cell->y;
	tile(layer, x, y, r * 2, r * 2, r, 0xffffff, opa);
	if (r < 8)
		return;
	dc_read(&dc_time_clock, &now, sizeof(now));
	for (int i = 0; i < 360; i += 30) {
		int dx = r * 4 / 5 * lv_trigo_sin(i) / 32768;
		int dy = r * 4 / 5 * lv_trigo_sin(i + 90) / 32768;
		int size = LV_MAX(1, r / (i % 90 ? 16 : 10));
		tile(layer, x + dx, y - dy, size, size, size, 0x242426, opa);
	}
	hand(layer, cell, r / 2, (now.hour % 12) * 30 + now.minute / 2, LV_MAX(2, r / 9), 0x141416,
	     opa);
	hand(layer, cell, r * 7 / 10, now.minute * 6, LV_MAX(1, r / 12), 0x141416, opa);
	tile(layer, x, y, r / 5, r / 5, r, 0xff5218, opa);
}

/* The font of an icon: it takes the same share of the icon at every size, as the drawings do */
static const lv_font_t *icon_font(const struct honey_cell *c)
{
	return launcher_letters(c->r * 4 / 5);
}

/* One letter or symbol in the middle of a cell. A text not kept for good is copied with the draw
 * task (copy). */
static void glyph(lv_layer_t *layer, const struct honey_cell *c, const char *text, bool copy,
		  uint32_t color, lv_opa_t opa)
{
	lv_draw_label_dsc_t label;
	lv_area_t area = { c->x - c->r, c->y - c->r, c->x + c->r - 1, c->y + c->r - 1 };

	lv_draw_label_dsc_init(&label);
	label.font = icon_font(c);
	label.opa = opa;
	label.color = lv_color_hex(color);
	label.align = LV_TEXT_ALIGN_CENTER;
	label.text = text;
	label.text_local = copy;
	area.y1 = c->y - lv_font_get_line_height(label.font) / 2;
	lv_draw_label(layer, &label, &area);
}

static void draw_wave(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	static const int heights[] = { 7, 13, 24, 16, 30, 14, 9 };
	int w = LV_MAX(2, c->r / 9);

	(void)bg;
	for (int i = 0; i < 7; i++)
		tile(layer, c->x + (i - 3) * c->r / 5, c->y, w, heights[i] * c->r / 20, w, 0xffffff,
		     opa);
}

static void draw_music(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	(void)bg;
	glyph(layer, c, LV_SYMBOL_AUDIO, false, 0xffffff, opa);
}

static void draw_chat(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	int x = c->x, y = c->y, r = c->r;

	tile(layer, x, y, 7 * r / 5, r, r / 3, 0xffffff, opa);
	tile(layer, x - r / 3, y + r * 9 / 20, r / 4, r / 3, r / 10, 0xffffff, opa);
	for (int i = -1; i <= 1; i++)
		tile(layer, x + i * r / 3, y, r / 5, r / 5, r, bg, opa);
}

static void draw_clock(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	int x = c->x, y = c->y, r = c->r;
	int w = LV_MAX(2, r / 10);

	(void)bg;
	tile(layer, x, y, 3 * r / 2, 3 * r / 2, r, 0xfff9eb, opa);
	tile(layer, x, y - r / 4, w, r / 2 + w, w, 0x252435, opa);
	tile(layer, x + r / 6, y, r / 3 + w, w, w, 0x252435, opa);
	tile(layer, x, y, 2 * w, 2 * w, w, 0xf44732, opa);
}

/* Two notes and the beam that joins them, which rises to the right */
static void draw_note(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	int x = c->x, y = c->y, r = c->r;
	int w = LV_MAX(2, r / 8), rise = LV_MAX(1, r / 8);
	lv_draw_line_dsc_t beam;

	(void)bg;
	lv_draw_line_dsc_init(&beam);
	beam.width = LV_MAX(2, r / 4);
	beam.color = lv_color_hex(0xffffff);
	beam.opa = opa;
	beam.p1.x = x - r * 3 / 10 - w / 2;
	beam.p1.y = y - r * 4 / 10 + rise / 2;
	beam.p2.x = x + r * 5 / 10 + w / 2;
	beam.p2.y = y - r * 4 / 10 - rise / 2;
	lv_draw_line(layer, &beam);
	for (int i = 0; i < 2; i++) {
		int stem = i ? x + r * 5 / 10 : x - r * 3 / 10, up = i ? -rise / 2 : rise / 2;

		tile(layer, stem, y + up, w, r * 9 / 10, 0, 0xffffff, opa);
		tile(layer, stem - r * 3 / 20, y + r * 9 / 20 + up, r * 4 / 10, r * 3 / 10, r,
		     0xffffff, opa);
	}
}

/* Eight square teeth round a disc with a hole in the tile's colour */
static void draw_gear(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	int x = c->x, y = c->y, r = c->r;
	lv_draw_line_dsc_t tooth;

	lv_draw_line_dsc_init(&tooth);
	tooth.width = LV_MAX(2, r / 4);
	tooth.color = lv_color_hex(0xffffff);
	tooth.opa = opa;
	for (int angle = 0; angle < 360; angle += 45) {
		int dx = lv_trigo_sin(angle), dy = lv_trigo_sin(angle + 90);

		tooth.p1.x = x + r * 2 / 5 * dx / 32768;
		tooth.p1.y = y - r * 2 / 5 * dy / 32768;
		tooth.p2.x = x + r * 3 / 4 * dx / 32768;
		tooth.p2.y = y - r * 3 / 4 * dy / 32768;
		lv_draw_line(layer, &tooth);
	}
	tile(layer, x, y, r * 6 / 5, r * 6 / 5, r, 0xffffff, opa);
	tile(layer, x, y, r * 9 / 20, r * 9 / 20, r, bg, opa);
}

/* Two shoe prints, the toes a little outward and the left one a step ahead: a sole and a heel each,
 * thick lines from one end to the other, in hundredths of r along the foot from its middle */
static void draw_steps(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	static const struct {
		int8_t from, to, width;
	} parts[] = { { 12, 34, 48 }, { -46, -40, 40 } };
	lv_draw_line_dsc_t line;
	int r = c->r;

	(void)bg;
	lv_draw_line_dsc_init(&line);
	line.round_start = line.round_end = 1;
	line.color = lv_color_hex(0x2b2400);
	line.opa = opa;
	for (int side = -1; side <= 1; side += 2) {
		int x = c->x + side * r * 33 / 100, y = c->y + side * r * 14 / 100;

		for (size_t i = 0; i < DC_ARRAY_SIZE(parts); i++) {
			line.width = r * parts[i].width / 100;
			line.p1.x = x + side * r * parts[i].from / 500;
			line.p1.y = y - r * parts[i].from / 100;
			line.p2.x = x + side * r * parts[i].to / 500;
			line.p2.y = y - r * parts[i].to / 100;
			lv_draw_line(layer, &line);
		}
	}
}

/* Six circles around the middle, brighter where they overlap */
static void draw_flower(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	int r = c->r, petal = r * 7 / 10;

	(void)bg;
	for (int angle = 0; angle < 360; angle += 60)
		tile(layer, c->x + r * 7 / 20 * lv_trigo_sin(angle) / 32768,
		     c->y - r * 7 / 20 * lv_trigo_sin(angle + 90) / 32768, petal, petal, r,
		     0xffffff, (lv_opa_t)(opa * 2 / 5));
}

/* A heart of two thick lines, each round at the end that is a lobe and square at the other, where
 * they cross at the tip, in hundredths of r from the middle of the tile */
static void draw_heart(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa)
{
	lv_draw_line_dsc_t line;
	int r = c->r;

	(void)bg;
	lv_draw_line_dsc_init(&line);
	line.round_start = 1;
	line.width = r * 72 / 100;
	line.color = lv_color_hex(0xff3347);
	line.opa = opa;
	for (int side = -1; side <= 1; side += 2) {
		line.p1.x = c->x + side * r * 255 / 1000;
		line.p1.y = c->y - r * 18 / 100;
		line.p2.x = c->x - side * r * 255 / 1000;
		line.p2.y = c->y + r * 33 / 100;
		lv_draw_line(layer, &line);
	}
}

/*
 * The launcher's symbols, by the name a descriptor's icon gives: the tile's colour and what is
 * drawn on it, at a radius of 10 or more. A name not here draws the letter tile.
 */
static const struct symbol {
	const char *name;
	uint32_t color;
	void (*draw)(lv_layer_t *layer, const struct honey_cell *c, uint32_t bg, lv_opa_t opa);
} symbols[] = {
	{ "wave", 0xff3b5b, draw_wave },     { "music", 0x1897ff, draw_music },
	{ "chat", 0x28c975, draw_chat },     { "clock", 0xff9226, draw_clock },
	{ "gear", 0x8e8e93, draw_gear },     { "steps", 0xffd60a, draw_steps },
	{ "flower", 0x12a594, draw_flower }, { "note", 0xfa2d55, draw_note },
	{ "heart", 0xffffff, draw_heart },
};

/* The tile of a destination whose icon names no symbol */
#define LETTER_TILE 0x5e5ce6
/* The tile of one that is unavailable, whatever its symbol */
#define DIM_TILE 0x3a3a3c

static const struct symbol *find_symbol(const char *name)
{
	for (size_t i = 0; name && i < DC_ARRAY_SIZE(symbols); i++)
		if (!strcmp(name, symbols[i].name))
			return &symbols[i];
	return NULL;
}

/* The title a destination shows: its title, its translation when it is "@key", or its name */
static const char *title_of(const struct apps_desc *app)
{
	const char *title = app->title && *app->title ? app->title : app->name;

	return title[0] == '@' ? gui_tr(title + 1) : title;
}

/* The first character of text as UTF-8 in out, terminated, and its code point; 0 if none */
static uint32_t first_char(const char *text, char out[5])
{
	const unsigned char *s = (const unsigned char *)text;
	size_t n = s[0] < 0x80		 ? 1 :
		   (s[0] & 0xe0) == 0xc0 ? 2 :
		   (s[0] & 0xf0) == 0xe0 ? 3 :
		   (s[0] & 0xf8) == 0xf0 ? 4 :
					   0;
	uint32_t code = s[0] & (n > 1 ? 0x7f >> n : 0x7f);

	for (size_t i = 1; i < n; i++) {
		if ((s[i] & 0xc0) != 0x80)
			return 0;
		code = code << 6 | (s[i] & 0x3f);
	}
	if (!n || !code)
		return 0;
	memcpy(out, s, n);
	out[n] = '\0';
	return code;
}

/*
 * The first letter of the destination's translated title on its tile. The launcher draws in its
 * built-in font, which has Latin letters only: a letter it lacks leaves the tile plain rather
 * than draw a placeholder box.
 */
static void draw_letter(lv_layer_t *layer, const struct honey_cell *c, const struct apps_desc *app,
			lv_opa_t opa)
{
	lv_font_glyph_dsc_t dsc;
	char letter[5];
	uint32_t code = first_char(title_of(app), letter);

	if (code && lv_font_get_glyph_dsc(icon_font(c), &dsc, code, 0))
		glyph(layer, c, letter, true, 0xffffff, opa);
}

void launcher_icon_paint(lv_layer_t *layer, const struct honey_cell *c, const struct apps_desc *app,
			 lv_opa_t opa)
{
	const struct symbol *symbol;
	uint32_t bg;

	if (!opa)
		return;
	if (!app) {
		home_face(layer, c, opa);
		return;
	}
	symbol = find_symbol(app->icon);
	bg = app->flags & APP_UNAVAILABLE ? DIM_TILE : symbol ? symbol->color : LETTER_TILE;
	tile(layer, c->x, c->y, 2 * c->r, 2 * c->r, c->r, bg, opa);
	if (c->r < 10)
		return;
	if (symbol)
		symbol->draw(layer, c, bg, opa);
	else
		draw_letter(layer, c, app, opa);
}

/* An icon's tile, drawn as large as an icon gets. Each entry is valid for one menu session. The
 * draw callback only reads entries. The GUI timer may replace one between refreshes. */
struct tile_entry {
	unsigned index;
	lv_draw_buf_t *image;
};

static struct launcher_cache_stats stats;
static const struct launcher_model *source;
static struct tile_entry tiles[32];
/* The radius of all of them */
static int radius;
static lv_obj_t *canvas;
static lv_timer_t *worker;
static struct honeycomb forecast;
static bool coasting;
static unsigned clock_minute;
static dc_sub_t clock_sub;
static lv_observer_t *language;

struct launcher_cache_stats launcher_cache_read(void)
{
	return stats;
}

static void drop(struct tile_entry *entry)
{
	if (!entry->image)
		return;
	stats.used -= entry->image->data_size;
	stats.entries--;
	lv_image_cache_drop(entry->image);
	lv_draw_buf_destroy(entry->image);
	entry->image = NULL;
}

static struct tile_entry *find(unsigned index)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(tiles); i++)
		if (tiles[i].image && tiles[i].index == index)
			return &tiles[i];
	return NULL;
}

bool launcher_icon_tile(unsigned index, const struct honey_cell *cell, lv_opa_t opa, bool moving,
			struct gui_tile *out)
{
	struct tile_entry *entry = find(index);

	/* Shrunk only while something moves: a grid at rest and the captured grid always use
	 * exact native art. Never magnify a tile. */
	if (!entry || (!index && clock_minute != launcher_minute()) || radius < cell->r ||
	    (!moving && radius != cell->r))
		return false;
	*out = (struct gui_tile){
		.src = entry->image,
		.to = { .bounds = { cell->x - cell->r, cell->y - cell->r, cell->x + cell->r - 1,
				    cell->y + cell->r - 1 },
			/* Include the coverage fringe in the cached circle. */
			.circular = true,
			.radius = cell->r + 1,
			.opacity = opa },
	};
	return true;
}

void launcher_icons_drawn(unsigned count)
{
	stats.hits += count;
}

void launcher_icon_draw(lv_layer_t *layer, unsigned index, const struct honey_cell *cell,
			lv_opa_t opa, bool moving)
{
	struct gui_tile tile;

	if (launcher_icon_tile(index, cell, opa, moving, &tile)) {
		gui_snapshot_draw(layer, tile.src, &tile.to);
		stats.hits++;
		return;
	}
	launcher_icon_paint(layer, cell, launcher_slot(source, index), opa);
	stats.misses++;
}

#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
#define LIMIT (CONFIG_JANUS_LAUNCHER_ICON_KB * 1024U)

static bool raster(struct tile_entry *entry, unsigned slot)
{
	struct honey_cell cell = { radius, radius, radius };
	lv_layer_t layer;
	lv_obj_t *scratch;
	lv_draw_buf_t *buf =
		lv_draw_buf_create(2 * radius, 2 * radius, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);

	if (!buf)
		return false;
	if (buf->data_size > LIMIT - stats.used) {
		lv_draw_buf_destroy(buf);
		return false;
	}
	/* A newly attached widget invalidates its bounds before it can
	 * be hidden. Keep transient paint off the active display tree. */
	scratch = lv_canvas_create(NULL);
	if (!scratch) {
		lv_draw_buf_destroy(buf);
		return false;
	}
	lv_draw_buf_clear(buf, NULL);
	lv_canvas_set_draw_buf(scratch, buf);
	lv_canvas_init_layer(scratch, &layer);
	if (!slot)
		clock_minute = launcher_minute();
	launcher_icon_paint(&layer, &cell, launcher_slot(source, slot), LV_OPA_COVER);
	lv_canvas_finish_layer(scratch, &layer);
	lv_obj_delete(scratch);
	*entry = (struct tile_entry){ slot, buf };
	stats.entries++;
	stats.used += buf->data_size;
	stats.peak = LV_MAX(stats.peak, stats.used);
	return true;
}

/* Tiles are made for the lowest first and given up from the highest: from the middle outwards */
static int rank(unsigned index)
{
	const struct honeycomb *g = &forecast;

	return LV_ABS(g->x + g->nodes[index].x * g->pitch / 256) +
	       LV_ABS(g->y + g->nodes[index].y * g->pitch / 256);
}

/* Make the tile of an icon that has none. Without room for it, one of a higher rank is given up. */
static bool make(unsigned slot)
{
	uint32_t bytes =
		lv_draw_buf_width_to_stride(2 * radius, LV_COLOR_FORMAT_RGB565) * 2 * radius;
	struct tile_entry *room = NULL, *last = NULL;
	int highest = rank(slot);

	for (size_t i = 0; i < DC_ARRAY_SIZE(tiles) && !room; i++)
		if (!tiles[i].image && bytes <= LIMIT - stats.used)
			room = &tiles[i];
	for (size_t i = 0; i < DC_ARRAY_SIZE(tiles) && !room; i++) {
		if (tiles[i].image && rank(tiles[i].index) > highest) {
			highest = rank(tiles[i].index);
			last = &tiles[i];
		}
	}
	if (last)
		drop(last);
	room = room ? room : last;
	return room && raster(room, slot);
}

/* How often, in ms: at rest there is nothing else to do, and the next motion is to find them */
#define PERIOD		4
#define COASTING_PERIOD 12

/* One tile per turn. A grid that zooms or slides needs the time itself. */
static void warm(lv_timer_t *timer)
{
	int lowest = INT32_MAX;
	unsigned slot = 0;

	if (gui_motion_busy() && !coasting)
		return;
	for (unsigned i = 0; i < forecast.count && !lv_obj_is_hidden(canvas); i++) {
		if (rank(i) < lowest && !find(i)) {
			lowest = rank(i);
			slot = i;
		}
	}
	if (lowest == INT32_MAX || !make(slot))
		lv_timer_pause(timer);
}
#endif

void launcher_icons_moving(void)
{
#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
	if (canvas && !lv_obj_is_hidden(canvas) && !find(0))
		make(0);
#endif
}

static void clock_changed(const struct dc_topic *topic, const void *data, void *user)
{
	struct honey_cell c;
	struct tile_entry *entry;
	lv_area_t dirty;

	(void)topic;
	(void)data;
	(void)user;
	if (!canvas || clock_minute == launcher_minute())
		return;
	clock_minute = launcher_minute();
	entry = find(0);
	if (entry)
		drop(entry);
	if (!honey_cell_at(&source->grid, 0, &c))
		return;
	dirty = (lv_area_t){ c.x - c.r, c.y - c.r, c.x + c.r - 1, c.y + c.r - 1 };
	lv_obj_invalidate_area(canvas, &dirty);
	if (worker)
		lv_timer_resume(worker);
}

/* The letters are those of titles in another language now. Also called as it is added, with no
 * tile there yet. */
static void language_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	(void)observer;
	(void)subject;
	for (size_t i = 0; i < DC_ARRAY_SIZE(tiles); i++)
		drop(&tiles[i]);
	lv_obj_invalidate(canvas);
	if (worker)
		lv_timer_resume(worker);
}

void launcher_icons_open(lv_obj_t *owner, const struct launcher_model *model)
{
	lv_subject_t *changes = gui_language_changes();

	canvas = owner;
	source = model;
	radius = honey_max_radius(&model->grid);
	clock_minute = launcher_minute();
	clock_sub = dc_subscribe(&dc_time_clock, gui_dc_exec(), clock_changed, NULL);
	if (changes)
		language = lv_subject_add_observer(changes, language_changed, NULL);
	stats = (struct launcher_cache_stats){ 0 };
#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
	worker = lv_timer_create(warm, PERIOD, NULL);
#endif
}

void launcher_icons_update(const struct honey_motion *pan)
{
	if (!worker)
		return;
	coasting = !pan->zooming && (pan->dragging || pan->running);
	forecast = source->grid;
	if (coasting) {
		forecast.x += pan->vx * 48 / 256;
		forecast.y += pan->vy * 48 / 256;
		honey_bound(&forecast, 0);
	}
#if defined(CONFIG_JANUS_LAUNCHER_ICON_KB) && CONFIG_JANUS_LAUNCHER_ICON_KB > 0
	lv_timer_set_period(worker, coasting ? COASTING_PERIOD : PERIOD);
#endif
	lv_timer_resume(worker);
}

void launcher_icons_close(void)
{
	if (clock_sub)
		dc_unsubscribe(clock_sub);
	clock_sub = NULL;
	if (language)
		lv_observer_remove(language);
	language = NULL;
	if (worker)
		lv_timer_delete(worker);
	worker = NULL;
	coasting = false;
	for (size_t i = 0; i < DC_ARRAY_SIZE(tiles); i++)
		drop(&tiles[i]);
	canvas = NULL;
	source = NULL;
	forecast = (struct honeycomb){ 0 };
}
