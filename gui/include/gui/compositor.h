/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * GUI-thread surface lifetimes and composition.
 */
/**
 * @file
 * @brief GUI-thread captures, scene planes and damage tracking.
 */
#ifndef GUI_COMPOSITOR_H
#define GUI_COMPOSITOR_H

#include "lvgl.h"

/** GUI-thread handles. A capture is immutable until the last owner drops it.
 * A scene holds its own references. Zero-initialize a scene before use. */
typedef uint32_t gui_surface_t;
/**
 * @brief Capture the whole object in one pass.
 * @param obj Stable object to redraw.
 * @param format RGB565 or ARGB8888.
 * @return Owned immutable surface or zero on failure.
 */
gui_surface_t gui_capture(lv_obj_t *obj, lv_color_format_t format);
/** Keep a stable, untransformed host until the last band or cancellation.
 * Only completion transfers a surface to the caller. */
struct gui_capture_job {
	lv_obj_t *source;
	gui_surface_t pending;
	unsigned row, width, height;
	bool reduced;
};
/**
 * @brief Render a band of a stable host into an RGB565 capture.
 *
 * A page with a still (gui/still.h) gives that instead of being drawn again: at once if it shows
 * the page as it is now, else once what has changed since is drawn into it.
 * @param job Zero-initialized job reused until done.
 * @param obj Source kept unchanged between steps.
 * @param rows Maximum rows to render this turn.
 * @param out Receives an owned handle on completion, zero otherwise.
 * @return One on completion, zero while pending or -1 after cleanup on failure.
 */
int gui_capture_step(struct gui_capture_job *job, lv_obj_t *obj, unsigned rows, gui_surface_t *out);
/**
 * @brief Drop any partial capture and reset the job.
 * @param job Job owned by the caller.
 */
void gui_capture_cancel(struct gui_capture_job *job);
/**
 * @brief Have a picture follow a change of a part of its object: draw that part again.
 *
 * The one exception to a capture being immutable. For the only owner of the picture, between two
 * frames.
 * @param id Picture of the whole object, RGB565.
 * @param obj The object, opaque and of the picture's size.
 * @param area What of it has changed, in the display's coordinates.
 * @return False, with nothing drawn, if the picture is not one of those or has another owner, or
 *         the area lies outside the object.
 */
bool gui_capture_refresh(gui_surface_t id, lv_obj_t *obj, const lv_area_t *area);
/**
 * @brief Tell how much of an object is about to be drawn, for the screen or a picture: for what is
 *        made only as far down as it is drawn.
 * @param e The object's LV_EVENT_DRAW_MAIN_BEGIN.
 * @return How many of its rows from its top on, 0 or less for none.
 */
int32_t gui_rows_drawn(lv_event_t *e);
/**
 * @brief Keep an extra reference until replaced or evicted under pressure.
 * @param id Live surface retained by the caller.
 * @return True if the extra reference was acquired.
 */
bool gui_surface_offer(gui_surface_t id);
/**
 * @brief Transfer the matching disposable reference to the caller.
 * @param id Previously offered surface.
 * @return Owned handle or zero if the offer expired.
 */
gui_surface_t gui_surface_take(gui_surface_t id);
/**
 * @brief Acquire an extra reference.
 * @param id Surface handle.
 * @return False for an expired handle or a saturated reference count.
 */
bool gui_surface_hold(gui_surface_t id);
/**
 * @brief Release one reference and free the pixels when no references remain.
 * @param id Owned handle or zero.
 */
void gui_surface_put(gui_surface_t id);
/**
 * @brief Borrow the drawing buffer while holding a reference.
 * @param id Surface handle.
 * @return Immutable pixels or NULL for an expired handle.
 */
const lv_draw_buf_t *gui_surface_image(gui_surface_t id);
/**
 * @brief Count storage held by all live surface buffers.
 * @return Pixel storage in bytes.
 */
size_t gui_surface_bytes(void);

/** Destination, clip and opacity. Rotation uses tenths of a degree. */
struct gui_transform {
	lv_area_t bounds;
	int16_t radius;
	int16_t angle;
	lv_opa_t opacity;
	/* Clip with a disc at the image center, independent of its aspect. */
	bool circular;
};
/** Paint inside the layer clip with the supplied transform and borrowed state. */
typedef void (*gui_paint_fn)(lv_layer_t *, const struct gui_transform *, void *);
/** A picture and where it goes. */
struct gui_tile {
	/** Pixels kept alive through draw completion. */
	const lv_draw_buf_t *src;
	struct gui_transform to;
};
/**
 * @brief List what a live painter would paint, when that is nothing but pictures.
 *
 * Drawing the same pictures gives the same pixels as the painter. Each must be RGB565 and not
 * turned.
 * @param out Receives the pictures from back to front.
 * @param max Room in @p out.
 * @param clip What of the plane is to be painted. Pictures outside it may be left out.
 * @param view The plane's transform, as for the painter.
 * @param user The painter's state.
 * @return How many there are, or -1 if there are more or the painter draws anything else.
 */
