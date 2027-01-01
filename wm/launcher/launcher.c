// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Manage launcher input and interruptible application transitions.
 */
#include "wm/launcher.h"
#include "wm/navigation.h"
#include "model.h"
#include "icons.h"
#include "standby.h"
#include "wm/layer.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "osal/log.h"
#include "osal/time.h"
#include "gui/honeycomb.h"
#include "gui/gui.h"
#include "gui/face.h"
#include "gui/gesture.h"
#include "gui/still.h"
#include "gui/transition.h"
#include "gui/motion.h"
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

static void crown_press(void);
static void launcher_press(void);
static void launcher_rotate(int steps, int phases);

/* The crown while the menu is on top: a press is the menu's press and a turn its rotation. The
 * menu takes both, whatever its state makes of them. The side key has no meaning here. */
static bool input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS)
		crown_press();
	else if (ev->kind == WM_INPUT_CROWN_TURN)
		launcher_rotate(ev->steps, ev->phases);
	else
		return false;
	return true;
}

static void uncovered(void);

static const struct layer menu = { .name = "launcher", .input = input, .uncovered = uncovered };
static struct launcher_model model;
static struct honey_motion pan;
static lv_obj_t *canvas;
static lv_obj_t *shield;
static lv_point_t start, last;
static bool moved;
/* The icon the finger went down on, -1 for none */
static int touched = -1;
static nav_token_t current, prediction;
static int predicted = -1;
static bool opening;
static bool returning_home, expanding_face;
static struct gui_capture_job preview;
static struct gui_face_sample *face_sample;
static int candidate = -1, progress;
/* When the picture of the candidate was asked for, and the strips drawn of it since */
static uint32_t asked;
static unsigned strips;
/* How far a picture that came late is behind the zoom: it starts as large as the icon */
static struct gui_motion behind;
/* What the crown turns while the grid is being captured and revealed, which must not change it. The
 * grid takes it over once it is there. */
static struct honey_motion queued_turn;

static void destroy(void);
static void start_glide(void);

/* The last steps the grid itself: a turn's zoom and its end, a finger's throw */
static struct gui_motion reveal, expand, recenter, gliding;
static lv_point_t pan_from, pan_to;
/* The zoom at both ends of a slide: a press takes the grid back to its resting size on the way */
static int zoom_from, zoom_to;
static bool open_after_pan, dial_launch;
/* The app that menu_launch() launches, which nobody sees, and what it found for one that comes to
 * nothing: whether the menu was open, with its grid where, and the app that was launched from it */
static const char *unseen;
static struct {
	bool open;
	lv_point_t place;
	const char *app;
} found;
static unsigned selection;
static struct gui_scene scene;
/* The grid is painted as while it moves: its icons may be shrunk from their tiles */
static bool in_motion;
static struct honey_cell origin;
static bool committed;
static struct gui_capture_job capture;
/* What the captured grid shows: its drawings and where it was */
static unsigned grid_artwork;
static lv_point_t grid_place;
static int grid_zoom;
static enum {
	IDLE,
	SHOW_GRID,
	HIDE_GRID,
	SHOW_APP,
	HIDE_APP
} pending;

/* The feedback of the crown's turns, as docs/architecture/input.md has it. What the turns
 * moving the zoom add up to is counted in phases, a pulse to each detent of them. A turn into a
 * stop is counted apart: those phases are not motion, and must not be felt as the first half of
 * a detent once the turn goes back the other way */
static int haptic_phases;
static int haptic_edge_phases;
/* The stop a turn into it has announced, -1 at the overview's and +1 at the open one's. Until
 * a turn moves, further turns that way say nothing */
static int haptic_edge;

/* One pulse, asked without a reply and without waiting: a turn never waits for the service,
 * and a system without one hears nothing */
static void play_haptic(const char *pattern)
{
	struct dc_haptics_play a = { .at_ms = osal_time_ms() };

	strcpy(a.pattern, pattern);
	(void)dc_call(&dc_haptics_play, &a, sizeof(a), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);
}

/* The feedback of the turns to come starts over: nothing counted, no stop announced */
static void reset_haptics(void)
{
	haptic_phases = 0;
	haptic_edge_phases = 0;
	haptic_edge = 0;
}

/* A turn into the stop in its direction, by its phases: a whole detent of them announces that
 * stop once, and latches it. Less than that is kept for the turns to come, in int64_t so that
 * no number of phases can overflow the count */
static void edge_haptic(int phases, int dir)
{
	int64_t edge;

	haptic_phases = 0;
	if (haptic_edge == dir) {
		haptic_edge_phases = 0;
		return;
	}
	/* The phases of a turn into the other stop do not count here */
	if ((dir > 0) != (haptic_edge_phases > 0))
		haptic_edge_phases = 0;
	edge = (int64_t)haptic_edge_phases + phases;
	haptic_edge_phases = (int)(edge % WM_CROWN_DETENT);
	if (edge / WM_CROWN_DETENT == 0)
		return;
	haptic_edge_phases = 0;
	haptic_edge = dir;
	play_haptic("edge");
}

/* A turn that moved the zoom by so many phases feels a detent to each four of them, keeping
 * the remainder; a bounce of phases adds up to nothing until a whole detent has gone one way.
 * Moving clears the stop announced. A turn that moved nothing turned into a stop */
static void zoom_haptic(int moved, int phases)
{
	int64_t detents;

	if (!moved) {
		edge_haptic(phases, phases > 0 ? 1 : -1);
		return;
	}
	haptic_edge = 0;
	haptic_edge_phases = 0;
	detents = (int64_t)haptic_phases + moved;
	haptic_phases = (int)(detents % WM_CROWN_DETENT);
	if (detents / WM_CROWN_DETENT != 0)
		play_haptic("detent");
}

static void remove_shield(void)
{
	if (shield)
		lv_obj_delete(shield);
	shield = NULL;
}

static void cancel_capture(void)
{
	queued_turn = (struct honey_motion){ 0 };
	remove_shield();
	gui_cancel(&capture);
	gui_capture_cancel(&capture);
	pending = IDLE;
}

int launcher_animating(void)
{
	return pending || opening || expand.active || reveal.active || recenter.active;
}

