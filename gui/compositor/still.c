// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Stills: the pictures of pages at rest (gui/still.h).
 *
 * Each page asked for has an entry: its picture, and notes of what has changed of it since that was
 * drawn. A picture begins as nothing drawn at all, one note as large as the page, so that a new one
 * and one that is brought up to date are drawn by the same steps.
 *
 * Of a page in sight LVGL tells what it is to draw again, and those areas are the notes. Of a
 * hidden one it does not, nor does it lay the page out then: such a note comes from
 * gui_still_changed() and keeps the widget, and where it was. If it is elsewhere once the page is
 * laid out, the note takes in both places; where others may have moved with it, it becomes all of
 * the page. What an animation changes of a hidden page nobody tells: a page that is hidden while
 * one of its own runs is drawn again whole later.
 *
 * Nothing here runs while all is as it was drawn. A timer waits for calm after something has moved,
 * and goes; the steps after it are the executor's, and draw each still once. What changes from then
 * on is left to the next finger.
 */
#include "compositor/still.h"
#include "compositor/surface.h"
#include "core/core.h"
#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/measure.h"
#include "gui/transition.h"
#include "osal/mem.h"

#include <string.h>

/* The pages asked for, and one that is being opened */
#define ENTRIES (GUI_STILL_PAGES + 1)
/* Changes noted for a page; one more is joined to the last */
#define NOTES 4
/* The rows drawn in one step: a fifth of the panel, some 4 ms on the watch */
#define ROWS 96
/* All is calm when so many looks this far apart have found nothing to move or wait, and no finger.
 * After so many looks in all it is not going to be, and the slide draws itself */
#define LOOK_MS 100
#define CALM	3
#define LOOKS	100
/* A still leaves so many times its size free in the heap */
#define RESERVE 3
/* How long one that was made ready for a motion is kept for it, in ms: a press comes with the key
 * up, and what else it needs has to be drawn first */
#define KEPT_MS 1000
/* The rank of a page that is being opened, or shown next: before those of gui_still_pages() */
#define OPENING (-1)

struct note {
	/* From the page's top left corner; a widget's may lie outside the page */
	lv_area_t at;
	/* The widget of a page LVGL has not laid out since, which was there, hidden or not; else
	 * NULL */
	lv_obj_t *obj;
	bool hidden;
};

struct still {
	lv_obj_t *page;
	gui_surface_t picture;
	struct note notes[NOTES];
	unsigned int count;
	/* When it was last made ready for a motion */
	uint32_t ready;
	int rank;
	/* gui_still_pages() asks for it */
	bool wanted;
	/* gui_still_next() does */
	bool first;
	/* A slide has the page, and the picture if there is one */
	bool lent;
	/* Pictures move over it, though it is not hidden */
	bool covered;
	/* Something of it moved by itself as a slide took it, or as it was covered: given back, or
	 * once that is over, it is to be drawn again */
	bool blind;
	/* Drawn since all was moving last: what has changed of it meanwhile can wait */
	bool done;
	/* No room for it: not before all has been moving again */
	bool failed;
};

static struct still stills[ENTRIES];
/* Whose step draws the page of gui_still_next() */
static char first_step;
/* It is needed soon: a motion does not keep it waiting */
static bool first_soon;
static lv_timer_t *look;
static unsigned int calm, looks;
static unsigned int quiet;
/* LVGL draws a frame. The areas it then tells the display are not to be drawn: it asks how the
 * panel has them rounded */
static bool drawing;

/* The part of an area within another: whether there is any */
static bool clip(lv_area_t *a, const lv_area_t *to)
{
	a->x1 = LV_MAX(a->x1, to->x1);
	a->y1 = LV_MAX(a->y1, to->y1);
	a->x2 = LV_MIN(a->x2, to->x2);
	a->y2 = LV_MIN(a->y2, to->y2);
	return a->x1 <= a->x2 && a->y1 <= a->y2;
}

static void move(lv_area_t *a, int32_t dx, int32_t dy)
{
	a->x1 += dx;
	a->y1 += dy;
	a->x2 += dx;
	a->y2 += dy;
}

static bool inside(const lv_area_t *a, const lv_area_t *of)
{
	return a->x1 >= of->x1 && a->y1 >= of->y1 && a->x2 <= of->x2 && a->y2 <= of->y2;
}

