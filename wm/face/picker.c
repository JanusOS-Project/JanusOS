// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The face picker: a page of the system's, no app's, opened when a finger is held on the face.
 * Its XML is in /sys/system/: face_picker, the page, with the name of the face in the middle
 * ("title"), a strip of cards to swipe through ("faces"), one face_thumb for each face, and a row
 * of face_dot ("dots").
 *
 * As it opens, a picture of the face page, the whole screen, zooms down onto the card of the face
 * in use, and the card goes live. Tapping the card in the middle puts its face on: the face page
 * builds the new face, hidden, and a picture of it zooms up from the card to the whole screen,
 * where the face page shows, the face running. Tapping the face in use zooms it back the same
 * way; tapping a card beside the middle scrolls it there. Those three taps are all: a drag
 * anywhere, from the left edge too, only scrolls the strip.
 *
 * The card in the middle and those beside it are live, their time and seconds going on, as the
 * root keeps the page in the middle and those beside it: they go live as the picker opens and as
 * scrolling stops, and a card two or more away is let go, and empty. A live card is a picture the
 * face is drawn into off the screen, only what changes in it, the second once a second
 * (gui_face_live()): as the strip scrolls, the pictures move and their seconds go on, and no face
 * is drawn whole. Before the picker zooms up, the faces are let go of, for the pictures of the
 * whole screen the zoom takes, 400 KB each in one piece; the zoom covers the card from its first
 * frame. A face live in the middle is registered, so that a tap puts it on at once.
 *
 * Building a face takes a frame or more of the board's, and drawing it whole another: the cards
 * go live one a frame, each built after a frame is drawn and drawn on a later turn of the gui, so
 * that no frame waits for more than one of them. Those with nothing to show come first, and of
 * those as of the others the one in the middle, then the one to its right, then the one to its
 * left. Until the card of the face in use is drawn the zoom's last picture stays on it. The files
 * of the first card beside it are read from the press on that may open the picker. A scroll holds
 * the building up, not the reading, and throws away what has been built only if its card ends two
 * or more away. As the picker closes, only the face in use stays registered: the faces of the
 * cards beside it are let go of, their components, styles and fonts with them, and registered
 * again the next time the picker opens.
 *
 * Until its face is live a card shows the picture its face had when it was last drawn whole here,
 * in this opening of the picker or an earlier one (struct last). The pictures stay from one to the
 * next while the heap has room for much else besides. A card is black only until its face has been
 * drawn once.
 *
 * The picker is not a page of the page manager's: it builds and deletes itself, beside the face
 * page, and has a layer of its own, "picker", with no gestures: on top, it keeps the root's
 * swipes from the drags that scroll the strip. All of it runs on the gui thread.
 */
#include "gui/measure.h"
#include "gui/motion.h"
#include "gui/compositor.h"
#include "wm/face.h"

#include "gui/face.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "wm/layer.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/face.h"
#include "osal/mem.h"
#include "osal/osal.h"
#include "osal/log.h"

#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

struct picker {
	lv_obj_t *box;
	lv_obj_t *strip, *title, *dots;
	/* The title as a picture, which is what shows; the label itself stays hidden */
	lv_obj_t *title_pic;
	/* The faces, n of them, as gui_faces() counted them on opening, and each one's card */
	struct gui_face_info *faces;
	lv_obj_t **card;
	/* Each card's live face (gui_face_live()) and its last picture; NULL if it has none */
	lv_obj_t **live;
	lv_obj_t **still;
	size_t n;
	/* The face in use; the card in the middle */
	size_t in_use, middle;
	/* Zooming: taps do nothing */
	bool zooming;
	struct tr_run *zoom;
	uint32_t zoom_id;
	struct gui_motion scroll;
	/* The strip is scrolling, by the finger or on its own after it */
	bool scrolling;
	/* Public scroll calls emit their own begin and end during one motion tick. */
	bool stepping;
	/* When the tap that puts a face on came, for the log */
	uint32_t tapped_ms;
	/*
	 * The cards still to go live, in order, from queue[next] to queue[nqueue], the one whose
	 * files are asked for or which is being built, and the one built last, till its face is
	 * drawn; NO_CARD if none
	 */
	size_t queue[3];
	size_t next, nqueue;
	size_t staging, drawing;
	/* The zoom's last picture, on the card of the face in use till that is drawn; or NULL */
	lv_obj_t *cover, *arriving;
};

#define NO_CARD SIZE_MAX

/* A face as its card showed it when it was last drawn whole, for the card until it is again */
struct last {
	struct last *next;
	lv_draw_buf_t buf;
	char name[sizeof(((struct gui_face_info *)0)->name)];
};
/* So many of them at most, some 176 KB each on the watch */
#define LAST_MAX 8
/* Room for so many pictures of the whole screen stays free in the heap besides: more than the
 * pictures of pages at rest leave (gui/still.h), which these are not to take the room of */
#define LAST_LEAVES 4
/* The one drawn last first */
static struct last *s_last;

static struct picker *s_pk;
/* A card is to go live after the next frame (step()) */
static bool s_step_due;
static bool opening, warming;
static unsigned component;
static struct gui_capture_job capture;
static gui_surface_t preview;
static bool captured;
static struct picker *building;
static size_t card;
static void free_picker(struct picker *pk);

static void discard_preview(void)
{
	gui_capture_cancel(&capture);
	gui_surface_put(preview);
	preview = 0;
	captured = false;
}
static void put_on(size_t i);
static size_t selection = NO_CARD;
static char preview_owner;
static lv_obj_t *partial;