/* A redraw begins. All of the grid is painted again as it begins to move, or an app over it, and as
 * that ends: an icon shrunk from its tile is not quite the one painted, and a smaller area painted
 * again would show a part of each. While the grid is captured, or shown as it was captured, it
 * stays as it is. */
static void refr_start(lv_event_t *e)
{
	bool moves = opening || gliding.active || recenter.active || reveal.active ||
		     expand.active || pan.dragging;
	(void)e;

	if (pending || scene.planes[0].surface)
		return;
	if (moves)
		launcher_icons_moving();
	if (moves == in_motion)
		return;
	in_motion = moves;
	lv_obj_invalidate(canvas);
}

/* The icons to paint within a clip, one after another */
struct icon_walk {
	lv_area_t clip;
	unsigned next;
	int scale, opacity, neighbours, center;
};

static struct icon_walk walk_icons(const lv_area_t *clip, const struct gui_transform *view)
{
	const struct honeycomb *g = &model.grid;
	int open = LV_CLAMP(0, reveal.value, TR_ONE);
	/* Fade neighbours between detents three and five, symmetrically on reversal. */
	int range = HONEY_MAX_ZOOM - HONEY_NORMAL_ZOOM;
	int fade = LV_CLAMP(0, 5 * range - 7 * (g->zoom - HONEY_NORMAL_ZOOM), 2 * range);
	struct icon_walk w = { .clip = *clip,
			       .scale = TR_ONE - (TR_ONE - open) * 3 / 8,
			       .opacity = view->opacity,
			       .neighbours = view->opacity * fade / (2 * range) };

	w.center = w.neighbours < w.opacity ? honey_target(g, &pan) : -1;
	return w;
}

static bool next_icon(struct icon_walk *w, struct honey_cell *c, unsigned *index, lv_opa_t *opa)
{
	const struct honeycomb *g = &model.grid;
	const struct gui_plane *app = &scene.planes[1];
	const struct gui_transform *cover = &app->transform;
	bool opaque = app->surface && cover->opacity == LV_OPA_COVER;

	while (w->opacity && w->next < g->count) {
		unsigned i = w->next++;
		int alpha = (int)i == w->center ? w->opacity : w->neighbours;
		lv_area_t box;

		if (!alpha || !honey_cell_at(g, i, c))
			continue;
		c->x = g->width / 2 + (c->x - g->width / 2) * w->scale / TR_ONE;
		c->y = g->height / 2 + (c->y - g->height / 2) * w->scale / TR_ONE;
		c->r = c->r * w->scale / TR_ONE;
		/* The grid remains stationary behind the expanding app. Skip icons
		 * outside the repaint region or covered throughout its visible part. */
		box = (lv_area_t){ LV_MAX(c->x - c->r, w->clip.x1), LV_MAX(c->y - c->r, w->clip.y1),
				   LV_MIN(c->x + c->r - 1, w->clip.x2),
				   LV_MIN(c->y + c->r - 1, w->clip.y2) };
		if (c->r < 2 || box.x1 > box.x2 || box.y1 > box.y2 ||
		    (opaque && gui_transform_covers(cover, &box)))
			continue;
		*index = i;
		*opa = alpha;
		return true;
	}
	return false;
}

static void paint_grid(lv_layer_t *layer, const struct gui_transform *view, void *user)
{
	lv_area_t clip = view->bounds;
	struct icon_walk w;
	struct honey_cell c;
	unsigned index;
	lv_opa_t opa;
	(void)user;

	if (!gui_paint_clip(layer, &clip))
		return;
	w = walk_icons(&clip, view);
	while (next_icon(&w, &c, &index, &opa))
		launcher_icon_draw(layer, index, &c, opa, in_motion);
}

/* The same as pictures, as far as every icon to paint has a tile */
static int grid_tiles(struct gui_tile *out, unsigned max, const lv_area_t *clip,
		      const struct gui_transform *view, void *user)
{
	struct icon_walk w = walk_icons(clip, view);
	struct honey_cell c;
	unsigned index, n = 0;
	lv_opa_t opa;
	(void)user;

	while (next_icon(&w, &c, &index, &opa))
		if (n == max || !launcher_icon_tile(index, &c, opa, in_motion, &out[n++]))
			return -1;
	launcher_icons_drawn(n);
	return n;
}

static void live_grid(void)
{
	gui_scene_live(&scene, 0, paint_grid, NULL);
	gui_scene_tiles(&scene, 0, grid_tiles);
}

/* In the place of the canvas' own drawing, whose background would fill the screen below a
 * picture that covers it too. LVGL still asks the canvas what it covers. */
static void draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);

	lv_event_stop_processing(e);
	if (lv_obj_get_style_bg_opa(canvas, LV_PART_MAIN) == LV_OPA_COVER)
		gui_scene_compose(&scene, layer, lv_color_black());
	else
		gui_scene_draw(&scene, layer);
}

/* The grid is where it stays, and nothing is left of a turn of the crown: a turn of many detents at
 * once launches before the grid has moved at all, and would go on once the launch is taken back */
static bool grid_rests(void)
{
	return honey_resting(&model.grid) && !pan.zooming;
}

/* The grid back to its resting size and place. False if there is nothing to restore */
static bool restore_grid(void)
{
	if (grid_rests())
		return false;
	honey_restore(&model.grid, &pan, lv_tick_get());
	start_glide();
	return true;
}

/* The grid at its resting size at once, for when it is not seen */
static void rest_grid(void)
{
	honey_restore(&model.grid, &pan, 0);
	honey_tick(&model.grid, &pan, 1401);
}

/* Where the grid comes to rest from where it is now, once what goes on has been taken back */
static lv_point_t resting_place(void)
{
	struct honeycomb grid = model.grid;
	struct honey_motion motion = pan;

	honey_restore(&grid, &motion, 0);
	honey_tick(&grid, &motion, 1401);
	return (lv_point_t){ grid.x, grid.y };
}

/* The grid at its home place, or on its way from it and back */
static bool at_home(void)
{
	lv_point_t place = resting_place();

	return !place.x && !place.y;
}

/*
 * What a turn of the crown would open now (honey_target()): the watch face at the grid's home
 * place, or the destination in the middle. Its page, if there is one already, has its picture made
 * ready for the turn to find: soon, as the menu opens, or while nothing else goes on, once the grid
 * has come to rest. No app is started for it.
 */