typedef int (*gui_tiles_fn)(struct gui_tile *out, unsigned max, const lv_area_t *clip,
			    const struct gui_transform *view, void *user);
/** One retained snapshot or a borrowed painter and its state. */
struct gui_plane {
	struct gui_transform transform;
	gui_surface_t surface;
	gui_paint_fn paint;
	gui_tiles_fn tiles;
	void *user;
};

/** Maximum number of planes in one scene. */
#define GUI_SCENE_PLANES 6
/** Maximum number of pictures gui_scene_compose() draws in one pass. */
#define GUI_SCENE_TILES 72
/** Zero-initialized planes and their combined damage. The last plane is on top. */
struct gui_scene {
	struct gui_plane planes[GUI_SCENE_PLANES];
	lv_area_t dirty;
	bool damaged;
};

/**
 * @brief Attach an extra image reference to a plane, replacing its old content.
 * @param s Destination scene.
 * @param i Plane index.
 * @param image Live surface retained by the caller.
 * @return False if the index is out of range or the surface cannot be retained.
 */
bool gui_scene_snapshot(struct gui_scene *s, unsigned i, gui_surface_t image);
/**
 * @brief Replace the contents of a plane with a live painter.
 * @param s Destination scene.
 * @param i Plane index.
 * @param paint Callback honoring the supplied transform and clip.
 * @param user Borrowed state valid until the plane is removed or replaced.
 * @return False for an invalid index or missing callback.
 */
bool gui_scene_live(struct gui_scene *s, unsigned i, gui_paint_fn paint, void *user);
/**
 * @brief Have a plane paint itself again from now on, where a picture of just that is shown.
 *
 * As gui_scene_live(), but nothing is drawn for it: what is on the screen stays until it changes.
 * @param s Destination scene.
 * @param i Plane index. Its surface is released, its transform stays.
 * @param paint Callback that paints what the surface shows at that transform.
 * @param user Borrowed state valid until the plane is removed or replaced.
 * @return False for an invalid index or missing callback.
 */
bool gui_scene_thaw(struct gui_scene *s, unsigned i, gui_paint_fn paint, void *user);
/**
 * @brief Let gui_scene_compose() draw a live plane from pictures while that is all it paints.
 * @param s Scene.
 * @param i Index of a plane with a live painter. A new content of the plane ends this.
 * @param tiles Lists the pictures, called with the painter's state.
 * @return False for an invalid index or a plane without a painter.
 */
bool gui_scene_tiles(struct gui_scene *s, unsigned i, gui_tiles_fn tiles);
/**
 * @brief Apply a transform and mark the previous and next extents dirty.
 * @param s Destination scene.
 * @param i Plane index.
 * @param to New transform, copied on success.
 * @return True for a valid plane and supported transform.
 */
bool gui_scene_move(struct gui_scene *s, unsigned i, const struct gui_transform *to);
/**
 * @brief Release a plane and mark its former bounds dirty.
 * @param s Owning scene.
 * @param i Plane index to reset.
 */
void gui_scene_remove(struct gui_scene *s, unsigned i);
/**
 * @brief Release all planes while preserving damage for the next repaint.
 * @param s Scene to empty.
 */
void gui_scene_clear(struct gui_scene *s);
/**
 * @brief Check whether an opaque, unrotated transform covers an entire region.
 * @param t Transform of the covering plane.
 * @param area Inclusive bounds to check.
 * @return True if all pixels may be skipped when painting lower planes.
 */
bool gui_transform_covers(const struct gui_transform *t, const lv_area_t *area);
/**
 * @brief Expand pending damage by an explicit rectangle.
 * @param s Scene to update.
 * @param area Inclusive screen coordinates.
 */
void gui_scene_damage(struct gui_scene *s, const lv_area_t *area);
/**
 * @brief Submit pending damage and clear it when submitted.
 * @param s Scene with accumulated damage.
 * @param host Object to invalidate.
 * @return True if a repaint was requested.
 */
bool gui_scene_invalidate(struct gui_scene *s, lv_obj_t *host);
/**
 * @brief Restrict a paint operation to the layer's current damage region.
 * @param layer Target supplied to the paint callback.
 * @param area Inclusive object bounds, replaced by the visible intersection.
 * @return True if any pixels remain. Ignore the output otherwise.
 */
