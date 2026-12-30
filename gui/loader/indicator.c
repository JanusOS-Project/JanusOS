// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The scroll indicator (loader/indicator.h): a track of one length for the whole system, beside the
 * crown, and a thumb on it as long to the track as what shows of the content is to all of it.
 *
 * It is drawn by the object itself, over its children, as LVGL draws a scroll bar. LVGL's own is
 * off: its track is as long as the object, and it shows for good or only under a finger. It shows
 * as the object is first drawn, and from each LV_EVENT_SCROLL on, which every scroll sends: a
 * finger's, the crown's (scroller.c) or any other. An animation fades it out, and nothing runs
 * while it does not show.
 */
#include "loader/indicator.h"
#include "loader/scroller.h"
#include "loader/source/ui.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"

/*
 * The look, for the whole system, in this one place. None of it has been judged on the watch yet:
 * the panel in its glass, and an eye at arm's length, decide on the lengths and on both opacities,
 * the track's 12 percent above all, which is faint on a screenshot.
 *
 * The track, in px: its length, its thickness and its distance from the edge of the screen it runs
 * along, the right one or, for content that runs across, the bottom one
 */
#define TRACK	  76
#define THICKNESS 6
#define EDGE	  10
#define RADIUS	  3
/* Where its middle is down the screen: at the crown, clear of the clock in a title bar. Across it
 * is in the middle of the screen */
#define MIDDLE(height) ((height) / 3)
/* The thumb's shortest length, for however long a content, and pressed against an end */
#define SHORTEST 12
#define PRESSED	 6
/* White, both */
#define THUMB_OPA LV_OPA_60
#define TRACK_OPA (LV_OPA_COVER * 12 / 100)
/* How long it shows whole, in ms, once the object is first drawn and once the content last
 * moved; then how long it takes to fade out */
#define OPEN_MS	 1200
#define MOVED_MS 900
#define FADE_MS	 250

struct indicator {
	lv_obj_t *obj;
	const void *page;
	/* Along the bottom, for a row's content */
	bool across;
	/* scrollbar="off", after all */
	bool off;
	/* When it begins to fade, on LVGL's clock */
	uint32_t fades;
	/* As indicator_look() has them */
	struct indicator_view shown;
};

/* The one that shows; every other is hidden, as they share a place */
static struct indicator *s_shown;
/* The screen is off (dc_system_screen): no indicator shows, whatever moves */
static bool s_dark;

static void event(lv_event_t *e);
static void step(void *var, int32_t unused);

static struct indicator *indicator_of(lv_obj_t *obj)
{
	uint32_t n = lv_obj_get_event_count(obj);

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == event)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

/* The track within from and to, which it gives back: its middle where it is asked for, as near as
 * they allow */
static void lay(int32_t *from, int32_t *to, int32_t middle)
{
	int32_t length = LV_MIN(TRACK, *to - *from + 1);
	int32_t start = LV_CLAMP(*from, middle - length / 2, *to - length + 1);

	*from = start;
	*to = start + length - 1;
}

/* Where the track is: the one place on the screen, moved into an object that does not reach there.
 * One shorter than the track has a track as long as itself */
static lv_area_t track_of(const struct indicator *i)
{
	lv_area_t track, screen;

	lv_obj_get_coords(i->obj, &track);
	lv_obj_get_coords(lv_obj_get_screen(i->obj), &screen);
	track.x1 = LV_MAX(track.x1, screen.x1);
	track.y1 = LV_MAX(track.y1, screen.y1);
	track.x2 = LV_MIN(track.x2, screen.x2);
	track.y2 = LV_MIN(track.y2, screen.y2);
	if (i->across) {
		track.y2 -= EDGE;
		track.y1 = track.y2 - THICKNESS + 1;
		lay(&track.x1, &track.x2, (screen.x1 + screen.x2 + 1) / 2);
	} else {
		track.x2 -= EDGE;
		track.x1 = track.x2 - THICKNESS + 1;
		lay(&track.y1, &track.y2, screen.y1 + MIDDLE(lv_area_get_height(&screen)));
	}
	return track;
}