static void settle(void *unused);
static void step(void *unused);
static void step_after_next(void);

/* A press of either key closes the picker; a turn is nobody's here. */
static bool input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (!wm_input_press(ev))
		return false;
	picker_close();
	return true;
}

static const struct layer s_layer = { .name = "picker", .input = input, .dark = picker_close };

static const char *const s_xml[][2] = {
	{ "face_picker", "S:system/face_picker.xml" },
	{ "face_thumb", "S:system/face_thumb.xml" },
	{ "face_dot", "S:system/face_dot.xml" },
};

static void title_deleted(lv_event_t *e)
{
	const void *buf = lv_image_get_src(lv_event_get_target_obj(e));

	if (buf)
		lv_draw_buf_destroy((lv_draw_buf_t *)buf);
}

/*
 * The name above, as a picture of the hidden label taken once. Drawn as text, TinyTTF would look
 * up the kerning of each pair of letters in the font's file on every frame the strip scrolls or
 * a zoom passes over it. Avoid repeated glyph and kerning work as the title
 * moves. The picture is not taken before the outlines of all its glyphs have been read: until then
 * there is no name. If no picture can be taken, the label shows instead.
 */
static void picture_title(void *unused)
{
	const void *old;
	lv_draw_buf_t *buf = NULL;
	int32_t ext;

	LV_UNUSED(unused);
	if (s_pk == NULL)
		return;
	if (!gui_text_settled(s_pk->title)) {
		if (gui_schedule(picture_title, &s_pk->title, true) == 0)
			return;
	} else if (s_pk->title_pic) {
		gui_layout(s_pk->title);
		buf = gui_snapshot(s_pk->title, LV_COLOR_FORMAT_RGB565);
	}
	if (buf == NULL) {
		lv_obj_set_hidden(s_pk->title, false);
		return;
	}
	old = lv_image_get_src(s_pk->title_pic);
	lv_image_set_src(s_pk->title_pic, buf);
	if (old)
		lv_draw_buf_destroy((lv_draw_buf_t *)old);
	/* Where the label is, its drawing reaching past it as the snapshot does, on every side */
	ext = ((int32_t)buf->header.w - lv_obj_get_width(s_pk->title)) / 2;
	lv_obj_set_pos(s_pk->title_pic, lv_obj_get_x(s_pk->title) - ext,
		       lv_obj_get_y(s_pk->title) - ext);
	lv_obj_set_hidden(s_pk->title_pic, false);
}

static void show_title(const char *text)
{
	if (s_pk->title == NULL)
		return;
	if (s_pk->title_pic)
		lv_obj_set_hidden(s_pk->title_pic, true);
	lv_obj_set_hidden(s_pk->title, true);
	gui_text_set(s_pk->title, text);
	picture_title(NULL);
}

/* All names at once in the title, which nobody sees yet: the outlines of their glyphs are read
 * while the picker is being built, in the title's own weight and size */
static void ask_for_names(const struct picker *pk)
{
	const size_t size = pk->n * sizeof(pk->faces->title);
	char *all = pk->title ? lv_malloc(size) : NULL;
	size_t len = 0;

	if (all == NULL)
		return;
	for (size_t i = 0; i < pk->n; i++)
		len += lv_strlcpy(all + len, pk->faces[i].title, size - len);
	gui_text_set(pk->title, all);
	lv_free(all);
}

/* Card i, in the middle: its name above, its dot, its brighter frame */
static void mark(size_t i)
{
	s_pk->middle = i;
	show_title(s_pk->faces[i].title);
	for (size_t k = 0; k < s_pk->n; k++) {
		lv_obj_t *dot = s_pk->dots ? lv_obj_get_child(s_pk->dots, (int32_t)k) : NULL;

		lv_obj_set_state(s_pk->card[k], LV_STATE_CHECKED, k == i);
		if (dot)
			lv_obj_set_state(dot, LV_STATE_CHECKED, k == i);
	}
}

/* Whether card i is the one in the middle or beside it */
static bool near_middle(size_t i)
{
	return i + 1 >= s_pk->middle && i <= s_pk->middle + 1;
}

static void delete_cover(void *owner)
{
	lv_obj_t **cover = owner;
	lv_obj_t *obj = *cover;
	*cover = NULL;
	if (obj)
		lv_obj_delete(obj);
}

/* The zoom's last picture goes: hidden now, not to be drawn again, and deleted after */
static void drop_cover(void)
{
	if (s_pk->cover == NULL)
		return;
	lv_obj_set_hidden(s_pk->cover, true);
	/* The card is the owner. A pending deletion must be cancelled
	 * before the box deletes its children. */
	gui_schedule(delete_cover, &s_pk->cover, true);
}

#ifdef CONFIG_JANUS_PICKER_LOOP_LOG
/*
 * The gui's turns from the zoom down to the cards' faces drawn, timed by a timer of LVGL's that
 * runs on every turn: from one of its calls to the next is one turn, and what it slept. The
 * last face is drawn in the middle of a turn: the turn is over, and counted, at the next call.
 */
static lv_timer_t *s_loop;
static uint32_t s_loop_last, s_loop_most;
static bool s_loop_end;
/* The turns counted, and the one the last card was built in */
static uint32_t s_loop_turns, s_loop_built;

