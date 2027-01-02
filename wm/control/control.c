// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The control center over whatever is on the screen (docs/architecture/control-center.md).
 *
 * It has a screen of LVGL's to itself, so that everything under it stays as it is. That one is
 * loaded in the place of the pages' (layer_screen()) while the center is open, and comes and goes
 * over it as a sheet (tr_sheet()). What a press has to do before that moves is done in steps of the
 * GUI's: a picture of the pages, that picture made soft for the ground, and the stills of both
 * screens. The center's pages are boxes on its screen, each with the ground of its own behind what
 * it shows, so that one can slide over the other.
 *
 * A finger that draws it up does not wait for all of that. The pages have their picture for a swipe
 * already, and it is made soft at an eighth of its size. What is left, the ground at its full size
 * and the center on it, is made from the top down as far as the sheet has come up (sheet.c): what
 * draws a part of a page has that part of the ground made first.
 */
#include "control.h"

#include "../layer/input.h"
#include "../overlay/alert.h"
#include "../overlay/battery.h"
#include "../overlay/notice.h"
#include "../overlay/phone.h"
#include "datacenter/topics/system.h"
#include "gui/blur.h"
#include "gui/compositor.h"
#include "gui/crown.h"
#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/measure.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "gui/still.h"
#include "gui/text.h"
#include "gui/transition.h"
#include "osal/log.h"
#include "osal/mem.h"
#include "osal/time.h"
#include "resources/path.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* The rows of a picture drawn in one step, some 4 ms on the watch */
#define BAND_ROWS 96
/* The center's, which have their part of the ground made as well */
#define CENTER_ROWS 48
/* The corners of the center on its way, those of the panel, behind which they go */
#define RADIUS 64
/* An application that is to be opened behind the center is waited for so long at most. In a
 * language with many characters its page has taken the watch 1.5 s */
#define LAUNCH_MS 3000

/* The ground: soft, half as light, with stronger colours */
static const struct gui_blur_look ground_look = { .radius = 22, .light = 128, .colour = 346 };

enum phase {
	CLOSED,
	/* The side key is down, and its press may come, or a finger is at the lower edge of the
	 * watch face and may go up: the steps before the last go on, unseen */
	AHEAD,
	/* Pressed for, and not in sight yet: the layer is there, the steps go on */
	PREPARING,
	/* On its way, up or down, or held by a finger */
	MOVING,
	OPEN,
	/* To go down as soon as what is under it has its picture */
	LEAVING,
	/* As that, once an application whose page is there is open. The layer is gone already */
	LAUNCHING,
};

enum step {
	STEP_BUILD,
	STEP_CAPTURE,
	STEP_BLUR,
	/* Enough for a finger, and where the steps for one end: the sheet draws the rest */
	STEP_SCREEN,
	STEP_UNDER,
};

static const struct control_page *const pages[] = { &control_home, &control_quiet,
						    &control_brightness, &control_light };

#define PAGES DC_ARRAY_SIZE(pages)

/* A page that is built: its box on the screen and what is in it */
static struct built {
	lv_obj_t *box;
	/* Of which files, and in which language. One that could not be built is not tried again
	 * before either has changed, or a press asks for it: what it lacked may be there by then */
	unsigned int revision, language;
	bool failed;
	/* Between show() and hide() */
	bool shown;
} built[PAGES];

static enum phase phase;
static enum step step;
static lv_obj_t *screen;
static lv_draw_buf_t ground;
/* It can be drawn: its rows are made as they are, if they are not there yet */
static bool ground_ready;
static struct gui_capture_job capture;
static gui_surface_t picture;
static struct gui_blur_job blur;
static struct tr_run *run;
/* The page over the buttons, or 0, and one that is to come or has just been left while it slides */
static unsigned int page, coming;
static bool slides;
/* An application that is to be opened: its page is built while the center is OPEN */
static const char *app;
/* What was on top as the key went down */
static const struct layer *over;
/* It is a finger, not the key, that the center is AHEAD for; one that has begun to go up, and waits
 * for it; and one that has it, on its way up */
static bool finger, wanted, held;
static uint32_t asked;
/* Bands drawn of one picture, and pictures that are done. What never stops changing is not waited
 * for */