static void expect_target(bool soon)
{
	int i = honey_target(&model.grid, &pan);
	const struct apps_desc *app = i > 0 ? launcher_target(&model, i) : NULL;

	gui_still_next(!i ? nav_menu_face_host() : app ? nav_resident_host(app->name) : NULL, soon);
}

/* What was over the grid may have had the pictures of its own made in the place of that one */
static void uncovered(void)
{
	if (!launcher_animating() && !opening && !gliding.active)
		expect_target(false);
}

static void app_frame(void *user, int32_t value, bool done)
{
	int p = LV_CLAMP(0, value, TR_ONE);
	struct gui_transform view;

	/* On the way back into the icon: to where that is, which moves with the grid */
	if (!expand.target) {
		if (pan.running && !committed) {
			honey_tick(&model.grid, &pan, lv_tick_get());
			lv_obj_invalidate(canvas);
		}
		honey_cell_at(&model.grid, selection, &origin);
	}
	view = launcher_geometry(&model.grid, origin, p);
	(void)user;
	gui_scene_move(&scene, 1, &view);
	gui_scene_invalidate(&scene, canvas);
	if (!done)
		return;
	if (p && !expanding_face && !committed && (layer_top() != &menu || nav_commit(current))) {
		LOG_WRN("Launcher handoff rejected at slot %u", selection);
		if (scene.planes[1].surface) {
			gui_motion_to(&expand, 0, 190, app_frame, NULL);
			return;
		}
		p = 0;
	}
	gui_scene_remove(&scene, 1);
	gui_scene_invalidate(&scene, canvas);
	if (expanding_face) {
		expanding_face = false;
		if (p && layer_top() == &menu && !nav_menu_home() && !nav_menu_exit()) {
			gui_motion_set(&expand, 0, 0);
			destroy();
			standby_warm();
			return;
		}
		p = 0;
	}
	if (p) {
		/* Restore the resting lattice while completely covered. Closing
		 * now lands on the actual icon without a second zoom animation. */
		rest_grid();
		honey_center(&model.grid, selection);
		honey_bound(&model.grid, 0);
		honey_cell_at(&model.grid, selection, &origin);
		committed = true;
		lv_obj_set_hidden(canvas, true);
		gui_still_next(NULL, false);
		return;
	}
	if (committed) {
		if (nav_leave(current)) {
			gui_motion_set(&expand, TR_ONE, 0);
			lv_obj_set_hidden(canvas, true);
			return;
		}
	} else {
		nav_cancel(current);
	}
	current = 0;
	committed = false;
	if (!restore_grid())
		expect_target(false);
	gui_motion_set(&expand, 0, 0);
	launcher_icons_update(&pan);
}

static unsigned app_duration(bool open)
{
	return open ? 215 : 170;
}

static void capture_app(void *unused)
{
	bool open = pending == SHOW_APP;
	lv_obj_t *host = committed ? nav_capture_host(current) : nav_host(current);
	gui_surface_t snap = 0;
	int target = open ? TR_ONE : 0;
	(void)unused;

	if (!host || (open && layer_top() != &menu)) {
		cancel_capture();
		if (!committed)
			app_frame(NULL, 0, true);
		return;
	}
	if (!gui_capture_step(&capture, host, 100, &snap)) {
		if (!gui_schedule(capture_app, &capture, true))
			return;
		gui_capture_cancel(&capture);
	}
	pending = IDLE;
	lv_obj_set_hidden(canvas, false);
	if (!snap) {
		gui_motion_set(&expand, target, 0);
		app_frame(NULL, target, true);
		return;
	}
	gui_scene_snapshot(&scene, 1, snap);
	gui_surface_put(snap);
	app_frame(NULL, expand.value, false);
	gui_motion_to(&expand, target, app_duration(open), app_frame, NULL);
}

/* An icon opens out of the grid while the crown still turns that: the grid stays as it is seen now,
 * and the page comes from where the icon is. How fast the preview was growing, 0 for a grid at
 * rest */
static int hold_grid(unsigned index)
{
	honey_cell_at(&model.grid, index, &origin);
	if (!gliding.active)
		return 0;
	gui_motion_stop(&gliding);
	return LV_MAX(0, honey_preview_speed(&pan));
}

static void animate_app(bool open)
{
	int target = open ? TR_ONE : 0;
	if (expand.active) {
		int distance;
		unsigned ms;

		if (!open && !grid_rests())
			honey_restore(&model.grid, &pan, lv_tick_get());
		/* Short reversals still need several frames. Limit the outgoing
		 * tangent so braking cannot cross into the next stage. */
		distance = LV_ABS(target - expand.value);
		ms = app_duration(open) * lv_sqrt32(distance * TR_ONE) / TR_ONE;
		ms = LV_MAX(ms, 120);
		if (!open && expand.velocity > 0) {
			int room = LV_MAX(0, TR_ONE - expand.value);

			expand.velocity = LV_MIN(expand.velocity, room * 1000 / (int)ms);
		}
		gui_motion_to(&expand, target, ms, app_frame, NULL);
		return;
	}
	pending = open ? SHOW_APP : HIDE_APP;
	if (gui_schedule(capture_app, &capture, true))
		capture_app(NULL);
}

static void drop_preview(void)
{
	if (candidate < 0)
		return;
	gui_cancel(&preview);
	gui_capture_cancel(&preview);
	gui_face_sample_release(&face_sample);
	gui_motion_set(&behind, 0, 0);
	gui_scene_remove(&scene, 1);
	gui_scene_invalidate(&scene, canvas);
	progress = 0;
	candidate = -1;
}

static void cancel_hint(void)
{
	drop_preview();
	gui_cancel(&prediction);
	nav_cancel(prediction);
	prediction = 0;
	predicted = -1;
	if (opening && canvas && !recenter.active)
		restore_grid();
	opening = false;
}

static void predict(int index)
{
	const struct apps_desc *app;
	if (prediction && index == predicted)
		return;
	cancel_hint();
	app = index >= 0 ? launcher_target(&model, index) : NULL;
	prediction = app ? nav_predict(app->name) : 0;
	if (prediction)
		predicted = index;
}