static void loop_tick(lv_timer_t *t)
{
	uint32_t now = osal_time_ms(), d = now - s_loop_last;

	LV_UNUSED(t);
	s_loop_turns++;
	s_loop_last = now;
	if (d > s_loop_most)
		s_loop_most = d;
	if (d > 16)
		LOG_INF("picker: a gui turn of %u ms", (unsigned int)d);
	if (!s_loop_end)
		return;
	LOG_INF("picker: cards live, the longest gui turn %u ms", (unsigned int)s_loop_most);
	lv_timer_delete(s_loop);
	s_loop = NULL;
}

static void loop_start(void)
{
	if (s_loop == NULL)
		s_loop = lv_timer_create(loop_tick, 5, NULL);
	s_loop_last = osal_time_ms();
	s_loop_most = 0;
	s_loop_end = false;
	s_loop_built = UINT32_MAX;
}

/* A card was built live: it says so if another was in the same turn, one card a turn being all */
static void loop_built(const char *name)
{
	if (s_loop == NULL)
		return;
	if (s_loop_built == s_loop_turns)
		LOG_INF("picker: %s built in the turn of the card before", name);
	s_loop_built = s_loop_turns;
}

/* The cards are all live, and the turn is counted as it ends; or they will not be, and it is not */
static void loop_stop(bool all_live)
{
	if (s_loop == NULL)
		return;
	if (all_live) {
		s_loop_end = true;
		return;
	}
	lv_timer_delete(s_loop);
	s_loop = NULL;
}
#else
static void loop_start(void)
{
}

static void loop_built(const char *name)
{
	LV_UNUSED(name);
}

static void loop_stop(bool all_live)
{
	LV_UNUSED(all_live);
}
#endif

/* Whether every card near the middle shows its face, and none is to come */
static bool all_live(void)
{
	if (s_pk->next < s_pk->nqueue)
		return false;
	for (size_t i = 0; i < s_pk->n; i++) {
		if (near_middle(i) && s_pk->live[i] && lv_obj_is_hidden(s_pk->live[i]))
			return false;
	}
	return true;
}

static struct last **last_of(const char *name)
{
	struct last **at = &s_last;

	while (*at && strcmp((*at)->name, name) != 0)
		at = &(*at)->next;
	return at;
}

/* The heap has room for a picture of the screen so many times over, and size bytes more */
static bool roomy(size_t size)
{
	lv_display_t *d = lv_display_get_default();
	size_t screen = lv_draw_buf_width_to_stride(lv_display_get_horizontal_resolution(d),
						    LV_COLOR_FORMAT_RGB565) *
			(size_t)lv_display_get_vertical_resolution(d);
	struct osal_heap_stats heap;

	return osal_heap_stats(&heap) != 0 || heap.size - heap.used >= LAST_LEAVES * screen + size;
}

/* The picture at a place in the list goes, from the card that shows it too */
static void forget(struct last **at)
{
	struct picker *pk = s_pk ? s_pk : building;
	struct last *l = *at;

	for (size_t i = 0; pk && i < pk->n; i++) {
		if (pk->still[i] && lv_image_get_src(pk->still[i]) == &l->buf) {
			lv_obj_delete(pk->still[i]);
			pk->still[i] = NULL;
		}
	}
	*at = l->next;
	osal_free(l->buf.unaligned_data);
	lv_free(l);
}

/* The one drawn longest ago goes, if there is any */
static bool forget_oldest(void)
{
	struct last **at = &s_last;

	if (*at == NULL)
		return false;
	while ((*at)->next)
		at = &(*at)->next;
	forget(at);
	return true;
}

void picker_trim(void)
{
	while (s_last && !roomy(0))
		forget_oldest();
}

/* A copy of a face's picture, first in the list, in the place of the one there was */
static void keep_last(const char *name, const lv_draw_buf_t *from)
{
	struct last **at = last_of(name), *l = *at;
	size_t n = 0;

	if (l) {
		*at = l->next;
	} else {
		void *data;

		for (l = s_last; l; l = l->next)
			n++;
		while (n >= LAST_MAX && forget_oldest())
			n--;
		data = roomy(from->data_size) ?
			       osal_malloc_aligned(LV_MAX(32, LV_DRAW_BUF_ALIGN), from->data_size) :
			       NULL;
		l = data ? lv_malloc_zeroed(sizeof(*l)) : NULL;
		if (l == NULL) {
			osal_free(data);
			return;
		}
		lv_draw_buf_init(&l->buf, from->header.w, from->header.h, from->header.cf,
				 from->header.stride, data, from->data_size);
		lv_strlcpy(l->name, name, sizeof(l->name));
	}
	l->next = s_last;
	s_last = l;
	memcpy(l->buf.data, from->data, from->data_size);
}

/* Card i shows the last picture of its face, if there is one, under all else on it */
static void show_last(struct picker *pk, size_t i)
{
	struct last *l = *last_of(pk->faces[i].name);
	lv_obj_t *img = pk->still[i];

	if (l == NULL)
		return;
	if (img == NULL) {
		img = pk->still[i] = lv_image_create(pk->card[i]);
		if (img == NULL)
			return;
		lv_obj_set_clickable(img, false);
		lv_obj_set_ignore_layout(img, true);
		lv_obj_set_pos(img, 0, 0);
		lv_obj_move_to_index(img, 0);
	}
	lv_image_set_src(img, &l->buf);
	lv_obj_set_hidden(img, false);
}

