// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Points in a queue for LVGL, see screen/pointer.h. Reported from the panel's thread, read on the
 * gui thread: both take the queue with interrupts locked, for a few loads and stores.
 */
#include "trace/record.h"
#include "trace/ui.h"
#include "trace/usage.h"
#include "screen/pointer.h"

#include "osal/osal.h"

#define LEN CONFIG_JANUS_SCREEN_POINTER_QUEUE_LEN

struct point {
	int32_t x, y;
	bool pressed;
	uint32_t t;
};

struct gui_pointer {
	lv_indev_t *indev;
	int32_t w, h;
	/* Oldest first, from q[head], n of them */
	struct point q[LEN];
	unsigned int head, n;
	/* The point LVGL read last, read again while none waits */
	struct point last;
#ifdef CONFIG_JANUS_USAGE
	/* The finger touches, by the point reported last */
	bool down;
#endif
};

static struct point *at(struct gui_pointer *p, unsigned int i)
{
	return &p->q[(p->head + i) % LEN];
}

/* Whether the i-th point waiting only moves the finger: it touches as the point before it did */
static bool moves(struct gui_pointer *p, unsigned int i)
{
	const struct point *before = i == 0 ? &p->last : at(p, i - 1);

	return at(p, i)->pressed == before->pressed;
}

static void remove_at(struct gui_pointer *p, unsigned int i)
{
	for (; i + 1 < p->n; i++)
		*at(p, i) = *at(p, i + 1);
	p->n--;
}

/*
 * Room for one more, in a full queue. A point that only moves the finger can go without
 * changing when it went down and up: the oldest such goes, as the newest tell best how fast the
 * finger goes. With none, the queue is all downs and ups, more than a finger makes in a few ms:
 * the new point goes if it only moves the finger, or else the newest down and up go together,
 * which leaves the finger as it was before them.
 */
static bool make_room(struct gui_pointer *p, bool pressed)
{
	for (unsigned int i = 0; i < p->n; i++) {
		if (moves(p, i)) {
			remove_at(p, i);
			return true;
		}
	}
	if (pressed == at(p, p->n - 1)->pressed)
		return false;
	p->n -= 2;
	return true;
}

static void (*wake)(lv_indev_t *);

void gui_pointer_wake(void (*notify)(lv_indev_t *))
{
	osal_irq_state_t key = osal_irq_lock();
	wake = notify;
	osal_irq_unlock(key);
}

void gui_pointer_report(struct gui_pointer *p, int32_t x, int32_t y, bool pressed)
{
	struct point pt = {
		.x = LV_CLAMP(0, x, p != NULL ? p->w - 1 : 0),
		.y = LV_CLAMP(0, y, p != NULL ? p->h - 1 : 0),
		.pressed = pressed,
		.t = osal_time_ms(),
	};
	osal_irq_state_t key;
	void (*notify)(lv_indev_t *);

	if (p == NULL)
		return;
	record_touch(pt.x, pt.y, pressed);
#ifdef CONFIG_JANUS_USAGE
	if (pressed && !p->down)
		usage_input();
	p->down = pressed;
#endif
	key = osal_irq_lock();
	notify = p->n ? NULL : wake;
	if (p->n < LEN || make_room(p, pressed))
		*at(p, p->n++) = pt;
	osal_irq_unlock(key);
	if (notify)
		notify(p->indev);
}

/* One point at a time, the oldest; LVGL reads on while continue_reading is set */
static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	struct gui_pointer *p = lv_indev_get_driver_data(indev);
	osal_irq_state_t key = osal_irq_lock();

	bool received = p->n > 0;
#ifdef CONFIG_JANUS_GUI_PROFILE
	bool down = p->last.pressed;
#endif

	if (received) {
		p->last = *at(p, 0);
		p->head = (p->head + 1) % LEN;
		p->n--;
	}
	data->continue_reading = p->n > 0;
	osal_irq_unlock(key);
#ifdef CONFIG_JANUS_GUI_PROFILE
	if (received)
		ui_trace_input(osal_time_ms() - p->last.t);
	/* A finger that lifts asks for something */
	if (received && down && !p->last.pressed)
		ui_trace_ask(osal_time_ms() - p->last.t);
#endif
	data->point.x = p->last.x;
	data->point.y = p->last.y;
	data->state = p->last.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
	data->timestamp = p->last.t;
}

struct gui_pointer *gui_pointer_create(lv_display_t *disp)
{
	struct gui_pointer *p;

	if (disp == NULL)
		return NULL;
	p = lv_malloc_zeroed(sizeof(*p));
	if (p == NULL)
		return NULL;
	p->w = lv_display_get_horizontal_resolution(disp);
	p->h = lv_display_get_vertical_resolution(disp);
	p->indev = lv_indev_create();
	if (p->indev == NULL) {
		lv_free(p);
		return NULL;
	}
	lv_indev_set_type(p->indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_display(p->indev, disp);
	lv_indev_set_driver_data(p->indev, p);
	lv_indev_set_read_cb(p->indev, read_cb);
	return p;
}

lv_indev_t *gui_pointer_indev(struct gui_pointer *p)
{
	return p->indev;
}