/* The area that has both */
static void join(lv_area_t *a, const lv_area_t *with)
{
	a->x1 = LV_MIN(a->x1, with->x1);
	a->y1 = LV_MIN(a->y1, with->y1);
	a->x2 = LV_MAX(a->x2, with->x2);
	a->y2 = LV_MAX(a->y2, with->y2);
}

static struct still *find(const lv_obj_t *page)
{
	for (int i = 0; page && i < ENTRIES; i++) {
		if (stills[i].page == page)
			return &stills[i];
	}
	return NULL;
}

/* Whether LVGL tells of the changes of a page */
static bool in_sight(const struct still *s)
{
	return !s->covered && !lv_obj_is_hidden(s->page) &&
	       lv_obj_get_screen(s->page) == lv_screen_active();
}

/* Whether anyone asks for the still ahead of its use */
static bool asked(const struct still *s)
{
	return s->wanted || s->first;
}

/* How little it is needed */
static int rank_of(const struct still *s)
{
	return s->first ? OPENING : s->rank;
}

/* Whether there are pixels of the page's somewhere, which a change makes old */
static bool drawn(const struct still *s)
{
	return s->picture || s->lent;
}

static lv_obj_tree_walk_res_t count_moving(lv_obj_t *obj, void *user)
{
	if (lv_anim_get(obj, NULL))
		(*(unsigned int *)user)++;
	return LV_OBJ_TREE_WALK_NEXT;
}

/*
 * Whether an animation may be changing something of the page: one of a widget of its own, or one
 * that is nobody's, no widget's on the screen and no motion of the GUI's, as the transition of a
 * style is
 */
static bool moves(lv_obj_t *page)
{
	unsigned int all = lv_anim_count_running(), own = 0, any = motion_count();

	if (!all)
		return false;
	lv_obj_tree_walk(page, count_moving, &own);
	lv_obj_tree_walk(lv_obj_get_screen(page), count_moving, &any);
	return own || all > any;
}

static void gone(lv_event_t *e);

/*
 * The still of the page that is all there is to see of another one, the screen it is on above all:
 * NULL without such a page, or without a still of it. It lies in front, covers the other and lets
 * nothing through, and so its picture is the other's as well
 */
static struct still *front(lv_obj_t *page)
{
	lv_area_t all, at;
	lv_obj_t *obj = page;

	lv_obj_get_coords(page, &all);
	for (;;) {
		uint32_t i = lv_obj_get_child_count(obj);
		struct still *s;

		while (i && lv_obj_is_hidden(lv_obj_get_child(obj, (int32_t)i - 1)))
			i--;
		if (!i)
			return NULL;
		obj = lv_obj_get_child(obj, (int32_t)i - 1);
		lv_obj_get_coords(obj, &at);
		if (!inside(&all, &at) || !inside(&at, &all) || !surface_plain(obj) ||
		    lv_obj_get_style_opa_recursive(obj, 0) != LV_OPA_COVER)
			return NULL;
		s = find(obj);
		if (s && s->picture)
			return s;
	}
}

/* The entry with the picture of a page, its own or that of the one in front of it: NULL without */
static struct still *shown(lv_obj_t *page)
{
	struct still *s = find(page);

	if (s && drawn(s))
		return s->picture ? s : NULL;
	return front(page);
}

/* The entry goes, and its still; a picture that is lent is the slide's */
static void forget(struct still *s)
{
	lv_obj_remove_event_cb(s->page, gone);
	gui_surface_put(s->picture);
	*s = (struct still){ 0 };
}

/* The page is deleted, and its callbacks with it */
static void gone(lv_event_t *e)
{
	struct still *s = find(lv_event_get_target(e));

	if (!s)
		return;
	gui_surface_put(s->picture);
	*s = (struct still){ 0 };
}

/* The entry of a page, a new one if it has none: NULL without room for it or memory */
static struct still *entry(lv_obj_t *page)
{
	struct still *s = find(page), *least = NULL;

	if (s)
		return s;
	for (int i = 0; i < ENTRIES; i++) {
		s = &stills[i];
		if (!s->page) {
			least = s;
			break;
		}
		if (!s->lent && (!least || rank_of(s) > rank_of(least)))
			least = s;
	}
	if (!least)
		return NULL;
	if (least->page)
		forget(least);
	if (!lv_obj_add_event_cb(page, gone, LV_EVENT_DELETE, NULL))
		return NULL;
	*least = (struct still){ .page = page, .rank = OPENING };
	return least;
}