/*
 * A card's face was drawn into its picture, the first time or again. The first time, the picture
 * the card had until then goes, the zoom's last one too, and this one is kept for the next time.
 * While the strip scrolls it says so, with the second: the test's proof that the seconds go on as
 * the cards move.
 */
static void redrawn(lv_event_t *e)
{
	size_t i = (size_t)(uintptr_t)lv_event_get_user_data(e);
	struct dc_face_clock c = { 0 };

	if (s_pk == NULL || i >= s_pk->n)
		return;
	if (i == s_pk->in_use)
		drop_cover();
	if (i == s_pk->drawing) {
		s_pk->drawing = NO_CARD;
		if (s_pk->still[i])
			lv_obj_set_hidden(s_pk->still[i], true);
		keep_last(s_pk->faces[i].name, lv_image_get_src(s_pk->live[i]));
		step_after_next();
	}
	if (all_live())
		loop_stop(true);
	if (!s_pk->scrolling)
		return;
	dc_read(&dc_face_clock, &c, sizeof(c));
	LOG_INF("picker: %s drawn while scrolling, second %u", s_pk->faces[i].name,
		(unsigned int)c.second);
}

/* Discard any unfinished card before changing the queue. */
static void abort_card(void)
{
	if (partial)
		lv_obj_delete(partial);
	partial = NULL;
}

static bool go_live(size_t i)
{
	int rc = gui_face_live_step(s_pk->card[i], s_pk->faces[i].name, &partial);
	if (!rc && !gui_schedule(step, &preview_owner, true)) {
		s_step_due = true;
		return false;
	}
	if (rc != 1) {
		abort_card();
		LOG_INF("picker: %s does not go live", s_pk->faces[i].name);
		return true;
	}
	s_pk->live[i] = partial;
	partial = NULL;
	lv_obj_add_event_cb(s_pk->live[i], redrawn, LV_EVENT_REFRESH, (void *)(uintptr_t)i);
	loop_built(s_pk->faces[i].name);
	LOG_INF("picker: %s live", s_pk->faces[i].name);
	return true;
}

/* The next card goes live after the next frame, unless one is due already */
static void step_later(void)
{
	if (!s_step_due && gui_after_frame(step, NULL) == 0)
		s_step_due = true;
}

static void then_step(void *unused)
{
	LV_UNUSED(unused);
	s_step_due = false;
	step_later();
}

/*
 * The next card goes live after the frame after next: the frame that shows the face drawn last
 * may come on the turn that drew it, and the next face is not built on that turn too
 */
static void step_after_next(void)
{
	if (s_pk->next < s_pk->nqueue && !s_step_due && gui_after_frame(then_step, NULL) == 0)
		s_step_due = true;
}

/* No more cards go live, and what was being prepared goes: a zoom started, or it is of no use */
static void stop_queue(void)
{
	gui_cancel(&preview_owner);
	abort_card();
	s_step_due = false;
	gui_preload_release(&preview_owner);
	selection = NO_CARD;
	s_pk->next = 0;
	s_pk->nqueue = 0;
	s_pk->staging = NO_CARD;
	s_pk->drawing = NO_CARD;
}

/* Have card i's files read, or see how far that is */
static enum gui_load stage(struct picker *pk, size_t i)
{
	char path[96];

	lv_snprintf(path, sizeof(path), "S:faces/%s/face.xml", pk->faces[i].name);
	pk->staging = i;
	return gui_preload(&preview_owner, path);
}

/*
 * After a frame: the next card in the queue goes live, built now; the one after it once this
 * one is drawn, redrawn(). While the strip scrolls its files are read, but it is not built: that
 * would hold up the frames
 */
static void step(void *unused)
{
	size_t i;

	LV_UNUSED(unused);
	s_step_due = false;
	if (s_pk == NULL || s_pk->zooming || s_pk->next >= s_pk->nqueue)
		return;
	i = s_pk->queue[s_pk->next];
	if (!partial && i != s_pk->in_use) {
		int rc = stage(s_pk, i);
		if (!rc && !gui_schedule(step, &preview_owner, true)) {
			s_step_due = true;
			return;
		}
		if (rc != GUI_READY) {
			gui_preload_release(&preview_owner);
			s_pk->next++;
			s_pk->staging = NO_CARD;
			selection = NO_CARD;
			LOG_ERR("picker: cannot prepare %s", s_pk->faces[i].name);
			step_later();
			return;
		}
	}
	if (s_pk->scrolling)
		return;
	s_pk->staging = i;
	if (!go_live(i))
		return;
	s_pk->next++;
	s_pk->staging = NO_CARD;
	if (selection == i && s_pk->live[i]) {
		selection = NO_CARD;
		put_on(i);
		return;
	}
	gui_preload_release(&preview_owner);
	if (s_pk->live[i])
		s_pk->drawing = i;
	else
		step_later();
}

/* Card i lets its live face go, and shows the last picture there is of it */
static void go_still_at(size_t i)
{
	if (s_pk->live[i] == NULL)
		return;
	lv_obj_delete(s_pk->live[i]);
	s_pk->live[i] = NULL;
	if (s_pk->drawing == i)
		s_pk->drawing = NO_CARD;
	show_last(s_pk, i);
}

/* Card i is to go live, if it is there, is not live yet and not in the queue */
static void enqueue(size_t i)
{
	if (i >= s_pk->n || s_pk->live[i] != NULL)
		return;
	for (size_t k = 0; k < s_pk->nqueue; k++) {
		if (s_pk->queue[k] == i)
			return;
	}
	s_pk->queue[s_pk->nqueue++] = i;
}