static unsigned int bands, drawn;
#define MOST_BANDS 24
static bool building;

static void advance(void *unused);
static void moved(void *user, bool completed);
static bool goes(void);
static void dark(void);
static void ready(bool down);

/* From the key down to the first frame of the sheet nothing on the pages' screen moves: each frame
 * of it would have to be drawn into the pictures as well, and each step would wait for one */
static void enter(enum phase to)
{
	phase = to;
	gui_motion_hold(to == AHEAD || to == PREPARING || to == LEAVING);
}

/* ---------------------------------------------------------------- pages */

static unsigned int language(void)
{
	lv_subject_t *changes = gui_language_changes();

	return changes ? (unsigned int)lv_subject_get_int(changes) : 0;
}

/* Whether it is there, or cannot be, as the files and the language are now */
static bool current(const struct built *b)
{
	return (b->box || b->failed) && b->revision == resource_revision() &&
	       b->language == language();
}

static void hide(unsigned int i)
{
	if (!built[i].shown)
		return;
	built[i].shown = false;
	pages[i]->hide();
}

static int show(unsigned int i)
{
	hide(i);
	if (pages[i]->show())
		return -1;
	built[i].shown = true;
	return 0;
}

static void drop(unsigned int i)
{
	struct built *b = &built[i];

	hide(i);
	gui_preload_release(b);
	if (b->box)
		lv_obj_delete(b->box);
	b->box = NULL;
	gui_component_release(pages[i]->name);
}

static bool make_screen(void)
{
	if (screen)
		return true;
	screen = lv_obj_create(NULL);
	if (!screen)
		return false;
	lv_obj_remove_style_all(screen);
	lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(screen, false);
	return true;
}

/* A part of a page is about to be drawn: the ground is made as far down as that goes */
static void ground_wanted(lv_event_t *e)
{
	if (!ground_ready || !gui_blur_soft(&blur))
		return;
	(void)gui_blur_rows(&blur, gui_rows_drawn(e));
	lv_draw_buf_flush_cache(&ground, NULL);
}

static void set_ground(lv_obj_t *box)
{
	/* Without memory for one the ground is dark all over */
	lv_obj_set_style_bg_image_src(box, ground_ready ? &ground : NULL, 0);
}