/* Where the track and the thumb are now. Past an end the thumb stays at it and gets shorter, down
 * to PRESSED where the content can go no farther. False for content that fits. */
static bool lay_out(struct indicator *i, struct indicator_view *view)
{
	int32_t most, size, at, over, track, thumb, from;

	view->track = view->thumb = track_of(i);
	most = scroller_limit(i->obj, i->across);
	if (i->off || most <= 0 || !lv_obj_is_scrollable(i->obj))
		return false;
	size = i->across ? lv_obj_get_width(i->obj) : lv_obj_get_height(i->obj);
	at = scroller_position(i->obj, i->across);
	track = i->across ? lv_area_get_width(&view->track) : lv_area_get_height(&view->track);
	thumb = (int32_t)((int64_t)track * size / (size + most));
	thumb = LV_MIN(LV_MAX(thumb, SHORTEST), track);
	from = (int32_t)((int64_t)(track - thumb) * LV_CLAMP(0, at, most) / most);
	over = at < 0 ? -at : LV_MAX(at - most, 0);
	if (over && thumb > PRESSED) {
		int32_t less =
			(thumb - PRESSED) * LV_MIN(over * SCROLLER_STRETCH, size) / LV_MAX(size, 1);

		thumb -= less;
		from += at > most ? less : 0;
	}
	if (i->across) {
		view->thumb.x1 += from;
		view->thumb.x2 = view->thumb.x1 + thumb - 1;
	} else {
		view->thumb.y1 += from;
		view->thumb.y2 = view->thumb.y1 + thumb - 1;
	}
	return true;
}

/* The animation goes, at its end or cut short: the indicator with it */
static void gone(lv_anim_t *a)
{
	struct indicator *i = a->var;

	if (s_shown == i)
		s_shown = NULL;
	i->shown.level = LV_OPA_TRANSP;
	lv_obj_invalidate_area(i->obj, &i->shown.track);
}

/* A step of the animation: whole until it fades. Content that fits now has nothing to show, and no
 * reason to go on. What is told to be drawn again is the track, and only if something of it changes
 * that no scroll has had drawn: its level, or its thumb with the length of the content. */
static void step(void *var, int32_t unused)
{
	struct indicator *i = var;
	struct indicator_view was = i->shown;
	int32_t faded = (int32_t)(lv_tick_get() - i->fades);

	(void)unused;
	if (!lay_out(i, &i->shown) || faded >= FADE_MS) {
		lv_anim_delete(i, step);
		return;
	}
	i->shown.level = faded <= 0 ? LV_OPA_COVER : (FADE_MS - faded) * LV_OPA_COVER / FADE_MS;
	if (was.level != i->shown.level || was.thumb.x1 != i->shown.thumb.x1 ||
	    was.thumb.x2 != i->shown.thumb.x2 || was.thumb.y1 != i->shown.thumb.y1 ||
	    was.thumb.y2 != i->shown.thumb.y2)
		lv_obj_invalidate_area(i->obj, &i->shown.track);
}

/* Show it whole for so long, in place of any other, and then fade it. Only with content past the
 * object, and the screen on. False if it does not show. */
static bool start(struct indicator *i, uint32_t hold)
{
	lv_anim_t a;

	if (s_shown && s_shown != i)
		lv_anim_delete(s_shown, step);
	if (s_dark || !lay_out(i, &i->shown))
		return false;
	i->fades = lv_tick_get() + hold;
	if (s_shown == i)
		return true;
	lv_anim_init(&a);
	lv_anim_set_var(&a, i);
	lv_anim_set_exec_cb(&a, step);
	lv_anim_set_values(&a, 0, 1000);
	lv_anim_set_duration(&a, 1000);
	lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
	lv_anim_set_early_apply(&a, false);
	lv_anim_set_deleted_cb(&a, gone);
	if (!lv_anim_start(&a))
		return false;
	s_shown = i;
	return true;
}