/* The aperture follows the visible grid, including spring-back. Retain
 * the same plane and navigation lease through the final opening frames. */
static void place_preview(void)
{
	struct gui_transform t;
	struct honey_cell cell;

	if (candidate < 0 || !scene.planes[1].surface ||
	    !honey_cell_at(&model.grid, candidate, &cell))
		return;
	progress = LV_MAX(0, honey_preview_progress(model.grid.zoom) - behind.value);
	t = launcher_geometry(&model.grid, cell, progress);
	t.opacity = LV_MIN(255, progress * 255 / 96);
	gui_scene_move(&scene, 1, &t);
	gui_scene_invalidate(&scene, canvas);
}

static void catch_up(void *user, int32_t value, bool done)
{
	(void)user;
	(void)value;
	(void)done;
	place_preview();
}

static void recenter_frame(void *user, int32_t value, bool done);

static void center_tap(unsigned index)
{
	struct honeycomb centered = model.grid;

	/* Move the live grid while navigation stages the view. Pixel position
	 * and hit testing therefore use the same coordinates on interruption. */
	if (dial_launch)
		return;
	/* The slide takes over from what else moved the grid */
	pan = (struct honey_motion){ 0 };
	honey_center(&centered, index);
	honey_cell_at(&centered, index, &origin);
	if (centered.x == model.grid.x && centered.y == model.grid.y)
		return;
	pan_from = (lv_point_t){ model.grid.x, model.grid.y };
	pan_to = (lv_point_t){ centered.x, centered.y };
	zoom_from = zoom_to = model.grid.zoom;
	open_after_pan = false;
	gui_motion_set(&recenter, 0, 0);
	gui_motion_to(&recenter, TR_ONE, 106, recenter_frame, NULL);
}

static void expand_preview(void)
{
	int from = progress;
	int speed = hold_grid(candidate) + LV_MAX(0, -behind.velocity);

	gui_motion_set(&behind, 0, 0);
	opening = false;
	expanding_face = candidate == 0;
	current = prediction;
	prediction = 0;
	candidate = predicted = -1;
	progress = 0;
	gui_motion_set(&expand, from, speed);
	gui_motion_to(&expand, TR_ONE, (TR_ONE - from) * app_duration(true) / TR_ONE, app_frame,
		      NULL);
}

static void return_home(void)
{
	/* Even without snapshot memory the hidden root must stay covered. The slide to the clock
	 * has ended, or ends here. */
	if (!dial_launch) {
		gui_motion_stop(&recenter);
		model.grid.x = model.grid.y = 0;
	}
	opening = false;
	returning_home = true;
	launcher_press();
}

static void advance(void *unused);

/* The rows of a picture drawn in one step: 4 to 9 ms for a watch face, on the watch */
#define STRIP_ROWS 96

/* The picture is there. One that comes late starts as large as the icon all the same, and catches
 * up with the zoom, or opens from there: it never appears large at once */
static void show_preview(void)
{
	int late = honey_preview_progress(model.grid.zoom);

	gui_motion_set(&behind, late, 0);
	place_preview();
	if (opening && !recenter.active)
		expand_preview();
	else if (late)
		gui_motion_to(&behind, 0, late * app_duration(true) / TR_ONE, catch_up, NULL);
}

static void ask_preview(int index)
{
	candidate = index;
	asked = lv_tick_get();
	strips = 0;
}

static void prepare_preview(void *unused)
{
	gui_surface_t image = 0;
	lv_obj_t *host;
	int rc;
	(void)unused;

	if (candidate < 0)
		return;
	if (layer_top() != &menu) {
		cancel_hint();
		return;
	}
	rc = candidate ? nav_continue(prediction) : 1;
	if (rc == 1) {
		host = candidate ? nav_host(prediction) : nav_menu_face_host();
		if (!candidate && (!host || face_sample))
			rc = gui_face_sample_step(&face_sample, &host);
		if (host) {
			strips++;
			if (gui_capture_step(&preview, host, STRIP_ROWS, &image) == 0)
				rc = 0;
		}
	}
	if (!rc && !gui_schedule(prepare_preview, &preview, true))
		return;
	gui_face_sample_release(&face_sample);
	if (image && gui_scene_snapshot(&scene, 1, image)) {
		show_preview();
	} else {
		bool home = opening && !candidate;

		drop_preview();
		if (home)
			return_home();
		else if (opening)
			advance(NULL);
	}
	gui_surface_put(image);
}

/* The preview of the page a turn goes to */
static void preview_target(const struct honey_motion *turn)
{
	int i = honey_target(&model.grid, turn);

	if (i < 0 || i == candidate)
		return;
	predict(i);
	if (i && !prediction)
		return;
	ask_preview(i);
	if (gui_schedule(prepare_preview, &preview, true))
		drop_preview();
}

static void advance(void *unused)
{
	int rc;
	(void)unused;
	if (!opening || !prediction || layer_top() != &menu) {
		cancel_hint();
		return;
	}
	rc = nav_continue(prediction);
	if (!rc && !gui_schedule(advance, &prediction, true))
		return;
	if (rc != 1) {
		cancel_hint();
		return;
	}
	if (recenter.active)
		return;
	current = prediction;
	prediction = 0;
	predicted = -1;
	opening = false;
	(void)hold_grid(selection);
	if (!unseen) {
		animate_app(true);
		return;
	}
	gui_motion_set(&expand, TR_ONE, 0);
	app_frame(NULL, TR_ONE, true);
	if (committed)
		unseen = NULL;
}

/* To tell what a page that was seen late has waited for */
static void tell_late(unsigned index)
{
	if (opening && !scene.planes[1].surface)
		LOG_INF("launcher: slot %u opens without its picture, asked for %u ms ago, "
			"%u strips drawn",
			index, (unsigned)lv_tick_elaps(asked), strips);
}

