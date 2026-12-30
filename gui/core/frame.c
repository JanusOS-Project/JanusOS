// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The start and the end of a frame. The animations are brought to the moment it is drawn, and
 * functions run once the next one is drawn, in the order they were added. LVGL ends every refresh
 * of the display with LV_EVENT_REFR_READY, whether it had anything to draw or not.
 */
#include "core/core.h"
#include "gui/gui.h"

struct after {
	struct after *next;
	void (*fn)(void *user);
	void *user;
};

static struct after *s_after;
static struct after **s_tail = &s_after;

/* The list is taken first, so that those added from here wait for the frame after */
static void frame_drawn(lv_event_t *e)
{
	struct after *a = s_after;

	LV_UNUSED(e);
	s_after = NULL;
	s_tail = &s_after;
	while (a != NULL) {
		struct after *next = a->next;

		a->fn(a->user);
		lv_free(a);
		a = next;
	}
}

/*
 * LVGL steps its animations on a timer of their own, with the refresh timer's period, and the two
 * drift against each other. A frame then showed a step up to a period old. And a refresh asked for
 * by something off the screen, as a layout is, that came due just before the step found nothing to
 * draw: the step waited a period for the next one, and the panel showed the last frame twice.
 */
static void refresh(lv_timer_t *timer)
{
	lv_anim_refr_now();
	lv_display_refr_timer(timer);
}

void frame_init(lv_display_t *disp)
{
	if (disp == NULL)
		return;
	lv_display_add_event_cb(disp, frame_drawn, LV_EVENT_REFR_READY, NULL);
	/* lv_refr_now() goes past it: that may be called from an animation's own step */
	lv_timer_set_cb(lv_display_get_refr_timer(disp), refresh);
}

int gui_after_frame(void (*fn)(void *user), void *user)
{
	lv_display_t *disp = gui_display();
	struct after *a;

	if (fn == NULL || disp == NULL)
		return -1;
	a = lv_malloc(sizeof(*a));
	if (a == NULL)
		return -1;
	a->next = NULL;
	a->fn = fn;
	a->user = user;
	*s_tail = a;
	s_tail = &a->next;
	/*
	 * The refresh timer pauses itself after each refresh until something changes: with
	 * nothing to draw, it would not come at all. Resumed, it runs when it is due.
	 */
	lv_timer_resume(lv_display_get_refr_timer(disp));
	return 0;
}