/* All of the page is to be drawn */
static void note_all(struct still *s)
{
	s->notes[0] = (struct note){ .at = { 0, 0, lv_obj_get_width(s->page) - 1,
					     lv_obj_get_height(s->page) - 1 } };
	s->count = 1;
}

/* What moved by itself as the page was covered is over, or seen from here on: nobody has told how
 * it looks since */
static void see_again(struct still *s)
{
	if (s->lent || !s->blind)
		return;
	s->blind = false;
	if (s->picture)
		note_all(s);
}

/* An area of the display has changed on a page; obj as in struct note */
static void note(struct still *s, const lv_area_t *area, lv_obj_t *obj)
{
	struct note n = { *area, obj, obj && lv_obj_is_hidden(obj) }, *last = &s->notes[NOTES - 1];
	lv_area_t page;

	lv_obj_get_coords(s->page, &page);
	if (!obj && !clip(&n.at, &page))
		return;
	move(&n.at, -page.x1, -page.y1);
	for (unsigned int i = 0; i < s->count; i++) {
		const struct note *old = &s->notes[i];

		if (obj ? old->obj == obj : !old->obj && inside(&n.at, &old->at))
			return;
	}
	if (s->count < NOTES) {
		s->notes[s->count++] = n;
		return;
	}
	if (obj || last->obj) {
		note_all(s);
		return;
	}
	join(&last->at, &n.at);
}

static lv_obj_tree_walk_res_t seek(lv_obj_t *obj, void *user)
{
	lv_obj_t **sought = user;

	if (obj != *sought)
		return LV_OBJ_TREE_WALK_NEXT;
	*sought = NULL;
	return LV_OBJ_TREE_WALK_END;
}

/* Whether a page still has a widget, which may be gone since: it is not looked into */
static bool has(lv_obj_t *page, lv_obj_t *obj)
{
	lv_obj_tree_walk(page, seek, &obj);
	return !obj;
}

/* Whether a widget is where it is for itself: its parent neither places its widgets one after the
 * other, nor is as large as they need, nor scrolled as far as they go */
static bool alone(lv_obj_t *obj)
{
	lv_obj_t *parent = lv_obj_get_parent(obj);

	return lv_obj_get_style_layout(parent, 0) == LV_LAYOUT_NONE &&
	       lv_obj_get_style_width(parent, 0) != LV_SIZE_CONTENT &&
	       lv_obj_get_style_height(parent, 0) != LV_SIZE_CONTENT &&
	       !lv_obj_get_scroll_x(parent) && !lv_obj_get_scroll_y(parent);
}

/* The page of a note is laid out by now: whether all other widgets are where they were. They are if
 * its own is, and it may have moved alone, as a line of text in the middle does that got longer.
 * One that has been hidden has left its place to them, though it does not say so itself */
static bool settled(const struct still *s, struct note *n)
{
	lv_area_t at, page;

	if (!n->obj)
		return true;
	if (!has(s->page, n->obj) || lv_obj_is_hidden(n->obj) != n->hidden)
		return false;
	lv_obj_get_coords(s->page, &page);
	lv_obj_get_coords(n->obj, &at);
	move(&at, -page.x1, -page.y1);
	if (inside(&at, &n->at) && inside(&n->at, &at))
		return true;
	join(&n->at, &at);
	return alone(n->obj);
}

/* Draw what is noted into a picture of the page, at most so many rows of it, and none from the row
 * `end` on, which are left noted: 1 if nothing is, 0 if so, -1 if it is no picture of the page */
static int draw(struct still *s, gui_surface_t picture, unsigned int rows, int32_t end)
{
	lv_area_t page, part, all;

	if (!s->count)
		return 1;
	gui_layout(s->page);
	for (unsigned int i = 0; i < s->count; i++) {
		if (!settled(s, &s->notes[i])) {
			note_all(s);
			break;
		}
		s->notes[i].obj = NULL;
	}
	lv_obj_get_coords(s->page, &page);
	all = (lv_area_t){ 0, 0, lv_area_get_width(&page) - 1, lv_area_get_height(&page) - 1 };
	for (unsigned int i = s->count; i-- > 0 && rows;) {
		struct note *n = &s->notes[i];

		/* A widget that is out of sight in a list, before and after */
		if (!clip(&n->at, &all)) {
			*n = s->notes[--s->count];
			continue;
		}
		if (n->at.y1 >= end)
			continue;
		part = n->at;
		part.y2 = LV_MIN3(part.y2, part.y1 + (int32_t)rows - 1, end - 1);
		rows -= (unsigned int)lv_area_get_height(&part);
		n->at.y1 = part.y2 + 1;
		if (n->at.y1 > n->at.y2)
			*n = s->notes[--s->count];
		move(&part, page.x1, page.y1);
		if (!gui_capture_refresh(picture, s->page, &part))
			return -1;
	}
	return s->count == 0;
}