static void launch(unsigned index, bool dial)
{
	const struct apps_desc *target = launcher_target(&model, index);
	if ((index && !target) || !honey_cell_at(&model.grid, index, &origin))
		return;
	selection = index;
	dial_launch = dial;
	/* Another one after it is seen again */
	if (unseen && (!target || strcmp(target->name, unseen)))
		unseen = NULL;
	if ((int)index == candidate) {
		/* Continue the exact capture started on contact. Its final
		 * callback owns the handoff if the surface is still pending. */
		opening = true;
		center_tap(index);
		tell_late(index);
		if (scene.planes[1].surface && !recenter.active)
			expand_preview();
		return;
	}
	drop_preview();
	if (!index) {
		/* Use the same face image and atomic handoff as a crown launch. */
		opening = true;
		ask_preview(0);
		center_tap(index);
		prepare_preview(NULL);
		tell_late(index);
		return;
	}
	predict(index);
	if (prediction) {
		opening = true;
		asked = lv_tick_get();
		strips = 0;
		center_tap(index);
		tell_late(index);
		advance(NULL);
	}
}

/* Returning the grid to the clock and entering it are separate actions.
 * Direct manipulation takes over at the last painted position. */
static void recenter_frame(void *user, int32_t value, bool done)
{
	(void)user;
	honey_set_zoom(&model.grid, zoom_from + (zoom_to - zoom_from) * value / TR_ONE);
	model.grid.x = pan_from.x + (pan_to.x - pan_from.x) * value / TR_ONE;
	model.grid.y = pan_from.y + (pan_to.y - pan_from.y) * value / TR_ONE;
	lv_obj_invalidate(canvas);
	if (!done || layer_top() != &menu)
		return;
	if (opening) {
		if (candidate < 0)
			advance(NULL);
		else if (scene.planes[1].surface)
			expand_preview();
	} else if (open_after_pan) {
		open_after_pan = false;
		launch(0, false);
	} else if (!restore_grid()) {
		/* The finger can take over partway between detents. The slide
		 * finishes before the scale is restored about its final center. */
		launcher_icons_update(&pan);
		expect_target(false);
	}
}

/* The menu's press on its grid: to the clock from the home place, else back to that place. The
 * press comes before all the grid may be doing. The zoom of a turn that goes on, a finger's drag
 * and what is left of them end here, and the grid goes back to its size on the way. */
static void press_grid(void)
{
	bool home = at_home();

	gui_motion_stop(&gliding);
	pan = (struct honey_motion){ 0 };
	if (home) {
		launch(0, false);
		return;
	}
	pan_from = (lv_point_t){ model.grid.x, model.grid.y };
	pan_to = (lv_point_t){ 0 };
	zoom_from = model.grid.zoom;
	zoom_to = HONEY_NORMAL_ZOOM;
	open_after_pan = false;
	gui_motion_set(&recenter, 0, 0);
	gui_motion_to(&recenter, TR_ONE, 210, recenter_frame, NULL);
}

static void glide_step(uint32_t now)
{
	int x = model.grid.x, y = model.grid.y, zoom = model.grid.zoom;
	if (!honey_tick(&model.grid, &pan, now)) {
		gui_motion_stop(&gliding);
		/* A launch the crown started keeps the grid where it has come to until its preview
		 * is ready */
		if (opening) {
			place_preview();
			lv_obj_invalidate(canvas);
			return;
		}
		cancel_hint();
		if (!restore_grid())
			expect_target(false);
	} else if (x == model.grid.x && y == model.grid.y && zoom == model.grid.zoom) {
		/* No pixel changed while waiting for the next crown contact. */
		return;
	}
	place_preview();
	launcher_icons_update(&pan);
	lv_obj_invalidate(canvas);
}

static void glide(void *user, int32_t now, bool done)
{
	(void)user;
	(void)done;
	glide_step((uint32_t)now);
}

/* Without memory for it the grid goes to its end at once: honey_tick() does so after a gap too
 * long to follow */
static void start_glide(void)
{
	if (!gliding.active && !gui_motion_run(&gliding, glide, NULL))
		glide_step(pan.last + 2000);
}

/* The circular plane owns its entire visible aperture, even where
 * an underlying tile would otherwise receive a tap. */
static int pick(lv_point_t p)
{
	if (progress) {
		const struct gui_transform *t = &scene.planes[1].transform;
		int x = p.x - (t->bounds.x1 + t->bounds.x2 + 1) / 2;
		int y = p.y - (t->bounds.y1 + t->bounds.y2 + 1) / 2;
		if (x * x + y * y <= t->radius * t->radius)
			return candidate;
	}
	return honey_hit(&model.grid, p.x, p.y);
}

static void pointer(lv_event_t *event)
{
	lv_event_code_t code = lv_event_get_code(event);
	lv_indev_t *in = lv_indev_active();
	lv_point_t p;
	uint32_t now = lv_tick_get();

	if (code == LV_EVENT_INDEV_RESET && pan.dragging) {
		cancel_hint();
		reset_haptics();
		honey_release(&model.grid, &pan, now);
		start_glide();
		return;
	}
	if (!in || pending || opening || current || expanding_face ||
	    (reveal.active && !reveal.target))
		return;
	lv_indev_get_point(in, &p);
	if (code == LV_EVENT_PRESSED) {
		int hit = pick(p);

		/* The finger owns the grid now: the turns to come start their feedback over */
		reset_haptics();
		gui_motion_stop(&recenter);
		queued_turn = (struct honey_motion){ 0 };
		gui_motion_finish(&reveal);
		gui_motion_stop(&gliding);
		honey_grab(&model.grid, &pan, now);
		start = last = p;
		touched = hit;
		if (hit != candidate) {
			predict(hit);
			if (prediction) {
				ask_preview(hit);
				if (gui_schedule(prepare_preview, &preview, true))
					drop_preview();
			}
		}
		moved = false;
	} else if (code == LV_EVENT_PRESSING && pan.dragging) {
		if (!moved && LV_ABS(p.x - start.x) + LV_ABS(p.y - start.y) < 8)
			return;
		if (!moved)
			cancel_hint();
		moved = true;
		honey_pan(&model.grid, &pan, p.x - last.x, p.y - last.y, now);
		last = p;
		launcher_icons_update(&pan);
		lv_obj_invalidate(canvas);
	} else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && pan.dragging) {
		/* One that taps may have taken the grid along by a few px */
		bool taps = code == LV_EVENT_RELEASED && gesture_taps();

		if (taps)
			pan.vx = pan.vy = 0;
		honey_release(&model.grid, &pan, now);
		if (!taps) {
			cancel_hint();
			start_glide();
		} else {
			if (touched >= 0)
				launch((unsigned)touched, false);
			if (!opening && !current)
				cancel_hint();
			if (canvas && !opening && !current && !returning_home && !expanding_face &&
			    !recenter.active)
				start_glide();
		}
	}
}