/* Card i, which is there, has nothing on it */
static bool dark(size_t i)
{
	return s_pk->still[i] == NULL && !(i == s_pk->in_use && s_pk->cover);
}

/*
 * The card in the middle and those beside it go live, one a frame: the one begun already, those
 * with nothing on them, and the rest, each time the middle, its right, its left. Those two or more
 * away let their faces go first, and the face registered ahead is let go of: room, in memory and
 * in the engine's components, for the faces to come.
 */
static void draw_around(void)
{
	/* The one left of the first card is no card */
	const size_t around[] = { s_pk->middle, s_pk->middle + 1, s_pk->middle - 1 };
	size_t begun = s_pk->staging;

	for (size_t i = 0; i < s_pk->n; i++) {
		if (!near_middle(i))
			go_still_at(i);
	}
	if (!near_middle(s_pk->in_use))
		drop_cover();
	gui_face_prepare(NULL);
	if (begun != NO_CARD && !near_middle(begun)) {
		stop_queue();
		begun = NO_CARD;
	}
	s_pk->next = 0;
	s_pk->nqueue = 0;
	enqueue(begun);
	for (size_t k = 0; k < DC_ARRAY_SIZE(around); k++) {
		if (around[k] < s_pk->n && dark(around[k]))
			enqueue(around[k]);
	}
	for (size_t k = 0; k < DC_ARRAY_SIZE(around); k++)
		enqueue(around[k]);
	/* One is still to be drawn: redrawn() goes on from there */
	if (s_pk->drawing != NO_CARD)
		return;
	if (s_pk->nqueue > 0)
		step_later();
	else if (all_live())
		loop_stop(true);
}

/* How far card i's centre is from the strip's, across */
static int32_t off_centre(size_t i)
{
	lv_area_t s, c;

	lv_obj_get_coords(s_pk->strip, &s);
	lv_obj_get_coords(s_pk->card[i], &c);
	return (c.x1 + c.x2) / 2 - (s.x1 + s.x2) / 2;
}

static void scroll_began(lv_event_t *e)
{
	if (!s_pk || s_pk->stepping || (e && lv_event_get_current_target(e) != s_pk->strip))
		return;
	gui_motion_stop(&s_pk->scroll);
	s_pk->scrolling = true;
	/* A tap whose card is not live yet is no choice any more */
	selection = NO_CARD;
	loop_stop(false);
}

/* Scrolling stopped: the card nearest the middle is the middle one, and its neighbours drawn */
static void scrolled(lv_event_t *e)
{
	size_t best = 0;
	int32_t d, best_d = INT32_MAX;

	if (!s_pk || s_pk->stepping || (e && lv_event_get_current_target(e) != s_pk->strip))
		return;
	s_pk->scrolling = false;
	for (size_t i = 0; i < s_pk->n; i++) {
		d = LV_ABS(off_centre(i));
		if (d < best_d) {
			best_d = d;
			best = i;
		}
	}
	mark(best);
	/* Not in the middle of the scroll's own event: drawing builds and deletes a face */
	lv_async_call(settle, NULL);
}

static void release_components(void)
{
	gui_face_check_cancel();
	discard_preview();
	if (building) {
		gui_preload_release(&preview_owner);
		lv_obj_delete(building->box);
		free_picker(building);
		building = NULL;
	}
	for (size_t i = 0; i < sizeof(s_xml) / sizeof(s_xml[0]); i++) {
		gui_component_release(s_xml[i][0]);
		gui_preload_release(s_xml[i]);
	}
}

/* Defer deletion out of the transition callback. Fonts outlive all children. */
static void delete_box(void *box)
{
	lv_obj_delete(box);
	release_components();
}

/* The picker's memory, its own, not what LVGL holds for it */
static void free_picker(struct picker *pk)
{
	lv_free(pk->faces);
	lv_free(pk->card);
	lv_free(pk);
}

/* After its last call, the transition's: the picker goes, box and all */
static void close_now(void)
{
	struct picker *pk = s_pk;

	/* Input queued before the crown press can still end the scroll
	 * before LVGL runs the deferred deletion. Retire its receiver now. */
	lv_obj_remove_event_cb(pk->strip, scroll_began);
	lv_obj_remove_event_cb(pk->strip, scrolled);
	lv_obj_set_hidden(pk->box, true);
	discard_preview();
	gui_cancel(&pk->cover);
	gui_cancel(&pk->title);
	loop_stop(false);
	gui_motion_stop(&pk->scroll);
	stop_queue();
	s_pk = NULL;
	layer_remove(&s_layer);
	if (lv_async_call(delete_box, pk->box) != LV_RESULT_OK &&
	    gui_schedule(delete_box, pk->box, true))
		delete_box(pk->box);
	free_picker(pk);
	gui_face_prepare(NULL);
}

/*
 * The picker is still: the cards near the middle go live. After the transition's or the
 * scroll's call, not in it: drawing builds and deletes faces.
 */
static void settle(void *unused)
{
	(void)unused;
	if (s_pk == NULL || s_pk->zooming)
		return;
	draw_around();
}