/* Whether the heap has room for so many pictures of the page's size */
static bool room(lv_obj_t *page, unsigned int pictures)
{
	size_t size = lv_draw_buf_width_to_stride(lv_obj_get_width(page), LV_COLOR_FORMAT_RGB565) *
		      (size_t)lv_obj_get_height(page);
	struct osal_heap_stats heap;

	return osal_heap_stats(&heap) != 0 || heap.size - heap.used >= pictures * size;
}

/* The picture goes; whoever shows it, too, keeps it as it is */
static void let_go(struct still *s)
{
	gui_surface_put(s->picture);
	s->picture = 0;
	s->count = 0;
}

/* The still needed least goes, of those needed less than rank: whether there was one. One that is
 * shown somewhere would leave no room */
static bool yield(int rank)
{
	struct still *least = NULL;

	for (int i = 0; i < ENTRIES; i++) {
		if (stills[i].picture && rank_of(&stills[i]) > rank &&
		    !surface_shared(stills[i].picture))
			least = &stills[i];
		if (least)
			rank = rank_of(least);
	}
	if (!least)
		return false;
	let_go(least);
	return true;
}

/* A picture for a page. Drawn ahead it displaces the stills of pages needed less, and no other */
static gui_surface_t blank(const struct still *s, bool ahead)
{
	int32_t w = lv_obj_get_width(s->page), h = lv_obj_get_height(s->page);
	gui_surface_t picture;

	if (!ahead)
		return surface_blank(w, h, SURFACE_NEEDED);
	do {
		picture = room(s->page, RESERVE + 1) ? surface_blank(w, h, SURFACE_SPARE) : 0;
	} while (!picture && yield(rank_of(s)));
	return picture;
}

/* Others show the picture, which is to change: the still goes on with a copy of it, a few ms
 * instead of drawing all of the page. Without room for one it has none */
static void separate(struct still *s, bool ahead)
{
	gui_surface_t own = blank(s, ahead);

	if (!own || !surface_copy(own, s->picture)) {
		gui_surface_put(own);
		let_go(s);
		return;
	}
	gui_surface_put(s->picture);
	s->picture = own;
}

/* A step of a page's still, as gui_still_step() has it; ahead of any need for it, or not */
static int advance(struct still *s, unsigned int rows, bool ahead)
{
	int rc;

	if (s->lent)
		return -1;
	if (s->picture && s->count && surface_shared(s->picture))
		separate(s, ahead);
	if (!s->picture) {
		if (lv_obj_get_style_bg_opa(s->page, 0) != LV_OPA_COVER || !surface_plain(s->page))
			return -1;
		s->picture = blank(s, ahead);
		if (!s->picture)
			return -1;
		note_all(s);
	}
	rc = draw(s, s->picture, rows, INT32_MAX);
	if (rc < 0)
		let_go(s);
	return rc;
}

/* The next still to draw something of, those needed most first; NULL if all is drawn. once: not one
 * that has been drawn already since all was moving */
static struct still *next(bool once)
{
	struct still *first = NULL;

	for (int i = 0; i < ENTRIES; i++) {
		struct still *s = &stills[i];

		if (s->page && asked(s) && !s->lent && !s->failed && !(once && s->done) &&
		    (!s->picture || s->count) && (!first || rank_of(s) < rank_of(first)))
			first = s;
	}
	return first;
}

/* Whether nothing moves or waits, and no finger is down */
static bool at_rest(void)
{
	return !gui_dark() && !gui_frame_busy() && !gui_pressed();
}

static void step(struct still *s)
{
	int rc = advance(s, ROWS, true);

	s->failed = rc < 0;
	s->done = rc > 0;
}

/* A step while all is calm */
static void step_calm(void *unused)
{
	struct still *s = next(true);

	(void)unused;
	if (!s)
		return;
	if (!at_rest()) {
		still_unsettle();
		return;
	}
	step(s);
	(void)gui_defer(step_calm, stills);
}

/* Whether a page that LVGL does not draw moves by itself: it would be drawn as it is not to stay */
static bool unseen_moves(void)
{
	for (int i = 0; i < ENTRIES; i++) {
		if (stills[i].page && asked(&stills[i]) && !stills[i].lent &&
		    !in_sight(&stills[i]) && moves(stills[i].page))
			return true;
	}
	return false;
}

