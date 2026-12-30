// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Maintain one disposable launcher preview.
 */
#include "standby.h"
#include "icons.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "osal/mem.h"
#include <string.h>

static struct launcher_standby_stats stats;
static gui_surface_t saved;
static lv_timer_t *watch;
static struct {
	int width, height, x, y, zoom;
	unsigned artwork;
} key;

struct launcher_standby_stats launcher_standby_read(void)
{
	const lv_draw_buf_t *image = gui_surface_image(saved);
	stats.bytes = image ? image->data_size : 0;
	return stats;
}

static gui_surface_t take(void)
{
	gui_surface_t id = gui_surface_take(saved);

	if (watch)
		lv_timer_delete(watch);
	watch = NULL;
	saved = 0;
	return id;
}

void standby_clear(void)
{
	gui_surface_put(take());
}

static bool room(int width, int height)
{
	struct osal_heap_stats heap;
	size_t size;
	if (width <= 0 || height <= 0)
		return false;
	size = lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB565) * (size_t)height;
	return size <= CONFIG_JANUS_COMPOSITOR_KB * 512u && !osal_heap_stats(&heap) &&
	       heap.size - heap.used >= 3 * size;
}

static bool awake(void)
{
	struct dc_system_screen screen;
	return dc_read(&dc_system_screen, &screen, sizeof(screen)) != DC_OK ||
	       screen.state == DC_SCREEN_ON;
}

/* Account for non-compositor allocations too. Discarding the image alone
 * leaves the dormant viewport intact. No timer stays active when dark. */
static void trim(lv_timer_t *timer)
{
	(void)timer;
	if (!gui_surface_image(saved) || !awake() || key.artwork != launcher_artwork() ||
	    !room(key.width, key.height))
		standby_clear();
}

/* Descriptor order and symbols are immutable after catalog binding. The
 * clock and the letters of titles change, with launcher_artwork(). Never
 * retain a reduced image. */
void standby_save(const struct honeycomb *g, unsigned artwork, gui_surface_t id)
{
	const lv_draw_buf_t *image = gui_surface_image(id);

#ifndef CONFIG_JANUS_LAUNCHER_STANDBY
	return;
#endif
	if (!image || image->header.w != g->width || image->header.h != g->height ||
	    !honey_resting(g) || artwork != launcher_artwork() || !room(g->width, g->height) ||
	    !gui_surface_offer(id))
		return;
	saved = id;
	if (!watch)
		watch = lv_timer_create(trim, 250, NULL);
	if (!watch) {
		standby_clear();
		return;
	}
	key.width = g->width;
	key.height = g->height;
	key.x = g->x;
	key.y = g->y;
	key.zoom = g->zoom;
	key.artwork = artwork;
}

gui_surface_t standby_take(const struct honeycomb *g)
{
	gui_surface_t id = take();
	if (id && g->width == key.width && g->height == key.height && g->x == key.x &&
	    g->y == key.y && g->zoom == key.zoom && key.artwork == launcher_artwork()) {
		stats.hits++;
		return id;
	}
	gui_surface_put(id);
	stats.missed++;
	return 0;
}

#ifdef CONFIG_JANUS_LAUNCHER_STANDBY
/* No layer, navigation entry, page or runtime is created. The offscreen
 * screen and its temporary model live only during the first capture. */
static struct launcher_model seed;
static struct gui_capture_job job;
static lv_obj_t *scratch;
static unsigned artwork;
static bool wanted;

void standby_cancel(void)
{
	wanted = false;
	gui_cancel(&job);
	gui_capture_cancel(&job);
	if (scratch)
		lv_obj_delete(scratch);
	scratch = NULL;
	launcher_model_close(&seed);
}

static void paint(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	for (unsigned i = 0; i < seed.grid.count; i++) {
		struct honey_cell cell;
		lv_area_t box;
		if (!honey_cell_at(&seed.grid, i, &cell))
			continue;
		box = (lv_area_t){ cell.x - cell.r, cell.y - cell.r, cell.x + cell.r - 1,
				   cell.y + cell.r - 1 };
		if (gui_paint_clip(layer, &box))
			launcher_icon_paint(layer, &cell, launcher_slot(&seed, i), LV_OPA_COVER);
	}
}

static void prepare(void *unused)
{
	const struct layer *top = layer_top();
	gui_surface_t result;
	int w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int h = lv_display_get_vertical_resolution(lv_display_get_default());
	int rc;
	(void)unused;
	if (!wanted || !top || strcmp(top->name, "root") || nav_busy() || !room(w, h) || !awake())
		goto done;
	if (!scratch) {
		struct launcher_view last = launcher_viewport();
		seed.grid = (struct honeycomb){
			.width = w, .height = h, .x = last.x, .y = last.y, .zoom = last.zoom
		};
		if (!launcher_model_open(&seed, apps_catalog(), w, h))
			goto done;
		scratch = lv_obj_create(NULL);
		if (!scratch)
			goto done;
		lv_obj_remove_style_all(scratch);
		lv_obj_set_size(scratch, w, h);
		lv_obj_set_style_bg_color(scratch, lv_color_black(), 0);
		lv_obj_set_style_bg_opa(scratch, LV_OPA_COVER, 0);
		if (!lv_obj_add_event_cb(scratch, paint, LV_EVENT_DRAW_MAIN, NULL))
			goto done;
		artwork = launcher_artwork();
	}
	rc = gui_capture_step(&job, scratch, 44, &result);
	if (!rc && !job.reduced && !gui_defer(prepare, &job))
		return;
	if (rc > 0) {
		standby_save(&seed.grid, artwork, result);
		if (saved)
			stats.built++;
		gui_surface_put(result);
	}
done:
	standby_cancel();
}

static void after_root(void *unused)
{
	(void)unused;
	if (wanted && gui_defer(prepare, &job))
		standby_cancel();
}

static void on_screen(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_system_screen *screen = data;
	(void)topic;
	(void)user;
	if (screen->state != DC_SCREEN_ON) {
		standby_cancel();
		standby_clear();
		return;
	}
	standby_warm();
}

void standby_warm(void)
{
	struct launcher_view last = launcher_viewport();

	/* The circular handoff bypasses freeze_grid. A snapshot from before
	 * the last pan must not displace the new resting viewport. */
	if (saved && (last.x != key.x || last.y != key.y || last.zoom != key.zoom ||
		      key.artwork != launcher_artwork()))
		standby_clear();
	if (!wanted && !saved && !launcher_animating() && awake()) {
		wanted = true;
		if (gui_after_frame(after_root, NULL))
			wanted = false;
	}
}

void standby_prepare(void)
{
	const struct dc_system_screen on = { .state = DC_SCREEN_ON };

	/* The WM lasts for the boot. A wake warms the remembered position
	 * only after the root has presented its first frame. */
	(void)dc_subscribe(&dc_system_screen, gui_dc_exec(), on_screen, NULL);
	if (awake())
		on_screen(NULL, &on, NULL);
}
#else
void standby_warm(void)
{
}

void standby_cancel(void)
{
}

void standby_prepare(void)
{
}
#endif