static void picture_event(lv_event_t *e)
{
	gui_surface_t id = (uintptr_t)lv_event_get_user_data(e);
	lv_obj_t *view = lv_event_get_target_obj(e);
	struct gui_transform t = { .opacity = 255 };
	if (lv_event_get_code(e) == LV_EVENT_DELETE) {
		gui_surface_put(id);
	} else if (lv_event_get_code(e) == LV_EVENT_DRAW_MAIN) {
		lv_obj_get_coords(view, &t.bounds);
		t.radius = lv_obj_get_style_radius(view, 0);
		const lv_draw_buf_t *src = id ? gui_surface_image(id) :
						lv_image_get_src(lv_obj_get_child(view, 0));
		gui_snapshot_draw(lv_event_get_layer(e), src, &t);
	}
}

static lv_obj_t *picture_of(lv_obj_t *host, lv_obj_t *tile)
{
	gui_surface_t id = preview;
	lv_obj_t *img;
	preview = 0;
	captured = false;
	if (!id && (!tile || !lv_image_get_src(tile)))
		return NULL;
	img = lv_obj_create(lv_obj_get_parent(host));
	if (!img || !lv_obj_add_event_cb(img, picture_event, LV_EVENT_ALL, (void *)(uintptr_t)id)) {
		gui_surface_put(id);
		if (img)
			lv_obj_delete(img);
		return NULL;
	}
	if (tile && !id) {
		gui_face_still(tile);
		lv_obj_set_hidden(tile, true);
		lv_obj_set_parent(tile, img);
	}
	lv_obj_remove_style_all(img);
	lv_obj_set_scrollable(img, false);
	lv_obj_set_clickable(img, false);
	return img;
}

/* Where the face page is, and where card i is, in the coordinates of the face page's parent */
static void page_area(lv_obj_t *host, lv_area_t *a)
{
	a->x1 = lv_obj_get_x(host);
	a->y1 = lv_obj_get_y(host);
	a->x2 = a->x1 + lv_obj_get_width(host) - 1;
	a->y2 = a->y1 + lv_obj_get_height(host) - 1;
}

/*
 * Card i's picture, inside its frame: the card's content. A zoom ends or starts there, so that
 * the picture it shows and the card's own are one, and the frame, drawn over the card's picture,
 * stays whole round it.
 */
static void card_area(lv_obj_t *host, size_t i, lv_area_t *a)
{
	lv_area_t p;

	gui_layout(s_pk->box);
	lv_obj_get_coords(lv_obj_get_parent(host), &p);
	lv_obj_get_content_coords(s_pk->card[i], a);
	lv_area_move(a, -p.x1, -p.y1);
}

/*
 * How rounded card i's picture is: the card's corners, round the same centres, its frame (a
 * border) and padding further in
 */
static int32_t card_radius(size_t i)
{
	lv_obj_t *c = s_pk->card[i];

	return LV_MAX(lv_obj_get_style_radius(c, LV_PART_MAIN) -
			      lv_obj_get_style_border_width(c, LV_PART_MAIN) -
			      lv_obj_get_style_pad_left(c, LV_PART_MAIN),
		      0);
}

/* The face is on the whole screen: the face page shows, and the picker goes, with the picture */
static void zoomed_out(void *user, bool completed)
{
	lv_obj_t *host = face_host();

	(void)completed;
	if (s_pk == NULL)
		return;
	LOG_INF("picker: %s on, %u ms after the tap", gui_face_current(),
		(unsigned int)(osal_time_ms() - s_pk->tapped_ms));
	if (host)
		lv_obj_set_hidden(host, false);
	lv_obj_delete(user);
	close_now();
}

/*
 * The face page, with the face in use, zooms up from card i to the whole screen; at once, with no
 * zoom, if there is no picture of it
 */
static void zoom_out(size_t i)
{
	struct picker *pk = s_pk;
	struct tr_run *zoom;
	lv_obj_t *host = face_host();
	lv_obj_t *img;
	lv_area_t from, to;

	if (host == NULL) {
		close_now();
		return;
	}
	/* The visible card already owns the exact first frame. Freeze it
	 * and transfer its buffer lifetime to the animation host. */
	stop_queue();
	drop_cover();
	loop_stop(false);
	img = picture_of(host, s_pk->live[i]);
	if (img)
		s_pk->live[i] = NULL;
	for (size_t k = 0; k < s_pk->n; k++)
		go_still_at(k);
	if (img != NULL) {
		card_area(host, i, &from);
		page_area(host, &to);
		/* Rounded as the card is, small, and square, whole */
		zoom = tr_zoom(img, &from, &to, card_radius(i), 0, zoomed_out, img);
		/* A failed animation allocation completes synchronously and
		 * zoomed_out owns both the image and the picker in that case. */
		if (s_pk != pk || (zoom && !tr_serial(zoom)))
			return;
		if (zoom) {
			pk->zoom = zoom;
			pk->zoom_id = tr_serial(zoom);
			pk->zooming = true;
			LOG_INF("picker: zooming %s up, %u ms after the tap", gui_face_current(),
				(unsigned int)(osal_time_ms() - s_pk->tapped_ms));
			return;
		}
		lv_obj_delete(img);
	}
	lv_obj_set_hidden(host, false);
	close_now();
}

/*
 * Put face i on: built in the face page at once, and kept as the face in use, by the engine
 * (gui_face_put_on()), to zoom up
 */
static void put_on(size_t i)
{
	const char *name = s_pk->faces[i].name;

	/* Not loading, it zooms the face in use back up */
	if (gui_face_put_on(name) != 0)
		LOG_INF("picker: %s does not load", name);
	zoom_out(i);
}