static void look_around(lv_timer_t *timer)
{
	calm = at_rest() && !unseen_moves() ? calm + 1 : 0;
	if (calm < CALM && ++looks < LOOKS)
		return;
	lv_timer_delete(timer);
	look = NULL;
	if (calm < CALM)
		return;
	for (int i = 0; i < ENTRIES; i++) {
		if (stills[i].page && !in_sight(&stills[i]))
			see_again(&stills[i]);
	}
	(void)gui_defer(step_calm, stills);
}

void still_unsettle(void)
{
	bool any = false;

	gui_cancel(stills);
	for (int i = 0; i < ENTRIES; i++) {
		stills[i].failed = stills[i].done = false;
		any |= asked(&stills[i]);
	}
	calm = looks = 0;
	if (look)
		lv_timer_reset(look);
	else if (any)
		look = lv_timer_create(look_around, LOOK_MS, NULL);
}

/* A step under a finger that may be about to move a page */
static void step_touched(void *unused)
{
	struct still *s = next(false);

	(void)unused;
	if (!s || !gui_pressed() || gesture_moved() || tr_busy())
		return;
	step(s);
	(void)gui_schedule(step_touched, stills, true);
}

void still_touch(void)
{
	still_unsettle();
	if (next(false) && !tr_busy())
		(void)gui_schedule(step_touched, stills, true);
}

void gui_still_pages(lv_obj_t *const *pages, unsigned int count)
{
	for (int i = 0; i < ENTRIES; i++)
		stills[i].wanted = false;
	/* The least needed goes first where there is no entry left */
	for (unsigned int i = 0; i < LV_MIN(count, GUI_STILL_PAGES); i++) {
		struct still *s = entry(pages[i]);

		if (!s)
			continue;
		s->wanted = true;
		s->rank = (int)i;
	}
	for (int i = 0; i < ENTRIES; i++) {
		struct still *s = &stills[i];

		if (s->page && !asked(s) && !s->lent && s->rank != OPENING)
			forget(s);
	}
	still_unsettle();
}

/* The page shown next, as soon as nothing else goes on, as its owner has come to rest already, or
 * between the frames of a motion */
static void step_first(void *unused)
{
	struct still *s = NULL;

	(void)unused;
	for (int i = 0; i < ENTRIES; i++) {
		if (stills[i].first)
			s = &stills[i];
	}
	/* Shown already: its owner asks again */
	if (!s || s->lent || (s->picture && surface_shared(s->picture)))
		return;
	if (moves(s->page) || (first_soon ? gui_dark() : !at_rest())) {
		still_unsettle();
		return;
	}
	see_again(s);
	step(s);
	if (!s->failed && !s->done)
		(void)gui_schedule(step_first, &first_step, first_soon);
}

void gui_still_next(lv_obj_t *page, bool soon)
{
	struct still *s;

	gui_cancel(&first_step);
	for (int i = 0; i < ENTRIES; i++) {
		s = &stills[i];
		if (!s->first || s->page == page)
			continue;
		s->first = false;
		if (!s->wanted && !s->lent)
			forget(s);
	}
	s = page ? entry(page) : NULL;
	if (!s)
		return;
	s->first = true;
	s->failed = s->done = false;
	first_soon = soon;
	(void)gui_schedule(step_first, &first_step, soon);
}

int gui_still_step(lv_obj_t *page, unsigned int rows)
{
	struct still *s = page ? shown(page) : NULL;

	if (page && !s)
		s = entry(page);
	if (!s)
		return -1;
	s->ready = lv_tick_get();
	return advance(s, rows, false);
}

void gui_still_changed(lv_obj_t *obj)
{
	lv_obj_t *page = obj;
	struct still *s = NULL;
	lv_area_t at;

	while (page && !(s = find(page)))
		page = lv_obj_get_parent(page);
	if (!s || !drawn(s) || in_sight(s))
		return;
	if (page == obj) {
		note_all(s);
		return;
	}
	lv_obj_get_coords(obj, &at);
	note(s, &at, obj);
}

void still_changed_all(void)
{
	for (int i = 0; i < ENTRIES; i++) {
		if (stills[i].page && drawn(&stills[i]) && !in_sight(&stills[i]))
			note_all(&stills[i]);
	}
}