static void destroy(void)
{
	reset_haptics();
	cancel_capture();
	cancel_hint();
	gui_still_next(NULL, false);
	gui_motion_stop(&gliding);
	gui_motion_stop(&recenter);
	gui_motion_stop(&reveal);
	gui_motion_stop(&expand);
	gui_scene_clear(&scene);
	launcher_icons_close();
	lv_display_remove_event_cb_with_user_data(lv_display_get_default(), refr_start, NULL);
	in_motion = false;
	gui_still_quiet(true);
	if (canvas)
		lv_obj_delete(canvas);
	gui_still_quiet(false);
	canvas = NULL;
	pan = (struct honey_motion){ 0 };
	launcher_model_close(&model);
	returning_home = false;
	layer_remove(&menu);
}

/* The grid goes on as the crown has turned it. Past the point where an icon opens it opens, at that
 * very turn: the grid is still on its way there, and the page grows out of the icon from where the
 * grid has it. */
static void resume_turn(void)
{
	int slot = honey_focus(&pan);

	if (pan.progress >= 4)
		preview_target(&pan);
	start_glide();
	if (slot >= 0 && layer_top() == &menu)
		launch(slot, true);
}

/* The captured grid is on the screen at its full size: the grid paints itself from here on. What
 * is shown stays, unless the grid is not that one any more. */
static void grid_settled(void *unused)
{
	(void)unused;
	if (!canvas || !scene.planes[0].surface || reveal.active || reveal.value != TR_ONE)
		return;
	if (grid_artwork == launcher_artwork() && model.grid.x == grid_place.x &&
	    model.grid.y == grid_place.y && model.grid.zoom == grid_zoom) {
		gui_scene_thaw(&scene, 0, paint_grid, NULL);
		gui_scene_tiles(&scene, 0, grid_tiles);
		return;
	}
	live_grid();
	gui_scene_invalidate(&scene, canvas);
}

/* The root is seen behind the grid while that is faint, and not at all from here on. A black
 * blend over the whole screen in between takes the watch 7 ms, too long next to the root. */
#define ROOT_SHOWS (TR_ONE / 16)

static void menu_frame(void *user, int32_t value, bool done)
{
	int p = LV_CLAMP(0, value, TR_ONE);
	bool root = !returning_home && p < ROOT_SHOWS;
	int background = root ? LV_OPA_TRANSP : LV_OPA_COVER;
	struct gui_transform t = { .bounds = { 0, 0, model.grid.width - 1, model.grid.height - 1 },
				   .opacity = p * 255 / TR_ONE };
	(void)user;
	if (done && !progress && !pan.zooming)
		standby_save(&model.grid, grid_artwork, scene.planes[0].surface);
	/* The last frame is the captured grid too: painting it anew takes longer than a scan */
	if (done && p && (!scene.planes[0].surface || gui_after_frame(grid_settled, NULL)))
		live_grid();
	if (scene.planes[0].surface) {
		int dx = model.grid.width * (TR_ONE - p) / (3 * TR_ONE);
		int dy = model.grid.height * (TR_ONE - p) / (3 * TR_ONE);
		t.bounds.x1 += dx;
		t.bounds.x2 -= dx;
		t.bounds.y1 += dy;
		t.bounds.y2 -= dy;
		t.opacity = LV_MIN(255, p * 2);
	}
	gui_scene_move(&scene, 0, &t);
	if (lv_obj_get_style_bg_opa(canvas, LV_PART_MAIN) != background)
		lv_obj_set_style_bg_opa(canvas, background, 0);
	nav_menu_expose(root);
	gui_scene_invalidate(&scene, canvas);
	if (done && p)
		restore_grid();
	if (done && p && queued_turn.running) {
		if (layer_top() == &menu) {
			pan = queued_turn;
			pan.last = pan.moved = lv_tick_get();
			resume_turn();
		}
		queued_turn = (struct honey_motion){ 0 };
	} else if (done && p) {
		/* What a turn has asked for before the closing was taken back shows an old minute
		 * by the time another one comes */
		cancel_hint();
		expect_target(false);
	}
	if (done && !p) {
		if (layer_top() != &menu || (returning_home && nav_menu_home()) ||
		    nav_menu_exit()) {
			returning_home = false;
			gui_motion_to(&reveal, TR_ONE, 170, menu_frame, NULL);
		} else {
			destroy();
			standby_warm();
		}
	}
}

static void start_grid(bool show, gui_surface_t grid)
{
	/* A band on either side of a minute boundary can show two sets of
	 * clock hands, and one on either side of a change of the language
	 * two letters. Fall back to the live grid for that transition. */
	if (grid && grid_artwork != launcher_artwork()) {
		gui_surface_put(grid);
		grid = 0;
	}
	pending = IDLE;
	if (grid) {
		grid_place = (lv_point_t){ model.grid.x, model.grid.y };
		grid_zoom = model.grid.zoom;
		gui_scene_snapshot(&scene, 0, grid);
		gui_surface_put(grid);
	}
	if (show) {
		lv_obj_set_hidden(canvas, false);
		lv_obj_update_layout(canvas);
		remove_shield();
		/* Start with a visible grid instead of transmitting a duplicate
		 * of the old screen before the first animation tick. */
		gui_motion_set(&reveal, TR_ONE / 32, 0);
		menu_frame(NULL, reveal.value, false);
		launcher_icons_update(&pan);
	}
	gui_motion_to(&reveal, show ? TR_ONE : 0, show ? 190 : 170, menu_frame, NULL);
	/* After the first frame of it: the turn may come before the grid is there */
	if (show)
		expect_target(true);
}

/* Submit one strip per turn. The previous view remains interactive
 * while preparing the first grid image. */
static void capture_grid(void *unused)
{
	gui_surface_t grid = 0;
	(void)unused;
	if (!gui_capture_step(&capture, canvas, 84, &grid)) {
		if (!gui_schedule(capture_grid, &capture, true))
			return;
		gui_capture_cancel(&capture);
	}
	start_grid(pending == SHOW_GRID, grid);
}