static void scroll_frame(void *owner, int32_t position, bool done)
{
	struct picker *pk = owner;
	if (pk != s_pk)
		return;
	pk->stepping = true;
	lv_obj_scroll_by(pk->strip, lv_obj_get_scroll_x(pk->strip) - position, 0, LV_ANIM_OFF);
	if (pk != s_pk)
		return;
	pk->stepping = false;
	if (done)
		scrolled(NULL);
}

static void card_clicked(lv_event_t *e)
{
	size_t i = (size_t)(uintptr_t)lv_event_get_user_data(e);

	if (s_pk == NULL || s_pk->zooming || i >= s_pk->n ||
	    lv_event_get_current_target(e) != s_pk->card[i])
		return;
	if (i != s_pk->middle) {
		int32_t x = lv_obj_get_scroll_x(s_pk->strip);
		if (!s_pk->scroll.active) {
			scroll_began(NULL);
			gui_motion_set(&s_pk->scroll, x, 0);
		}
		gui_motion_to(&s_pk->scroll, x + off_centre(i), 180, scroll_frame, s_pk);
		return;
	}
	gui_motion_stop(&s_pk->scroll);
	s_pk->tapped_ms = osal_time_ms();
	if (i != s_pk->in_use) {
		if (!s_pk->live[i]) {
			if (s_pk->staging != i)
				stop_queue();
			selection = i;
			s_pk->next = 0;
			s_pk->nqueue = 0;
			enqueue(i);
			step(NULL);
			return;
		}
		put_on(i);
		return;
	}
	/* The face in use: nothing to put on, it zooms back up */
	zoom_out(i);
}

/*
 * After the zoom's last call: the picture, at the end where the card's content is, goes into the
 * card, under its frame, and stays till the card's face is drawn; the cards go live
 */
static void after_zoom_in(void *img)
{
	lv_obj_t *card;
	if (!s_pk || s_pk->arriving != img) {
		lv_obj_delete(img);
		return;
	}
	s_pk->arriving = NULL;
	card = s_pk->card[s_pk->in_use];
	/* Keep the same immutable image until the live card's first frame.
     * No second full-screen allocation and no synchronous resampling. */
	lv_obj_set_parent(img, card);
	lv_obj_set_ignore_layout(img, true);
	lv_obj_set_clickable(img, false);
	lv_obj_set_pos(img, 0, 0);
	lv_obj_set_size(img, lv_obj_get_content_width(card), lv_obj_get_content_height(card));
	s_pk->cover = img;
	s_pk->zooming = false;
	settle(NULL);
}

static void zoomed_in(void *user, bool completed)
{
	(void)completed;
	if (s_pk)
		s_pk->arriving = user;
	if (lv_async_call(after_zoom_in, user) != LV_RESULT_OK)
		after_zoom_in(user);
}

/* The cards and dots, one of each for each face; counted first, for as many as there are */
static int fill(struct picker *pk)
{
	size_t max = gui_faces(NULL, 0);

	if (max == 0)
		return -1;
	pk->faces = lv_malloc_zeroed(max * sizeof(*pk->faces));
	/* The cards, their live faces and their last pictures, in one piece */
	pk->card = lv_malloc_zeroed(3 * max * sizeof(*pk->card));
	if (pk->faces == NULL || pk->card == NULL)
		return -1;
	pk->live = pk->card + max;
	pk->still = pk->live + max;
	pk->n = gui_faces(pk->faces, max);
	card = 0;
	return pk->n > 0 ? 0 : -1;
}

