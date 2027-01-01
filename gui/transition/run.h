/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * An independent transition with exclusive use of its two objects.
 */
#ifndef GUI_TRANSITION_RUN_H
#define GUI_TRANSITION_RUN_H

#include "gui/transition.h"
#include "gui/compositor.h"
#include "gui/motion.h"

enum {
	IN,
	OUT,
};

enum tr_kind {
	TR_KIND_SLIDE,
	/* obj[OUT] fades out over obj[IN]; side, sliding and to are not used */
	TR_KIND_FADE,
	/*
	 * obj[OUT] goes from `from` to `to_area`, its corners rounded from radius[0] to radius[1],
	 * in buf, or by clip while either is not 0; obj[IN], side, sliding and to are not used
	 */
	TR_KIND_ZOOM,
	/*
	 * A slide that is over for its caller and has its pictures go the rest of the way
	 * (tr_settle()): obj[OUT] is the page shown, `off` px from its place, obj[IN] the other,
	 * a width away on `side`. Neither is the transition's any more: they are only looked at
	 */
	TR_KIND_REST,
	/*
	 * obj[IN], the sheet, is above obj[OUT], y below its place; both are screens, and one of
	 * them is loaded, with the view in front of it. radius[0] is the sheet's, w the way it has,
	 * to whether it went on as asked; side, img, rest and the zoom's are not used
	 */
	TR_KIND_SHEET,
};

struct tr_run {
	struct gui_motion motion;
	uint32_t serial;
	enum tr_kind kind;
	lv_obj_t *obj[2];
	lv_obj_t *img[2];
	gui_surface_t snap[2];
	/* A slide's, drawing both images in one pass; NULL where they draw themselves */
	lv_obj_t *view;
	/* The hosts' own translation, while a slide moves them for want of pictures */
	int32_t offset[2];
	/* +1: the incoming page comes from the right, -1 from the left */
	int32_t side;
	/* The pages' width, and their place in their parent */
	int32_t w;
	lv_point_t at;
	/*
	 * How far the pages still are to the right of where the progress has them, in px, on the
	 * way to 0: what was left of a slide that a press settled
	 */
	int32_t off;
	struct gui_motion rest;
	/*
	 * The picture of a third page, a width from the outgoing one on the other side, while `off`
	 * has it in sight: where the outgoing one is still coming from
	 */
	lv_obj_t *third;
	gui_surface_t third_snap;
	int32_t p;
	/* Once let go, or started without a finger: sliding by itself to `to` */
	bool sliding;
	int32_t to;
	lv_area_t from;
	lv_area_t to_area;
	int32_t radius[2];
	/* A sheet's: whether it is to come up, how far its top is below its place, and was as a
	 * finger took it, its speed, and the time that is for (sheet.c) */
	bool up;
	int32_t y, grabbed, v;
	/* And how many rows of its picture are drawn, from the top, and when it was some ahead */
	int32_t rows;
	uint32_t ahead_ms;
	uint32_t at_ms;
	/* Its view draws nothing, as the screen it is on is drawn into that one's picture */
	bool apart;
	lv_obj_t *clip;
	/* The zoom's own buffer, which obj[OUT] shows while it zooms, and the image it scales */
	lv_draw_buf_t *buf;
	const void *src;
	/* buf not yet scaled to where the zoom has got to */
	bool stale;
	bool active;
	void (*done)(void *user, bool completed);
	void *user;
};

struct tr_run *tr_claim(lv_obj_t *in, lv_obj_t *out);

/* One that is under way is another from here on, with a number of its own */
void tr_renumber(struct tr_run *r);

/* A view of pictures in front of a page, there on it: its draw callback, for r, draws all of it */
lv_obj_t *tr_view(lv_obj_t *parent, const lv_area_t *there, lv_event_cb_t draw, struct tr_run *r);

/* The transitions there are, those at rest among them: the first for NULL, NULL after the last */
struct tr_run *tr_next(struct tr_run *r);

/* A fade, or a zoom, brought to its end at once, by tr_finish(r) (fade.c, zoom.c) */
void tr_fade_finish(struct tr_run *r);
void tr_zoom_finish(struct tr_run *r);

/* What transition.h has for any transition, for a sheet (sheet.c); a drag is still a finger's */
void tr_sheet_drag(struct tr_run *r, int32_t p);
void tr_sheet_fling(struct tr_run *r, bool complete, int32_t velocity);
void tr_sheet_finish(struct tr_run *r);
void tr_sheet_settle(struct tr_run *r);

#endif /* GUI_TRANSITION_RUN_H */