static void freeze_grid(bool show)
{
	gui_surface_t grid = 0;

	grid_artwork = launcher_artwork();
	/* Captured as at rest, which it is kept as */
	in_motion = false;
	if (!progress && !pan.zooming)
		grid = standby_take(&model.grid);
	if (grid) {
		start_grid(show, grid);
		return;
	}
	/* The grid stays hidden during a cold capture. Keep the previous
	 * page visible, but never let a new press reach its controls. */
	if (show) {
		shield = lv_obj_create(layer_screen());
		if (!shield) {
			start_grid(true, 0);
			return;
		}
		lv_obj_remove_style_all(shield);
		lv_obj_set_scrollable(shield, false);
		lv_obj_set_clickable(shield, true);
		lv_obj_set_size(shield, model.grid.width, model.grid.height);
		lv_obj_update_layout(shield);
	}
	pending = show ? SHOW_GRID : HIDE_GRID;
	if (gui_schedule(capture_grid, &capture, true))
		capture_grid(NULL);
}

static void show(void)
{
	int w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int h = lv_display_get_vertical_resolution(lv_display_get_default());

	reset_haptics();
	standby_cancel();
	if (!launcher_model_open(&model, apps_catalog(), w, h)) {
		/* An idle capture must never prevent the actual menu from opening. */
		standby_clear();
		if (!launcher_model_open(&model, apps_catalog(), w, h))
			return;
	}
	/* The page below stays as it is */
	gui_still_quiet(true);
	canvas = lv_obj_create(layer_screen());
	if (canvas)
		lv_obj_set_hidden(canvas, true);
	gui_still_quiet(false);
	if (!canvas)
		goto fail;
	lv_obj_remove_style_all(canvas);
	lv_obj_set_size(canvas, w, h);
	lv_obj_set_style_bg_color(canvas, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(canvas, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(canvas, false);
	lv_obj_set_press_lock(canvas, true);
	if (!lv_obj_add_event_cb(canvas, draw, LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, NULL) ||
	    !lv_obj_add_event_cb(canvas, pointer, LV_EVENT_ALL, NULL))
		goto fail;
	/* Without memory for it every icon is always painted as at rest */
	lv_display_add_event_cb(lv_display_get_default(), refr_start, LV_EVENT_REFR_START, NULL);
	if (layer_push(&menu) || nav_menu_enter())
		goto fail;
	/* A finger already down on the outgoing page belongs to that
	 * page. Its release must not start a page push above the menu. */
	gesture_cancel_contact();
	live_grid();
	launcher_icons_open(canvas, &model);
	gui_motion_set(&reveal, TR_ONE, 0);
	gui_scene_move(&scene, 0,
		       &(struct gui_transform){
			       .bounds = { 0, 0, w - 1, h - 1 },
			       .opacity = LV_OPA_COVER,
		       });
	freeze_grid(true);
	return;
fail:
	destroy();
}

struct launcher_view launcher_viewport(void)
{
	return (struct launcher_view){ model.grid.x, model.grid.y, model.grid.zoom, progress,
				       reveal.active ? reveal.value : -1 };
}

/* The menu's ops, for the layers that route a crown press to it. Both are the menu's press:
 * what that does follows the menu's own state, not the layer that asked. */
static bool menu_open(void)
{
	crown_press();
	return canvas != NULL;
}

static bool menu_back(void)
{
	crown_press();
	return true;
}

/* Whatever the menu waits for or moves, one after the other: where one ends another may begin, as
 * the grid goes back to its size after a launch that was given up. False if it is at rest */
static bool settle_once(void)
{
	int show = pending == SHOW_GRID, open = pending == SHOW_APP;

	if (pending == SHOW_GRID || pending == HIDE_GRID) {
		cancel_capture();
		start_grid(show, 0);
		gui_motion_finish(&reveal);
	} else if (pending) {
		cancel_capture();
		gui_motion_set(&expand, open ? TR_ONE : 0, 0);
		lv_obj_set_hidden(canvas, false);
		app_frame(NULL, expand.value, true);
	} else if (reveal.active) {
		gui_motion_finish(&reveal);
	} else if (expand.active) {
		gui_motion_finish(&expand);
	} else if (recenter.active) {
		gui_motion_finish(&recenter);
	} else if (opening && !candidate) {
		drop_preview();
		return_home();
	} else if (opening || candidate >= 0 || prediction) {
		cancel_hint();
	} else if (gliding.active) {
		glide_step(pan.last + 2000);
	} else {
		return false;
	}
	return true;
}

void launcher_settle(void)
{
	/* A handful of ends in a row at most. One that the application manager does not let end
	 * would go on without this */
	for (int i = 0; canvas && i < 8 && settle_once(); i++) {
	}
}

/* The application's place in the grid, 0 for none: that is the clock's */
static unsigned slot_of(const char *name)
{
	for (unsigned i = 1; i < model.grid.count; i++) {
		const struct apps_desc *app = launcher_target(&model, i);

		if (app && !strcmp(app->name, name))
			return i;
	}
	return 0;
}

static int menu_launch(const char *name);

/* The launch comes to nothing: all is as it was before it */
static int undo_launch(void)
{
	const char *app = found.app;

	unseen = NULL;
	cancel_hint();
	launcher_settle();
	if (!canvas)
		return -1;
	if (!found.open) {
		if (!nav_menu_exit()) {
			destroy();
			standby_warm();
		}
		return -1;
	}
	model.grid.x = found.place.x;
	model.grid.y = found.place.y;
	lv_obj_invalidate(canvas);
	expect_target(false);
	if (app)
		(void)menu_launch(app);
	return -1;
}

static int menu_launch(const char *name)
{
	const struct apps_desc *app;
	unsigned slot;

	if (!name)
		return unseen ? undo_launch() : 0;
	/* Asked before: it is on its way, or has come to nothing. Launched is below */
	if (unseen && !strcmp(unseen, name))
		return canvas && opening ? 0 : undo_launch();
	unseen = NULL;
	launcher_settle();
	app = committed ? launcher_target(&model, selection) : NULL;
	if (app && !strcmp(app->name, name))
		return 1;
	found.open = canvas != NULL;
	found.place = (lv_point_t){ model.grid.x, model.grid.y };
	found.app = app ? app->name : NULL;
	if (committed) {
		gui_motion_set(&expand, 0, 0);
		lv_obj_set_hidden(canvas, false);
		app_frame(NULL, 0, true);
	}
	if (!canvas) {
		show();
		launcher_settle();
	}
	slot = canvas && !current && layer_top() == &menu ? slot_of(name) : 0;
	if (!slot)
		return undo_launch();
	launcher_settle();
	honey_center(&model.grid, slot);
	unseen = launcher_target(&model, slot)->name;
	launch(slot, false);
	return menu_launch(name);
}

static const struct nav_menu_ops s_menu_ops = { menu_open, menu_back, menu_launch };

void launcher_prepare(void)
{
	nav_menu_register(&s_menu_ops);
	standby_prepare();
}

void launcher_reclaim(void)
{
	standby_cancel();
	standby_clear();
	gui_still_next(NULL, false);
}

/* Only while the menu is on top: no other layer passes a turn down to it. */
static void launcher_rotate(int steps, int phases)
{
	int moved;

	/* The dial scrubs the launch it started itself. One that a tap or a
	 * press started is not its own: a turn does nothing to that. A turn
	 * that can neither scrub nor announce anything says nothing */
	if (!dial_launch && (opening || current || expanding_face))
		return;
	/* The launch the dial started is the open stop: a turn on into it
	 * announces that once, and a turn back is a detent that scrubs it */
	if (expanding_face) {
		if ((steps < 0 && expand.target) || (steps > 0 && !expand.target)) {
			animate_app(!expand.target);
			reset_haptics();
			play_haptic("detent");
		} else if (phases > 0 && expand.target) {
			edge_haptic(phases, 1);
		}
		return;
	}
	if (returning_home) {
		if (steps < 0) {
			launcher_press();
			reset_haptics();
			play_haptic("detent");
		} else if (dial_launch && phases > 0) {
			edge_haptic(phases, 1);
		}
		return;
	}
	/* Preserve reversals at the launch threshold. Advance the input
	 * clock but freeze integration until the grid capture is released. */
	if (!current && !pan.dragging && phases &&
	    (pending == SHOW_GRID || (reveal.active && reveal.target))) {
		uint32_t now = lv_tick_get();

		queued_turn.last = now;
		moved = honey_rotate(&model.grid, &queued_turn, phases, model.grid.width / 2,
				     model.grid.height / 2, now);
		/* The picture is asked for now: the grid may be there no sooner than the launch */
		if (queued_turn.progress >= 4)
			preview_target(&queued_turn);
		zoom_haptic(moved, phases);
		return;
	}
	if (pending) {
		if ((pending == SHOW_APP && steps < 0) || (pending == HIDE_APP && steps > 0)) {
			launcher_press();
			reset_haptics();
			play_haptic("detent");
		} else if (pending == SHOW_APP && phases > 0) {
			edge_haptic(phases, 1);
		}
		return;
	}
	if (opening) {
		if (steps < 0) {
			cancel_hint();
			reset_haptics();
			play_haptic("detent");
		} else if (dial_launch && phases > 0) {
			edge_haptic(phases, 1);
		}
		return;
	}
	if (current && steps > 0 && !expand.target && expand.active) {
		animate_app(true);
		reset_haptics();
		play_haptic("detent");
		return;
	}
	if (current && steps < 0 && expand.target) {
		animate_app(false);
		reset_haptics();
		play_haptic("detent");
		return;
	}
	if (current) {
		if (expand.active && expand.target && phases > 0)
			edge_haptic(phases, 1);
		return;
	}
	if (!phases || pan.dragging || reveal.active)
		return;
	gui_motion_stop(&recenter);
	moved = honey_rotate(&model.grid, &pan, phases, model.grid.width / 2, model.grid.height / 2,
			     lv_tick_get());
	resume_turn();
	zoom_haptic(moved, phases);
}

/* A press of the crown, from the menu's own layer or from one that routes it here. A turn that was
 * going on ends with it, and what that has added up to is no part of the next one's first detent */
static void crown_press(void)
{
	reset_haptics();
	launcher_press();
}

/* The menu's press: a crown press, a turn that takes a launch back, or the menu's own return home,
 * which is still the turn's that launched it. What it does follows the menu's state. */
static void launcher_press(void)
{
	if (recenter.active) {
		if (opening) {
			/* Before arrival, unwind only the slide. Once centered,
			 * a reversal closes just the aperture at that same tile. */
			cancel_hint();
			gui_motion_to(&recenter, 0, 110, recenter_frame, NULL);
		} else if (recenter.target && !pan_to.x && !pan_to.y) {
			open_after_pan = true;
		}
		return;
	}
	if (expanding_face) {
		animate_app(!expand.target);
		return;
	}
	if (pending) {
		bool abort_show = pending == SHOW_GRID;
		cancel_capture();
		returning_home = false;
		if (abort_show) {
			cancel_hint();
			/* Reclamation can outlive a quick second press. If the
			 * old app cannot resume, reveal the live, touchable grid.
			 * Reversing a hidden capture would leave both views hidden. */
			if (layer_top() == &menu && !nav_menu_exit())
				destroy();
			else
				start_grid(true, 0);
		} else if (current && !committed)
			app_frame(NULL, 0, true);
		else if (!current)
			start_glide();
		return;
	}
	if (opening) {
		cancel_hint();
		return;
	}
	/* The clock that already grows out of its place goes on from there */
	if (!canvas || candidate || !at_home() || !nav_menu_has_face())
		cancel_hint();
	if (current) {
		animate_app(expand.target == 0);
	} else if (canvas) {
		int target = reveal.target ? 0 : TR_ONE;
		queued_turn = (struct honey_motion){ 0 };
		if (target)
			returning_home = false;
		gui_motion_stop(&gliding);
		if (!reveal.active) {
			if (!returning_home && nav_menu_has_face()) {
				press_grid();
				return;
			}
			freeze_grid(false);
			return;
		}
		gui_motion_to(&reveal, target, LV_ABS(target - reveal.value) * 170 / TR_ONE,
			      menu_frame, NULL);
	} else {
		show();
	}
}