void gui_still_trim(void)
{
	/* The motion has them in a moment. Without them it would have to draw them, or whoever
	 * makes them ready would, one after the other in the same room and never done */
	for (int i = 0; i < ENTRIES; i++) {
		if (stills[i].picture && lv_tick_elaps(stills[i].ready) < KEPT_MS)
			return;
	}
	for (int i = 0; i < ENTRIES; i++) {
		while (stills[i].picture && !room(stills[i].page, RESERVE) && still_yield()) {
		}
	}
}

bool still_yield(void)
{
	return yield(OPENING - 1);
}

gui_surface_t still_take(lv_obj_t *page, int32_t rows)
{
	struct still *s = entry(page), *of;
	gui_surface_t picture;

	if (!s || s->lent)
		return 0;
	of = s->picture ? s : front(page);
	if (of && of != s) {
		memcpy(s->notes, of->notes, sizeof(s->notes));
		s->count = of->count;
		s->picture = of->picture;
		of->picture = 0;
		of->count = 0;
	}
	/* A slide draws in the picture as the page changes: not in one that others show */
	if (s->picture && surface_shared(s->picture))
		separate(s, false);
	/* The steps to one begin with its memory alone */
	if (!s->picture && rows < lv_obj_get_height(page))
		(void)advance(s, 0, false);
	if (s->picture && draw(s, s->picture, UINT16_MAX, rows) < 0)
		let_go(s);
	picture = s->picture;
	s->picture = 0;
	if (!picture)
		s->count = 0;
	s->lent = true;
	s->blind = moves(page);
	return picture;
}

int still_share(lv_obj_t *page, unsigned int rows, gui_surface_t *out)
{
	struct still *s = shown(page);
	bool moving = moves(page);
	int rc;

	if (!s || (moving && !in_sight(s)))
		return -1;
	see_again(s);
	/* A layout that is due may yet move something of a page in sight */
	gui_layout(page);
	/* What moves by itself is drawn as it is now, for whoever asks: the still may never be up
	 * to date again. While it is, as before a scroll bar fades, there is nothing to draw */
	if (moving && s->count)
		return -1;
	rc = s->count ? advance(s, rows, false) : 1;
	if (rc <= 0)
		return rc;
	if (!gui_surface_hold(s->picture))
		return -1;
	*out = s->picture;
	return 1;
}

void still_update(lv_obj_t *page, gui_surface_t picture, int32_t rows)
{
	struct still *s = find(page);

	if (s && s->lent && picture)
		(void)draw(s, picture, UINT16_MAX, rows);
}

void still_give(lv_obj_t *page, gui_surface_t picture)
{
	struct still *s = find(page);
	const lv_draw_buf_t *image = gui_surface_image(picture);

	if (!s || !s->lent) {
		gui_surface_put(picture);
		return;
	}
	s->lent = false;
	s->covered = false;
	if (!asked(s) || !image || image->header.cf != LV_COLOR_FORMAT_RGB565) {
		gui_surface_put(picture);
		s->count = 0;
		s->blind = false;
		if (!asked(s))
			forget(s);
		return;
	}
	s->picture = picture;
	/* What moves on under the finger, or by itself, LVGL has told nobody of */
	if (s->blind || gui_pressed())
		note_all(s);
	s->blind = false;
}

void gui_still_cover(lv_obj_t *page, bool covered)
{
	struct still *s = find(page);

	if (!s)
		return;
	if (covered && !s->lent)
		s->blind = moves(page);
	else
		see_again(s);
	s->covered = covered;
}

void gui_still_quiet(bool on)
{
	quiet += on ? 1 : -1;
}

/* What LVGL is to draw again of a page in sight has changed */
static void told(lv_event_t *e)
{
	const lv_area_t *area = lv_event_get_param(e);

	if (quiet || drawing)
		return;
	for (int i = 0; i < ENTRIES; i++) {
		struct still *s = &stills[i];

		if (s->page && drawn(s) && in_sight(s))
			note(s, area, NULL);
	}
}

static void draws(lv_event_t *e)
{
	drawing = lv_event_get_code(e) == LV_EVENT_RENDER_START;
}

void still_init(lv_display_t *display)
{
	lv_display_add_event_cb(display, told, LV_EVENT_INVALIDATE_AREA, NULL);
	lv_display_add_event_cb(display, draws, LV_EVENT_RENDER_START, NULL);
	lv_display_add_event_cb(display, draws, LV_EVENT_RENDER_READY, NULL);
}