/* A step of building a page: 1 once it is there, 0 for more, -1 if it cannot be */
static int build(unsigned int i)
{
	struct built *b = &built[i];
	lv_obj_t *view;
	int rc;

	if (current(b))
		return b->box ? 1 : -1;
	if (b->box)
		drop(i);
	b->failed = false;
	rc = gui_preload(b, pages[i]->xml);
	if (rc == GUI_READY)
		rc = gui_component_prepare(pages[i]->name, pages[i]->xml);
	else if (rc != GUI_LOAD_FAILED)
		rc = 0;
	if (rc == 0)
		return 0;
	b->revision = resource_revision();
	b->language = language();
	b->box = rc > 0 && make_screen() ? lv_obj_create(screen) : NULL;
	if (!b->box)
		goto fail;
	lv_obj_remove_style_all(b->box);
	lv_obj_set_size(b->box, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(b->box, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(b->box, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(b->box, false);
	lv_obj_set_hidden(b->box, i != 0);
	set_ground(b->box);
	if (!lv_obj_add_event_cb(b->box, ground_wanted, LV_EVENT_DRAW_MAIN_BEGIN, NULL))
		goto fail;
	view = gui_component_take(b->box, pages[i]->name, pages[i]->xml);
	if (!view || pages[i]->built(view))
		goto fail;
	gui_preload_release(b);
	gui_layout(b->box);
	return 1;
fail:
	LOG_WRN("control: no page %s", pages[i]->name);
	drop(i);
	b->failed = true;
	return -1;
}

/* Another panel of the system's is being built: there is one tree at a time that is */
static bool others_build(void)
{
	return power_preparing() || battery_active() || phone_panel_active() || alert_active();
}

/* While nothing else goes on, the pages for the presses to come */
static void build_ahead(void *unused)
{
	(void)unused;
	building = false;
	if (phase != CLOSED || others_build())
		return;
	for (unsigned int i = 0; i < PAGES; i++) {
		if (current(&built[i]))
			continue;
		(void)build(i);
		building = gui_defer(build_ahead, built) == 0;
		return;
	}
}

void control_poll(void)
{
	/* The light has the screen for itself. A question from outside would never come up, and is
	 * over after a time */
	if (page && pages[page]->lit && phone_panel_wanted())
		control_back();
	if (building || phase != CLOSED || others_build() || layer_modal())
		return;
	for (unsigned int i = 0; i < PAGES; i++) {
		if (!current(&built[i])) {
			building = gui_defer(build_ahead, built) == 0;
			return;
		}
	}
}

/* ---------------------------------------------------------------- layers */

static struct tr_run *pull(const struct gesture *g, void *user);
static struct tr_run *swipe(const struct gesture *g, void *user);
static bool input(const struct layer *layer, const struct wm_input *ev);
static bool page_input(const struct layer *layer, const struct wm_input *ev);
static void expect(void);

static const struct layer_rule rules[] = {
	{ GESTURE_DOWN, LAYER_ANY_EDGE, pull, NULL, "close", true },
};

static const struct layer_rule page_rules[] = {
	{ GESTURE_RIGHT, GESTURE_EDGE_LEFT, swipe, NULL, "back", true },
};

static const struct layer layer = { .name = "control",
				    .rules = rules,
				    .nrules = DC_ARRAY_SIZE(rules),
				    .input = input,
				    .dark = dark };

/* That of the page over the buttons, by its name */
static struct layer page_layer = { .rules = page_rules,
				   .nrules = DC_ARRAY_SIZE(page_rules),
				   .input = page_input };

/* ---------------------------------------------------------------- opening and closing */

bool control_shown(void)
{
	return phase == OPEN && !slides && !coming && !app;
}

bool control_takes(void)
{
	if (phase == MOVING ? !goes() : phase == OPEN && slides)
		tr_settle(run);
	return control_shown();
}

/* The pictures that a motion from here could need, those needed first at the front */
static void expect(void)
{
	lv_obj_t *all[3];
	unsigned int n = 0;

	if (page) {
		all[n++] = built[page].box;
		all[n++] = built[0].box;
	} else {
		all[n++] = screen;
	}
	all[n++] = layer_screen();
	gui_still_pages(all, n);
}

/* The ground needs the pages' picture no more. It is their still, which the sheet takes only if it
 * is shared with no one */
static void put_picture(void)
{
	gui_surface_put(picture);
	picture = 0;
}

static void drop_ground(void)
{
	void *pixels = ground.data;

	gui_blur_cancel(&blur);
	gui_capture_cancel(&capture);
	put_picture();
	ground_ready = false;
	for (unsigned int i = 0; i < PAGES; i++) {
		if (built[i].box)
			set_ground(built[i].box);
	}
	lv_image_cache_drop(&ground);
	ground = (lv_draw_buf_t){ 0 };
	osal_free(pixels);
}

/* No application is waited for any more */
static void forget_app(void)
{
	if (!app)
		return;
	app = NULL;
	nav_ahead_end();
	control_lit(false, false);
}

/* Nothing of the center is to be seen any more, and the pages' screen is loaded */
static void closed(void)
{
	lv_obj_t *list = built[0].box ? lv_obj_find_by_name(built[0].box, "list") : NULL;

	gui_cancel(&step);
	enter(CLOSED);
	run = NULL;
	forget_app();
	control_lit(false, false);
	slides = false;
	coming = 0;
	for (unsigned int i = 0; i < PAGES; i++) {
		hide(i);
		if (built[i].box)
			lv_obj_set_hidden(built[i].box, i != 0);
	}
	page = 0;
	if (list)
		lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
	drop_ground();
	/* Whoever is under it says what it needs the pictures for */
	gui_still_pages(NULL, 0);
	layer_remove(&page_layer);
	layer_remove(&layer);
	LOG_INF("control center closed");
}

/* The end of a motion; user is not NULL for one up */
static void moved(void *user, bool completed)
{
	run = NULL;
	if ((user != NULL) != completed) {
		closed();
		return;
	}
	enter(OPEN);
	/* It may have been turned back on its way down to an application */
	control_lit(false, false);
	expect();
}

static struct tr_run *move(bool up, unsigned int flags)
{
	struct tr_run *r;

	enter(MOVING);
	held = up && flags & TR_DRAG;
	r = tr_sheet(screen, layer_screen(), up, RADIUS, flags, moved, up ? &phase : NULL);
	/* It may be over by now */
	run = phase == MOVING ? r : NULL;
	if (run && !(flags & TR_DRAG))
		gesture_finish_on_press(run);
	return run;
}

/* Go on to that, with nothing drawn for it yet */
static void begin(enum phase to)
{
	enter(to);
	bands = drawn = 0;
}

/* Draw a band of the stills of a screen or a page and of another one, or NULL. False once both are
 * done, or cannot be. The one that is done is not looked at again: with little memory the other
 * takes its place, and the motion draws it anew */
static bool draws(lv_obj_t *what, lv_obj_t *other)
{
	lv_obj_t *const all[] = { what, other };

	for (; drawn < DC_ARRAY_SIZE(all); drawn++, bands = 0) {
		unsigned int rows = all[drawn] == screen && gui_blur_soft(&blur) ? CENTER_ROWS :
										   BAND_ROWS;

		if (all[drawn] && gui_still_step(all[drawn], rows) == 0 && ++bands < MOST_BANDS)
			return true;
	}
	drawn = 0;
	return false;
}

/* Whether what the center would cover is on its way somewhere */
static bool moving(void)
{
	return launcher_animating() || tr_busy();
}

/* Whether the center is on its way down, by itself or let go of. Under a finger that draws it up
 * the pages' screen is loaded, too, until that lets go */
static bool goes(void)
{
	return phase == MOVING && lv_screen_active() != screen && !(held && gesture_down());
}

/* It does not open, or what it is at cannot go on */
static void give_up(void)
{
	LOG_INF("control center given up");
	dark();
}

static void go_on(void)
{
	if (gui_schedule(advance, &step, true))
		give_up();
}

/* Make the ground of the pages' picture. False without memory for it */
static bool begin_ground(void)
{
	const lv_draw_buf_t *from = gui_surface_image(picture);
	uint32_t w, h, stride;
	void *pixels;

	if (!from)
		return false;
	w = from->header.w;
	h = from->header.h;
	stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
	pixels = osal_malloc_aligned(LV_MAX(32, LV_DRAW_BUF_ALIGN), stride * h);
	if (!pixels)
		return false;
	if (lv_draw_buf_init(&ground, w, h, LV_COLOR_FORMAT_RGB565, stride, pixels, stride * h) !=
	    LV_RESULT_OK) {
		ground = (lv_draw_buf_t){ 0 };
		osal_free(pixels);
		return false;
	}
	return gui_blur_start(&blur, from, &ground, &ground_look) == 0;
}

/* One step on the way to the first frame. A step that something is missing for is left out: the
 * center opens without a ground, or without a motion */
static void prepare(void)
{
	int rc;

	switch (step) {
	case STEP_BUILD:
		/* One that is there or on its way comes first, and then has the screen */
		if (!current(&built[0]) && others_build())
			break;
		rc = build(0);
		if (rc < 0 || (rc && show(0))) {
			give_up();
			return;
		}
		if (rc)
			step = STEP_CAPTURE;
		break;
	case STEP_CAPTURE:
		/* Drawn once, for the sheet to move over it as well */
		if (draws(layer_screen(), NULL))
			break;
		rc = gui_capture_step(&capture, layer_screen(), BAND_ROWS, &picture);
		if (rc == 0)
			break;
		step = rc > 0 && begin_ground() ? STEP_BLUR : STEP_SCREEN;
		if (step == STEP_SCREEN)
			put_picture();
		break;
	case STEP_BLUR:
		rc = gui_blur_step(&blur);
		if (rc == 0 && !gui_blur_soft(&blur))
			break;
		ground_ready = rc >= 0;
		for (unsigned int i = 0; i < PAGES; i++) {
			if (built[i].box)
				set_ground(built[i].box);
		}
		gui_still_changed(screen);
		put_picture();
		step = STEP_SCREEN;
		break;
	case STEP_SCREEN:
		if (!draws(screen, NULL))
			step = STEP_UNDER;
		break;
	default:
		if (draws(layer_screen(), NULL))
			break;
		LOG_INF("control center opens after %u ms", (unsigned)(osal_time_ms() - asked));
		(void)move(true, 0);
		return;
	}
	go_on();
}

/* The pages' screen as it is now, then the center's, and the center goes */
static void leave(void)
{
	if (draws(layer_screen(), screen)) {
		go_on();
		return;
	}
	(void)move(false, 0);
}

static bool late(void)
{
	return osal_time_ms() - asked >= LAUNCH_MS;
}

/* It does not open, and all is as it was before the tap */
static void refuse_app(void)
{
	LOG_WRN("control: %s does not open: %u ms", app, (unsigned)(osal_time_ms() - asked));
	forget_app();
	notice_show("@control.failed");
}

static void launch(void)
{
	int rc = nav_menu_launch(app);

	if (rc == 0 && !late()) {
		go_on();
		return;
	}
	if (rc == 0)
		(void)nav_menu_launch(NULL);
	/* The sheet has its layer again, on top of what has been opened */
	if (layer_push(&layer)) {
		dark();
		return;
	}
	if (rc <= 0) {
		enter(OPEN);
		refuse_app();
		expect();
		return;
	}
	LOG_INF("control: %s opens after %u ms", app, (unsigned)(osal_time_ms() - asked));
	forget_app();
	control_lit(true, false);
	begin(LEAVING);
	go_on();
}

/* The page of the application is built first, so that nothing under the center is touched for one
 * that does not come */
static void make_app(void)
{
	int rc;

	/* What came over the center is for the user to answer first */
	if (layer_top() != &layer) {
		forget_app();
		return;
	}
	rc = others_build() ? 0 : nav_ahead(app);
	if (rc == 0 && !late()) {
		go_on();
		return;
	}
	if (rc <= 0) {
		refuse_app();
		return;
	}
	/* What is under it is to be itself again, to open the application */
	begin(LAUNCHING);
	layer_remove(&layer);
	launch();
}

static int slide(unsigned int to, unsigned int flags);

static void advance(void *unused)
{
	(void)unused;
	if (phase == AHEAD && finger && (moving() || layer_top() != over)) {
		/* That is where the finger, or the crown, went instead */
		ready(false);
	} else if (phase == AHEAD) {
		if (step < (finger ? STEP_SCREEN : STEP_UNDER)) {
			prepare();
			return;
		}
		if (wanted && draws(layer_screen(), NULL)) {
			go_on();
			return;
		}
		if (wanted) {
			wanted = false;
			gesture_retry();
		}
		/* All is ready: while the key is still held, or the finger there, what moves on the
		 * pages goes on */
		if (phase == AHEAD && !wanted)
			gui_motion_hold(false);
	} else if (phase == PREPARING && layer_top() != &layer) {
		/* What came over the center is for the user to answer first */
		give_up();
	} else if (phase == PREPARING) {
		prepare();
	} else if (phase == LEAVING) {
		leave();
	} else if (phase == LAUNCHING) {
		launch();
	} else if (phase == OPEN && app) {
		make_app();
	} else if (phase == OPEN && coming) {
		unsigned int next = coming;
		int rc;

		if (!current(&built[next]) && others_build()) {
			coming = 0;
			return;
		}
		rc = build(next);
		if (rc > 0 && !built[next].shown && show(next))
			rc = -1;
		if (rc < 0) {
			hide(next);
			coming = 0;
			notice_show("@control.failed");
			return;
		}
		if (rc == 0 || draws(built[next].box, built[0].box)) {
			go_on();
			return;
		}
		(void)slide(next, 0);
	}
}

/* The steps before the last begin, unseen. What moves is not what the ground will be of */
static void begin_ahead(bool by_finger)
{
	if (phase != CLOSED || others_build() || moving())
		return;
	finger = by_finger;
	wanted = false;
	over = layer_top();
	begin(AHEAD);
	step = STEP_BUILD;
	built[0].failed = false;
	go_on();
}

/* The key is down, or up without a press that opened the center */
static void ready(bool down)
{
	if (down) {
		/* It has what a finger had begun. Else that is about to move something */
		finger = false;
		if (!gui_pressed())
			begin_ahead(false);
	} else if (phase == AHEAD) {
		gui_cancel(&step);
		enter(CLOSED);
		hide(0);
		drop_ground();
	}
}

/* A finger is at the lower edge of the watch face, or that is over */
static void near(bool down)
{
	if (down) {
		begin_ahead(true);
		return;
	}
	wanted = false;
	if (finger)
		ready(false);
	finger = false;
}

/* Whether the pages have their picture as they are now. They had it a moment ago, and what has
 * changed since, as a second hand, is drawn at once: the finger is on its way already */
static bool under_ready(void)
{
	for (int i = 0; i < 4; i++) {
		if (!draws(layer_screen(), NULL))
			return true;
	}
	return false;
}

/* It goes up, and the center with it, as soon as that is ready */
static struct tr_run *rise(const struct gesture *g)
{
	struct tr_run *r;

	if (phase == CLOSED && g->again)
		/* It could not be made ready */
		return GESTURE_TAKEN;
	if (phase == CLOSED && !g->trial && moving()) {
		launcher_settle();
		(void)pm_settle();
		tr_finish_all();
	}
	begin_ahead(true);
	if (phase != AHEAD)
		return NULL;
	if (step < STEP_SCREEN || !under_ready()) {
		/* What moves on the face holds still for its picture */
		enter(AHEAD);
		wanted = true;
		go_on();
		return GESTURE_LATER;
	}
	if (layer_push(&layer)) {
		ready(false);
		return NULL;
	}
	gui_cancel(&step);
	LOG_INF("control center follows the finger");
	r = move(true, TR_DRAG);
	return r ? r : GESTURE_TAKEN;
}

static bool open(void)
{
	if (phase != CLOSED && phase != AHEAD)
		return true;
	if (phase == AHEAD && (moving() || layer_top() != over))
		ready(false);
	/* What moves is where it was going, and a finger that is down is the page's: what has been
	 * made ready for it is the key's */
	finger = false;
	gesture_cancel_contact();
	launcher_settle();
	(void)pm_settle();
	tr_finish_all();
	if (layer_push(&layer)) {
		ready(false);
		return false;
	}
	asked = osal_time_ms();
	if (phase == AHEAD) {
		enter(PREPARING);
		gui_cancel(&step);
	} else {
		begin(PREPARING);
		step = STEP_BUILD;
		built[0].failed = false;
	}
	advance(NULL);
	return true;
}

/* Close it, whatever it is at. The page over the buttons goes with it */
static void begin_close(void)
{
	switch (phase) {
	case PREPARING:
		give_up();
		break;
	case OPEN:
		tr_finish_all();
		coming = 0;
		forget_app();
		gui_cancel(&step);
		begin(LEAVING);
		leave();
		break;
	case MOVING:
		if (!goes())
			(void)move(false, 0);
		break;
	default:
		break;
	}
}

/* At once, as there is nothing to see */
static void dark(void)
{
	ready(false);
	if (phase == CLOSED)
		return;
	if (phase == LAUNCHING)
		(void)nav_menu_launch(NULL);
	tr_finish_all();
	if (phase == CLOSED)
		return;
	if (lv_screen_active() == screen) {
		gui_still_quiet(true);
		lv_screen_load(layer_screen());
		gui_still_quiet(false);
	}
	closed();
}

void control_launch(const char *name)
{
	if (!control_shown())
		return;
	app = name;
	asked = osal_time_ms();
	control_lit(true, true);
	go_on();
}

/* A finger pulls the center down, once its buttons are at their beginning */
static struct tr_run *pull(const struct gesture *g, void *user)
{
	lv_obj_t *list = lv_obj_find_by_name(built[0].box, "list");

	(void)g;
	(void)user;
	if (page || (list && lv_obj_get_scroll_y(list) > 0))
		return NULL;
	/* A way out, also while an application is waited for */
	if (phase == OPEN)
		forget_app();
	if (!control_shown())
		return NULL;
	return move(false, TR_DRAG);
}

static bool input(const struct layer *l, const struct wm_input *ev)
{
	(void)l;
	if (goes()) {
		/* The side key has it come back. Anything else is for what is seen under it, which
		 * is there already */
		if (ev->kind == WM_INPUT_SIDE_PRESS) {
			(void)move(true, 0);
			return true;
		}
		tr_settle(run);
		return layer_top() != &layer && layer_input(ev);
	}
	if (ev->kind == WM_INPUT_SIDE_PRESS && phase == MOVING && held && gesture_down()) {
		/* The key opens it, as ever: it goes on by itself */
		(void)move(true, 0);
		return true;
	}
	if (wm_input_press(ev)) {
		begin_close();
		return true;
	}
	if (control_shown())
		(void)gui_crown_turn(lv_obj_get_child(built[0].box, 0), ev->steps, ev->phases);
	return true;
}

/* ---------------------------------------------------------------- the pages over the buttons */

static void slid(void *user, bool completed)
{
	unsigned int to = (unsigned int)(uintptr_t)user;

	slides = false;
	run = NULL;
	if (!completed)
		to = page;
	if (to != page) {
		if (page) {
			hide(page);
			layer_remove(&page_layer);
		}
		page = to;
	}
	/* That page would have the crown and the way back from here on */
	if (page && layer_top() == &layer) {
		page_layer.name = pages[page]->name;
		page_layer.keep_visible = pages[page]->lit;
		(void)layer_push(&page_layer);
	}
	expect();
}

/* Slide to a page, or with 0 to the buttons */
static int slide(unsigned int to, unsigned int flags)
{
	lv_obj_t *in = built[to].box, *out = built[page].box;

	coming = 0;
	slides = true;
	run = tr_start(in, out, to ? TR_FROM_RIGHT : TR_FROM_LEFT, flags, slid,
		       (void *)(uintptr_t)to);
	if (!slides)
		run = NULL;
	else if (!run)
		slides = false;
	else if (!(flags & TR_DRAG))
		gesture_finish_on_press(run);
	return run || page == to ? 0 : -1;
}

void control_go(const struct control_page *to)
{
	unsigned int i = 1;

	while (i < PAGES && pages[i] != to)
		i++;
	if (i == PAGES || !control_shown() || page)
		return;
	coming = i;
	built[i].failed = false;
	begin(OPEN);
	go_on();
}

void control_back(void)
{
	if (phase != OPEN || !page || slides)
		return;
	/* The light is out with the press, not once the page has gone */
	if (pages[page]->lit)
		hide(page);
	(void)slide(0, 0);
}

static struct tr_run *swipe(const struct gesture *g, void *user)
{
	(void)g;
	(void)user;
	if (!control_shown() || !page || slide(0, TR_DRAG))
		return NULL;
	return run;
}

static bool page_input(const struct layer *l, const struct wm_input *ev)
{
	bool lit = pages[page]->lit;

	(void)l;
	if (goes())
		return input(&layer, ev);
	if (ev->kind == WM_INPUT_CROWN_PRESS || (lit && ev->kind == WM_INPUT_SIDE_PRESS))
		control_back();
	else if (ev->kind == WM_INPUT_SIDE_PRESS)
		begin_close();
	else if (control_shown())
		(void)gui_crown_turn(lv_obj_get_child(built[page].box, 0), ev->steps, ev->phases);
	return true;
}

/* ---------------------------------------------------------------- */

/* A layer hears of the dark by itself. While an application opens there is none of the center's */
static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_system_screen *now = payload;

	(void)topic;
	(void)user;
	if (now->state != DC_SCREEN_ON)
		dark();
}

void control_start(void)
{
	static const struct wm_side_ops ops = { open, ready };
	static const struct nav_rise_ops from_below = { near, rise };

	wm_side_register(&ops);
	nav_rise_register(&from_below);
	if (!dc_subscribe(&dc_system_screen, gui_dc_exec(), screen_changed, NULL))
		LOG_WRN("control: cannot follow the screen");
}