/* The object drawn for the first time: it opens. LVGL draws, so nothing changes yet: the indicator
 * shows from the animation's first step, after this frame. Of the objects a page opens with the
 * first one shows, the outermost, which LVGL draws before what is in it; or one that has moved. */
static void opened(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	struct indicator *i = indicator_of(obj);

	lv_obj_remove_event_cb(obj, opened);
	if (s_shown && (s_shown == i || s_shown->page == i->page))
		return;
	(void)start(i, OPEN_MS);
}

/* The track and the thumb over it, as opaque as they show now and as the object is with its
 * parents */
static void draw(struct indicator *i, lv_layer_t *layer)
{
	int32_t level = i->shown.level * lv_obj_get_style_opa_recursive(i->obj, LV_PART_MAIN);
	struct indicator_view now;
	lv_draw_rect_dsc_t d;

	if (!i->shown.level || !lay_out(i, &now))
		return;
	lv_draw_rect_dsc_init(&d);
	d.bg_color = lv_color_white();
	d.radius = RADIUS;
	d.bg_opa = (lv_opa_t)(TRACK_OPA * level / (LV_OPA_COVER * LV_OPA_COVER));
	lv_draw_rect(layer, &d, &now.track);
	d.bg_opa = (lv_opa_t)(THUMB_OPA * level / (LV_OPA_COVER * LV_OPA_COVER));
	lv_draw_rect(layer, &d, &now.thumb);
}

/* The content moves, the object has been drawn, or it goes, which ends the animation while the
 * object is whole */
static void event(lv_event_t *e)
{
	struct indicator *i = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_SCROLL:
		/* LVGL has the whole object drawn again next */
		if (start(i, MOVED_MS))
			i->shown.level = LV_OPA_COVER;
		break;
	case LV_EVENT_DRAW_POST_END:
		draw(i, lv_event_get_layer(e));
		break;
	case LV_EVENT_DELETE:
		lv_anim_delete(i, step);
		lv_free(i);
		break;
	default:
		break;
	}
}

/* The screen leaves DC_SCREEN_ON: every indicator goes at once, as a notice does, and none shows
 * until it is on again, though a turn of the crown may still move its content, so that none is
 * there as the screen comes back */
static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_system_screen *screen = payload;

	(void)topic;
	(void)user;
	s_dark = screen->state != DC_SCREEN_ON;
	if (s_dark)
		lv_anim_delete(NULL, step);
}

/* Follow the screen, once, from the first indicator on */
static void follow_screen(void)
{
	static bool following;
	dc_exec_t exec = gui_dc_exec();

	if (!following && exec)
		following = dc_subscribe(&dc_system_screen, exec, screen_changed, NULL) != NULL;
}

bool indicator_look(lv_obj_t *obj, struct indicator_view *view)
{
	struct indicator *i = indicator_of(obj);

	lv_memzero(view, sizeof(*view));
	if (!i || !lay_out(i, view))
		return false;
	view->level = i->shown.level;
	return true;
}

bool indicator_attach(lv_obj_t *obj, const struct ui_node *node, const void *page)
{
	const struct ui_field *direction = ui_field(node, UI_DIRECTION);
	struct indicator *i = indicator_of(obj);
	bool off = ui_field(node, UI_SCROLLBAR);

	if (i) {
		i->off = i->off || off;
		return true;
	}
	if (off)
		return true;
	i = lv_malloc_zeroed(sizeof(*i));
	if (!i)
		return false;
	i->obj = obj;
	i->page = page;
	i->across = direction && !direction->number;
	follow_screen();
	/* The deletion's first: from there on the object owns it */
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_DELETE, i)) {
		lv_free(i);
		return false;
	}
	return lv_obj_add_event_cb(obj, event, LV_EVENT_SCROLL, i) &&
	       lv_obj_add_event_cb(obj, event, LV_EVENT_DRAW_POST_END, i) &&
	       lv_obj_add_event_cb(obj, opened, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
}