bool gui_paint_clip(const lv_layer_t *layer, lv_area_t *area);
/**
 * @brief Paint nothing outside an area from here on, as a shape that another one cuts off.
 *
 * @param layer Target supplied to the paint callback.
 * @param area Inclusive bounds.
 * @param was Set to the region before, for gui_paint_widen().
 * @return False if nothing of the area is to be painted; the region is as before then.
 */
bool gui_paint_narrow(lv_layer_t *layer, const lv_area_t *area, lv_area_t *was);
/**
 * @brief Paint in the region from before gui_paint_narrow() again.
 *
 * @param layer The target.
 * @param was What that call has set.
 */
void gui_paint_widen(lv_layer_t *layer, const lv_area_t *was);
/**
 * @brief Fill what is behind the scene, except below a picture that hides it.
 *
 * Drawn before gui_scene_draw(), as its host's background would be. On the watch a fill of the
 * whole screen takes 3 ms of a frame, which a picture over all of it has no use for.
 * @param s Scene whose planes remain live during drawing.
 * @param layer Target of the current draw callback.
 * @param color The color.
 */
void gui_scene_backdrop(const struct gui_scene *s, lv_layer_t *layer, lv_color_t color);
/**
 * @brief Paint the scene from back to front, honoring the layer clip.
 * @param s Scene whose planes remain live during drawing.
 * @param layer Target of the current draw callback.
 */
void gui_scene_draw(const struct gui_scene *s, lv_layer_t *layer);
/**
 * @brief Draw the scene on a plain ground, in one pass if it consists of pictures only.
 *
 * The result is that of gui_scene_backdrop() and gui_scene_draw(), but for the rounding of a faded
 * picture at its own size, which those leave to LVGL. One pass writes each pixel of the layer once
 * instead of once for the ground and again for each picture over it.
 * @param s Scene whose planes remain live during drawing.
 * @param layer Target of the current draw callback.
 * @param ground The color behind the scene.
 */
void gui_scene_compose(const struct gui_scene *s, lv_layer_t *layer, lv_color_t ground);

/**
 * @brief Write the pixels of a picture that is worked out: every one of an area.
 *
 * @param user   The one gui_rows_draw() was given.
 * @param to     The first pixel, RGB565.
 * @param stride Pixels from one row to the next.
 * @param area   Which pixels they are, in the layer's coordinates. A picture is asked for in as
 *               many parts, from top to bottom, as suits the memory.
 */
typedef void (*gui_rows_fn)(void *user, uint16_t *to, unsigned stride, const lv_area_t *area);
/**
 * @brief Draw a picture that is worked out, in one pass, as gui_scene_compose() does a scene.
 *
 * It hides what is below it. LVGL draws it in its place among the other things of the layer, so
 * @p user has to stay as it is until the frame has been drawn.
 * @param layer Target of the current draw callback.
 * @param area  Where it is; what is outside the layer's clip is not asked for.
 * @param paint Writes the pixels.
 * @param user  For @p paint.
 * @return False if the layer takes none, being faded or of another color format, or if as many as
 *         there is room for are waiting to be drawn: the caller draws it in some other way.
 */
bool gui_rows_draw(lv_layer_t *layer, const lv_area_t *area, gui_rows_fn paint, void *user);

/**
 * Memory faster than a frame buffer, in which gui_scene_compose() and gui_rows_draw() draw one
 * band of rows while the one before is copied to the layer. All are called on the GUI thread.
 */
struct gui_bands {
	/** Take the memory, word aligned, for what is drawn now; its size in bytes. NULL if it
	 * cannot be copied from there to that buffer. It is free again once the last copy has been
	 * waited for. */
	void *(*open)(const lv_draw_buf_t *to, size_t *size);
	/** Start to copy a rectangle of RGB565 pixels, strides in pixels. One copy at a time.
	 * @return Zero, or a negative errno if it has not been started. */
	int (*copy)(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		    unsigned width, unsigned height);
	/** Wait for the copy started last.
	 * @return Zero, or a negative errno if any of it may be missing. */
	int (*wait)(void);
	/** Start to copy as copy() does, darkened: so many 32nds of the light of each pixel, 1 to
	 * 31, but for a last bit. For a band with one picture that fades to or from black alone in
	 * it. NULL: the CPU darkens it. */
	int (*dim)(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		   unsigned width, unsigned height, unsigned light);
};
/**
 * @brief Have scenes and pictures that are worked out drawn in bands from now on.
 * @param with What to use, kept by the caller for good; NULL to draw into the layer directly.
 */
void gui_scene_bands(const struct gui_bands *with);
/**
 * @brief Draw transformed pixels into the current layer.
 * @param layer Destination of the current draw callback.
 * @param src Source pixels kept alive through draw completion.
 * @param to Destination transform.
 */
void gui_snapshot_draw(lv_layer_t *layer, const lv_draw_buf_t *src, const struct gui_transform *to);
#endif