static int add_card(struct picker *pk, size_t i)
{
	const char *current = gui_face_current();
	pk->card[i] = gui_component_create(pk->strip, "face_thumb");
	if (pk->card[i] == NULL)
		return -1;
	lv_obj_set_name(pk->card[i], pk->faces[i].name);
	lv_obj_add_event_cb(pk->card[i], card_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
	if (pk->dots && gui_component_create(pk->dots, "face_dot") == NULL)
		return -1;
	if (strcmp(pk->faces[i].name, current) == 0)
		pk->in_use = i;
	show_last(pk, i);
	return 0;
}

static struct picker *build(lv_obj_t *host)
{
	struct picker *pk = lv_malloc_zeroed(sizeof(*pk));
	lv_obj_t *view;

	if (pk == NULL)
		return NULL;
	pk->box = lv_obj_create(lv_obj_get_parent(host));
	if (!pk->box)
		goto fail;
	lv_obj_remove_style_all(pk->box);
	/*
	 * Opaque, as the page in it is: whatever is under it, the face page hidden, need not be
	 * drawn
	 */
	lv_obj_set_style_bg_color(pk->box, lv_color_black(), LV_PART_MAIN);
	lv_obj_set_style_bg_opa(pk->box, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_scrollable(pk->box, false);
	lv_obj_set_size(pk->box, lv_obj_get_width(host), lv_obj_get_height(host));
	lv_obj_set_pos(pk->box, lv_obj_get_x(host), lv_obj_get_y(host));
	lv_obj_set_hidden(pk->box, true);
	view = gui_component_create(pk->box, "face_picker");
	if (view == NULL)
		goto fail;
	pk->strip = lv_obj_find_by_name(view, "faces");
	pk->title = lv_obj_find_by_name(view, "title");
	pk->dots = lv_obj_find_by_name(view, "dots");
	if (pk->strip == NULL)
		goto fail;
	if (pk->title) {
		pk->title_pic = lv_image_create(view);
		/*
		 * Under the strip, where the label is: the picture is opaque, and reaches past
		 * the label onto the top of the cards' frames
		 */
		lv_obj_move_to_index(pk->title_pic, 0);
		lv_obj_set_ignore_layout(pk->title_pic, true);
		lv_obj_set_hidden(pk->title_pic, true);
		lv_obj_set_clickable(pk->title_pic, false);
		lv_obj_add_event_cb(pk->title_pic, title_deleted, LV_EVENT_DELETE, NULL);
	}
	pk->staging = NO_CARD;
	pk->drawing = NO_CARD;
	if (fill(pk) != 0)
		goto fail;
	ask_for_names(pk);
	return pk;
fail:
	if (pk->box)
		lv_obj_delete(pk->box);
	release_components();
	free_picker(pk);
	return NULL;
}

/* The strip ends with its first and its last card in the middle, where the others stop, too */
static void pad_ends(struct picker *pk)
{
	int32_t side;

	gui_layout(pk->box);
	side = (lv_obj_get_width(pk->strip) - lv_obj_get_width(pk->card[0])) / 2;
	lv_obj_set_style_pad_hor(pk->strip, side, LV_PART_MAIN);
}

static int reveal(void)
{
	lv_obj_t *host = face_host();
	lv_obj_t *img;
	lv_area_t from, to;
	struct picker *pk = building;
	struct tr_run *zoom;

	if (s_pk || !host || !pk)
		return -1;
	building = NULL;
	s_pk = pk;
	img = picture_of(host, NULL);
	lv_obj_add_event_cb(pk->strip, scrolled, LV_EVENT_SCROLL_END, NULL);
	lv_obj_add_event_cb(pk->strip, scroll_began, LV_EVENT_SCROLL_BEGIN, NULL);
	pad_ends(pk);
	gui_layout(pk->box);
	lv_obj_scroll_by(pk->strip, -off_centre(pk->in_use), 0, LV_ANIM_OFF);
	mark(pk->in_use);
	lv_obj_set_hidden(s_pk->box, false);
	lv_obj_set_hidden(host, true);
	loop_start();
	if (img != NULL) {
		page_area(host, &from);
		card_area(host, s_pk->in_use, &to);
		pk->zooming = true;
		zoom = tr_zoom(img, &from, &to, 0, card_radius(pk->in_use), zoomed_in, img);
		if (s_pk != pk || (zoom && !tr_serial(zoom)))
			return 0;
		if (zoom) {
			pk->zoom = zoom;
			pk->zoom_id = tr_serial(zoom);
			return 0;
		}
		pk->zooming = false;
		lv_obj_delete(img);
	}
	settle(NULL);
	return 0;
}

static void prepare_picker(void *arg)
{
	int rc;
	(void)arg;
	if (!opening && !warming)
		return;
	face_check_background(false);
	if (component == sizeof(s_xml) / sizeof(s_xml[0])) {
		lv_obj_t *host = face_host();
		if (!host)
			goto fail;
		if (!captured) {
			rc = gui_capture_step(&capture, host, 96, &preview);
			captured = rc != 0;
		} else if (!building) {
			if (gui_faces_load() < 0)
				goto next;
			if (gui_face_check() < 0)
				goto next;
			building = build(host);
			if (!building)
				goto fail;
			LOG_INF("picker: %u faces", (unsigned int)building->n);
		} else if (card < building->n) {
			if (add_card(building, card++))
				goto fail;
		} else {
			/* The first card to go live, beside the face in use, has its files read */
			if (building->staging == NO_CARD && building->n > 1)
				(void)stage(building, building->in_use + 1 < building->n ?
							      building->in_use + 1 :
							      building->in_use - 1);
			if (!opening)
				return;
			if (reveal())
				goto fail;
			opening = false;
			return;
		}
		goto next;
	}
	rc = gui_preload(s_xml[component], s_xml[component][1]);
	if (rc == GUI_LOAD_FAILED)
		goto fail;
	if (rc == GUI_READY) {
		if (gui_component_register(s_xml[component][0], s_xml[component][1]))
			goto fail;
		component++;
	}
next:
	if (!gui_schedule(prepare_picker, &opening, opening))
		return;
fail:
	LOG_ERR("picker: failed at component %u", component);
	picker_close();
}

void picker_hint(bool active)
{
	if (s_pk || opening || warming == active)
		return;
	if (active && face_host()) {
		warming = true;
		component = 0;
		prepare_picker(NULL);
	} else if (warming) {
		warming = false;
		gui_cancel(&opening);
		release_components();
	}
}

int picker_open(void)
{
	if (opening || s_pk || !face_host() || layer_push(&s_layer))
		return -1;
	face_check_background(false);
	opening = true;
	if (!warming)
		component = 0;
	warming = false;
	gui_cancel(&opening);
	if (gui_schedule(prepare_picker, &opening, true))
		prepare_picker(NULL);
	return opening || s_pk ? 0 : -1;
}

void picker_close(void)
{
	lv_obj_t *host = face_host();

	if (warming)
		picker_hint(false);
	if (opening) {
		gui_cancel(&opening);
		opening = false;
		layer_remove(&s_layer);
		release_components();
		return;
	}
	if (s_pk == NULL)
		return;
	if (s_pk->zoom_id && tr_serial(s_pk->zoom) == s_pk->zoom_id)
		tr_finish(s_pk->zoom);
	if (s_pk == NULL)
		return;
	if (host)
		lv_obj_set_hidden(host, false);
	close_now();
}
