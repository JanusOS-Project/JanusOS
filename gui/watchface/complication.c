// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Complications: the things a watch face's data slots can show, and the elements that show
 * them.
 *
 * A thing (heart rate, battery, the date...) is data only: its icon, the template of its value,
 * that of a note beside it, and its amount, where a value is between a low and a high end, the
 * high end a number or another field. How it looks on a face, its colour among them, is the face's
 * own: its [thing.<id>] of face.txt, which watchface.c reads (struct wf_look). So is how large a
 * slot is: it shows what the face puts into it (docs/guides/creating-a-watchface.md).
 *
 * A thing without data, as steps where nothing counts them, shows a dash, its name as the
 * note, and an empty amount.
 *
 * Elements for face.xml:
 *
 *   Complication slot="N"     a label with what slot N shows, or thing="ID" for a fixed
 *                                   thing; its value, or with show="icon" its icon, or with
 *                                   show="note" its note, its name if it has none
 *       color="thing"               in the colour the face gives the thing, which may change
 *                                   with the value (color.below.N) and with charging
 *       color="0xRRGGBB"            in this colour, whatever the thing; without color, the
 *                                   label's own
 *       fullColor="..."             with color, and like it: while the thing's amount is full
 *   Ring slot="N"             the thing's amount as a ring, filling the element's content box;
 *                                   thing="ID" for a fixed thing; color and fullColor as above,
 *                                   "thing" if color is left out
 *       ringWidth="W"              its width; it lies on a track of colour track="C" at
 *       track="C" trackOpacity="O"     opacity trackOpacity="O"
 *       ringsWidth="W"             with several rings, their width, ringGap="G" apart, each
 *       ringGap="G"                on its own colour at track_opa (no thing has several yet)
 *   Bar slot="N"              the same amount as a line with round ends along the content box,
 *                                   from the left; the attributes of Ring but its widths
 *
 * Sizes and colours left out are the defaults below, never a theme's: a face looks the same
 * under any theme.
 *
 * The topics behind a thing are published far more often than what an element shows of them
 * changes: it is drawn again only for that.
 *
 * All of it runs on the gui thread.
 */
#include "watchface/watchface.h"

#include "datacenter/topics/power.h"
#include "loader/loader.h"
#include "gui/text.h"

#include <stdlib.h>
#include <string.h>

#define MAX_RINGS 3
/* Subjects an element watches at once: each ring's value and high end, known, and charging */
#define MAX_OBS (2 * MAX_RINGS + 2)
/* What an amount is full of, to compare it by: a ring's degrees */
#define FULL 360

#define DEF_RING_W    8
#define DEF_RINGS_W   10
#define DEF_RING_GAP  2
#define DEF_TRACK     0x383838
#define DEF_TRACK_OPA 64

struct ring {
	/* The value, a subject's name; NULL for a track only */
	const char *subject;
	/* Empty at min, full at max, or at the value of max_subject when there is one */
	int32_t min, max;
	const char *max_subject;
};

struct thing {
	const char *id;
	/* Its name in lists, a template */
	const char *name;
	/* Its icon; "" for none */
	const char *icon;
	/* Or its icon picked by its value and power/battery.charging: the battery's */
	const char *(*glyph)(int32_t value, int32_t charge);
	/* Its value, a template; NULL for none */
	const char *text;
	/* Its note, a template; NULL for its name. And while the first ring is full, if another */
	const char *note, *note_full;
	/* A subject that is 0 while there is no data; NULL if there always is */
	const char *known;
	struct ring ring[MAX_RINGS];
	size_t nring;
};

static const char *battery_glyph(int32_t value, int32_t charge);

/* In the order the editor will list them, "none" last. Code points of the icon font. */
static const struct thing s_things[] = {
	{
		.id = "date",
		.name = "@slot.date",
		.icon = "\uEBCC", /* calendar_month */
		.text = "@slot.date.value",
		/* A track and nothing on it: a date is no amount */
		.ring = { { NULL, 0, 0, NULL } },
		.nring = 1,
	},
	{
		/* 40 to 140 bpm, as the heart rate charts span */
		.id = "hr",
		.name = "@slot.hr",
		.icon = "\uE87D", /* favorite */
		.text = "@slot.hr.value",
		.known = "health/hr.bpm",
		.ring = { { "health/hr.bpm", 40, 140, NULL } },
		.nring = 1,
	},
	{
		.id = "steps",
		.name = "@slot.steps",
		.icon = "\uE536", /* directions_walk */
		.text = "@slot.steps.value",
		.note = "@slot.steps.note",
		.note_full = "@slot.steps.full",
		/* Published with the goal, from when there is something that counts */
		.known = "health/steps.goal",
		.ring = { { "health/steps.steps", 0, 0, "health/steps.goal" } },
		.nring = 1,
	},
	{
		.id = "battery",
		.name = "@slot.battery",
		.icon = "\uE1A4", /* battery_full */
		.glyph = battery_glyph,
		.text = "@slot.battery.value",
		.known = "power/battery.millivolts",
		.ring = { { "power/battery.percent", 0, 100, NULL } },
		.nring = 1,
	},
	{
		.id = "none",
		.name = "@slot.none",
		.icon = "",
	},
};

#define NTHINGS (sizeof(s_things) / sizeof(s_things[0]))

_Static_assert(NTHINGS <= WF_MAX_THINGS, "watchface.c keeps a look for each thing");

enum comp_kind {
	COMP_TEXT,
	COMP_ICON,
	COMP_NOTE,
	COMP_RING,
	COMP_BAR,
};

enum comp_color {
	/* The label's own: no color attribute on Complication */
	COLOR_OWN,
	/* The face's for the thing: color="thing" */
	COLOR_THING,
	/* color="0xRRGGBB" */
	COLOR_FIXED,
};

/* What a Complication, Ring or Bar keeps, in its user data, freed with it */
struct comp {
	/* The slot it shows, or -1 for the fixed thing, or -1 for neither yet */
	int8_t slot;
	int8_t fixed;
	/* The face it is part of, whose slots and colours it shows: watchface_building() */
	int8_t face;
	uint8_t kind;
	uint8_t color_mode;
	lv_color_t color;
	/* fullColor, COLOR_OWN if there is none */
	uint8_t full_mode;
	lv_color_t full_color;
	/* The template a label is bound to */
	const char *text;
	/* What a ring or bar was last asked to draw */
	int32_t fill[MAX_RINGS];
	lv_color_t drawn;
	int32_t ring_w, rings_w, gap;
	lv_color_t track;
	lv_opa_t track_opa;
	/* Observers of the thing shown now, removed when another is shown */
	lv_observer_t *obs[MAX_OBS];
	size_t nobs;
};

static void comp_bind(lv_obj_t *obj);

int complication_thing(const char *id)
{
	for (size_t k = 0; k < NTHINGS; k++) {
		if (strcmp(s_things[k].id, id) == 0)
			return (int)k;
	}
	return -1;
}

size_t complication_things(void)
{
	return NTHINGS;
}

bool complication_has_ring(int k)
{
	return k >= 0 && (size_t)k < NTHINGS && s_things[k].nring > 0 &&
	       s_things[k].ring[0].subject != NULL;
}

bool complication_is_battery(int k)
{
	return k >= 0 && (size_t)k < NTHINGS && s_things[k].glyph == battery_glyph;
}

static const struct thing *thing_of(const struct comp *c, int *index)
{
	int32_t k = c->fixed;

	if (c->slot >= 0)
		k = lv_subject_get_int(watchface_slot_subject(c->face, (size_t)c->slot));
	if (k < 0 || (size_t)k >= NTHINGS)
		return NULL;
	if (index)
		*index = (int)k;
	return &s_things[k];
}

static int32_t subject_int(const char *name, int32_t none)
{
	lv_subject_t *s = name ? loader_subject_find(NULL, name) : NULL;

	return s ? lv_subject_get_int(s) : none;
}

static int32_t on_charger(void)
{
	return subject_int("power/battery.charging", DC_CHARGE_NONE);
}

static bool known(const struct thing *t)
{
	return t->known == NULL || subject_int(t->known, 0) != 0;
}

/* How much of whole the thing's i-th amount is, by where its value is between its ends */
static int32_t amount(const struct thing *t, size_t i, int32_t whole)
{
	const struct ring *ring = &t->ring[i];
	int32_t max = ring->max_subject ? subject_int(ring->max_subject, 0) : ring->max;
	int32_t span = max - ring->min;

	if (ring->subject == NULL || span <= 0 || !known(t))
		return 0;
	return (int32_t)((int64_t)LV_CLAMP(0, subject_int(ring->subject, ring->min) - ring->min,
					   span) *
			 whole / span);
}

static bool full(const struct thing *t)
{
	return t->nring > 0 && amount(t, 0, 1) == 1;
}

/* ---------------------------------------------------------------- colour and icon */

/*
 * The battery's icon: 0 to 6 bars, rounded to the nearest sixth, or while it charges, the
 * charging icon of as many bars; full on the charger is a full one with a bolt. charge is
 * power/battery.charging, an enum dc_charge.
 */
static const char *battery_glyph(int32_t value, int32_t charge)
{
	static const char *const bars[] = {
		"\uEBDC", "\uF09C", "\uF09D", "\uF09E", "\uF09F", "\uF0A0", "\uF0A1",
	};
	static const char *const charging_bars[] = {
		"\uF0A2", "\uF0A2", "\uF0A3", "\uF0A4", "\uF0A5", "\uF0A6", "\uF0A7",
	};
	int32_t n = (LV_CLAMP(0, value, 100) * 6 + 50) / 100;

	if (charge == DC_CHARGE_FULL)
		return "\uE1A3"; /* battery_charging_full */
	return charge == DC_CHARGE_CHARGING ? charging_bars[n] : bars[n];
}

/*
 * The colour c's face gives thing k now: for charging if it has one and the battery charges,
 * else that of the lowest band the value is below, if there is one, else its colour. Bands are
 * sorted by watchface.c, from low to high.
 */
static lv_color_t thing_color(const struct comp *c, int k)
{
	const struct wf_look *look = watchface_look(c->face, k);
	int32_t v;

	if (look->has_charging && complication_is_battery(k) && on_charger() == DC_CHARGE_CHARGING)
		return look->charging;
	if (look->nband > 0 && complication_has_ring(k) && known(&s_things[k])) {
		v = subject_int(s_things[k].ring[0].subject, 0);
		for (size_t i = 0; i < look->nband; i++) {
			if (v < look->band[i].below)
				return look->band[i].color;
		}
	}
	return look->color;
}

/* The colour c's element has now, showing t, thing k; false if it is the label's own */
static bool comp_color(const struct comp *c, const struct thing *t, int k, lv_color_t *out)
{
	bool other = t && c->full_mode != COLOR_OWN && full(t);
	int mode = other ? c->full_mode : c->color_mode;

	if (c->color_mode == COLOR_OWN || (t == NULL && mode == COLOR_THING))
		return false;
	if (mode == COLOR_THING)
		*out = thing_color(c, k);
	else
		*out = other ? c->full_color : c->color;
	return true;
}

/* What c's label shows of t, a template */
static const char *comp_text(const struct comp *c, const struct thing *t)
{
	if (t == NULL || t->text == NULL)
		return "";
	if (c->kind == COMP_TEXT)
		return known(t) ? t->text : "@slot.nodata";
	if (!known(t) || t->note == NULL)
		return t->name;
	return t->note_full && full(t) ? t->note_full : t->note;
}

static void set_glyph(lv_obj_t *obj, const char *glyph)
{
	if (strcmp(lv_label_get_text(obj), glyph) != 0)
		lv_label_set_text_static(obj, glyph);
	/* Nothing to show takes no room, e.g. in a row with the value */
	lv_obj_set_hidden(obj, glyph[0] == '\0');
}

/* Whether a ring or bar is to be drawn otherwise than the last time, which it keeps */
static bool draws_other(struct comp *c, const struct thing *t, int k)
{
	lv_color_t color = lv_color_black();
	bool other;

	comp_color(c, t, k, &color);
	other = !lv_color_eq(color, c->drawn);
	c->drawn = color;
	for (size_t i = 0; i < MAX_RINGS; i++) {
		int32_t fill = t && i < t->nring ? amount(t, i, FULL) : 0;

		other = other || fill != c->fill[i];
		c->fill[i] = fill;
	}
	return other;
}

/* Bring what the element shows of its thing up to its data: icon, words, colour, amount */
static void comp_refresh(lv_obj_t *obj)
{
	struct comp *c = lv_obj_get_user_data(obj);
	const struct thing *t;
	lv_style_value_t was;
	lv_color_t color;
	const char *text;
	int k = -1;

	t = thing_of(c, &k);
	if (c->kind == COMP_RING || c->kind == COMP_BAR) {
		if (draws_other(c, t, k))
			lv_obj_invalidate(obj);
		return;
	}
	if (c->kind != COMP_ICON) {
		text = comp_text(c, t);
		if (text != c->text)
			gui_text_bind(obj, text);
		c->text = text;
	} else if (t == NULL) {
		set_glyph(obj, "");
	} else if (t->glyph) {
		set_glyph(obj, t->glyph(subject_int(t->ring[0].subject, 0), on_charger()));
	} else {
		set_glyph(obj, t->icon);
	}
	if (comp_color(c, t, k, &color) &&
	    (lv_obj_get_local_style_prop(obj, LV_STYLE_TEXT_COLOR, &was, 0) != LV_STYLE_RES_FOUND ||
	     !lv_color_eq(was.color, color)))
		lv_obj_set_style_text_color(obj, color, 0);
}

static void data_changed(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(s);
	comp_refresh(lv_observer_get_target_obj(o));
}

/* Tied to the element, so that they go with it */
static void observe(lv_obj_t *obj, struct comp *c, const char *name)
{
	lv_subject_t *s = name ? loader_subject_find(NULL, name) : NULL;

	if (s && c->nobs < MAX_OBS)
		c->obs[c->nobs++] = lv_subject_add_observer_obj(s, data_changed, obj, NULL);
}

/*
 * Show the thing the element's slot shows now: called again whenever that changes. Observes
 * what the words, the icon, the colour and the amount follow; a label follows its template
 * itself.
 */
static void comp_bind(lv_obj_t *obj)
{
	struct comp *c = lv_obj_get_user_data(obj);
	const struct thing *t;
	int k = -1;
	bool colored;

	for (size_t i = 0; i < c->nobs; i++)
		lv_observer_remove(c->obs[i]);
	c->nobs = 0;
	t = thing_of(c, &k);
	colored = t && (c->color_mode == COLOR_THING || c->full_mode == COLOR_THING);
	if (t)
		observe(obj, c, t->known);
	/* The value moves the amount, the icon's glyph and the colour's band, and fills it up */
	if (t && (c->kind == COMP_RING || c->kind == COMP_BAR || t->glyph ||
		  (c->kind == COMP_NOTE && t->note_full) || c->full_mode != COLOR_OWN ||
		  (colored && watchface_look(c->face, k)->nband))) {
		for (size_t i = 0; i < t->nring; i++) {
			observe(obj, c, t->ring[i].subject);
			observe(obj, c, t->ring[i].max_subject);
		}
	}
	if (t && complication_is_battery(k) &&
	    (t->glyph || (colored && watchface_look(c->face, k)->has_charging)))
		observe(obj, c, "power/battery.charging");
	comp_refresh(obj);
	/* Another thing, or how it looks */
	lv_obj_invalidate(obj);
}

static void slot_changed(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(s);
	comp_bind(lv_observer_get_target_obj(o));
}

static void comp_deleted(lv_event_t *e)
{
	/* The observers go with the element */
	lv_free(lv_event_get_user_data(e));
}

static struct comp *comp_new(lv_obj_t *obj, enum comp_kind kind)
{
	struct comp *c = lv_malloc_zeroed(sizeof(*c));

	LV_ASSERT_MALLOC(c);
	c->slot = -1;
	c->fixed = -1;
	c->face = (int8_t)watchface_building();
	c->kind = (uint8_t)kind;
	c->color_mode = kind == COMP_RING || kind == COMP_BAR ? COLOR_THING : COLOR_OWN;
	c->ring_w = DEF_RING_W;
	c->rings_w = DEF_RINGS_W;
	c->gap = DEF_RING_GAP;
	c->track = lv_color_hex(DEF_TRACK);
	c->track_opa = DEF_TRACK_OPA;
	lv_obj_set_user_data(obj, c);
	lv_obj_add_event_cb(obj, comp_deleted, LV_EVENT_DELETE, c);
	return c;
}

static lv_obj_t *comp_create(lv_obj_t *parent)
{
	lv_obj_t *label = lv_label_create(parent);

	/* Not LVGL's "Text": the icon font has no letters */
	lv_label_set_text_static(label, "");
	comp_new(label, COMP_TEXT);
	return label;
}

/* "0xRRGGBB" or "#RRGGBB" */
static bool parse_color(const char *v, lv_color_t *out)
{
	char *end;
	unsigned long n;

	if (v[0] == '#')
		v++;
	else if (v[0] == '0' && (v[1] == 'x' || v[1] == 'X'))
		v += 2;
	n = strtoul(v, &end, 16);
	if (end == v || *end != '\0' || n > 0xFFFFFF)
		return false;
	*out = lv_color_hex((uint32_t)n);
	return true;
}

/* color or fullColor: "thing" or a colour */
static void color_attr(const char *name, const char *value, uint8_t *mode, lv_color_t *color)
{
	if (strcmp(value, "thing") == 0)
		*mode = COLOR_THING;
	else if (parse_color(value, color))
		*mode = COLOR_FIXED;
	else
		LV_LOG_WARN("%s \"%s\" is neither \"thing\" nor a colour", name, value);
}

/*
 * An attribute of any of the elements. Those of how it looks may come in any order, and again from
 * where a component is used: once it shows a thing, it is shown again with them.
 */
static void comp_attr(lv_obj_t *obj, const char *name, const char *value)
{
	struct comp *c = lv_obj_get_user_data(obj);
	int i;

	if (strcmp(name, "show") == 0) {
		if (strcmp(value, "icon") == 0)
			c->kind = COMP_ICON;
		else if (strcmp(value, "note") == 0)
			c->kind = COMP_NOTE;
		else if (strcmp(value, "value") == 0)
			c->kind = COMP_TEXT;
		else
			LV_LOG_WARN("show \"%s\" is neither value, icon nor note", value);
	} else if (strcmp(name, "color") == 0) {
		color_attr(name, value, &c->color_mode, &c->color);
	} else if (strcmp(name, "fullColor") == 0) {
		color_attr(name, value, &c->full_mode, &c->full_color);
	} else if (strcmp(name, "ringWidth") == 0) {
		c->ring_w = atoi(value);
	} else if (strcmp(name, "ringsWidth") == 0) {
		c->rings_w = atoi(value);
	} else if (strcmp(name, "ringGap") == 0) {
		c->gap = atoi(value);
	} else if (strcmp(name, "track") == 0) {
		if (!parse_color(value, &c->track))
			LV_LOG_WARN("track \"%s\" is no colour", value);
	} else if (strcmp(name, "trackOpacity") == 0) {
		c->track_opa = (lv_opa_t)LV_CLAMP(0, atoi(value), 255);
	} else if (strcmp(name, "thing") == 0 && c->slot < 0) {
		i = complication_thing(value);
		if (i < 0) {
			/* A warning, so that the face does not load: a thing it names is missing */
			LV_LOG_WARN("no thing \"%s\"", value);
			return;
		}
		c->fixed = (int8_t)i;
	} else if (strcmp(name, "slot") == 0 && c->slot < 0) {
		i = atoi(value);
		if (i < 0 || i >= WF_MAX_SLOTS) {
			LV_LOG_WARN("no slot %s", value);
			return;
		}
		/* Once: a component's attributes may come again from where it is used */
		c->slot = (int8_t)i;
		lv_subject_add_observer_obj(watchface_slot_subject(c->face, (size_t)i),
					    slot_changed, obj, NULL);
		return;
	}
	if (c->slot >= 0 || c->fixed >= 0)
		comp_bind(obj);
}

/* ---------------------------------------------------------------- rings and bars */

/* The rings from the outside in, each on its track, filled clockwise from the top */
static void ring_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	const struct comp *c = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	const struct thing *t;
	lv_draw_arc_dsc_t d;
	lv_color_t color;
	lv_area_t a;
	int32_t w, r;
	int k = -1;

	t = thing_of(c, &k);
	if (t == NULL || t->nring == 0)
		return;
	comp_color(c, t, k, &color);
	lv_obj_get_content_coords(obj, &a);
	w = t->nring > 1 ? c->rings_w : c->ring_w;
	r = LV_MIN(lv_area_get_width(&a), lv_area_get_height(&a)) / 2;
	lv_draw_arc_dsc_init(&d);
	d.center.x = a.x1 + lv_area_get_width(&a) / 2;
	d.center.y = a.y1 + lv_area_get_height(&a) / 2;
	d.width = w;
	for (size_t i = 0; i < t->nring; i++) {
		int32_t deg = amount(t, i, FULL);

		if (r - (int32_t)i * (w + c->gap) < w)
			break;
		d.radius = (uint16_t)(r - (int32_t)i * (w + c->gap));
		/* One ring lies on the track; of several, each on its own colour, faint */
		d.start_angle = 0;
		d.end_angle = 360;
		d.rounded = 0;
		d.color = t->nring > 1 ? color : c->track;
		d.opa = c->track_opa;
		lv_draw_arc(layer, &d);
		if (deg == 0)
			continue;
		/* A full ring still shows where it ends, as the design's 99.9% does */
		d.start_angle = 270;
		d.end_angle = 270 + LV_MIN(deg, 359);
		d.rounded = 1;
		d.color = color;
		d.opa = LV_OPA_COVER;
		lv_draw_arc(layer, &d);
	}
}

/* The first amount on its track, from the left */
static void bar_draw(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	const struct comp *c = lv_obj_get_user_data(obj);
	lv_layer_t *layer = lv_event_get_layer(e);
	const struct thing *t;
	lv_draw_rect_dsc_t d;
	lv_area_t a;
	int32_t w;
	int k = -1;

	t = thing_of(c, &k);
	if (t == NULL || t->nring == 0)
		return;
	lv_obj_get_content_coords(obj, &a);
	lv_draw_rect_dsc_init(&d);
	d.radius = LV_RADIUS_CIRCLE;
	d.bg_color = c->track;
	d.bg_opa = c->track_opa;
	lv_draw_rect(layer, &d, &a);
	w = amount(t, 0, lv_area_get_width(&a));
	if (w == 0)
		return;
	/* With round ends however little it is */
	a.x2 = a.x1 + LV_MAX(w, lv_area_get_height(&a)) - 1;
	comp_color(c, t, k, &d.bg_color);
	d.bg_opa = LV_OPA_COVER;
	lv_draw_rect(layer, &d, &a);
}

int32_t complication_ring_fill(lv_obj_t *ring, lv_color_t *color)
{
	const struct comp *c = lv_obj_get_user_data(ring);
	const struct thing *t;
	int k = -1;

	t = thing_of(c, &k);
	if (t == NULL || t->nring == 0)
		return 0;
	comp_color(c, t, k, color);
	return amount(t, 0, FULL);
}

static lv_obj_t *amount_create(lv_obj_t *parent, enum comp_kind kind, lv_event_cb_t draw)
{
	lv_obj_t *obj = lv_obj_create(parent);

	lv_obj_remove_style_all(obj);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_scrollable(obj, false);
	comp_new(obj, kind);
	lv_obj_add_event_cb(obj, draw, LV_EVENT_DRAW_MAIN, NULL);
	return obj;
}

static lv_obj_t *ring_create(lv_obj_t *parent)
{
	return amount_create(parent, COMP_RING, ring_draw);
}

static lv_obj_t *bar_create(lv_obj_t *parent)
{
	return amount_create(parent, COMP_BAR, bar_draw);
}

/* ---------------------------------------------------------------- */

int complication_init(void)
{
	/* In the order they are applied: what shows a thing last */
	static const char *const comp_attrs[] = { "show",  "color", "fullColor",
						  "thing", "slot",  NULL };
	static const char *const ring_attrs[] = {
		"color", "fullColor",	 "ringWidth", "ringsWidth", "ringGap",
		"track", "trackOpacity", "thing",     "slot",	    NULL
	};
	static const char *const bar_attrs[] = { "color", "fullColor", "track", "trackOpacity",
						 "thing", "slot",      NULL };

	if (loader_add_widget("Complication", comp_create, comp_attrs, comp_attr) != 0 ||
	    loader_add_widget("Ring", ring_create, ring_attrs, comp_attr) != 0)
		return -1;
	return loader_add_widget("Bar", bar_create, bar_attrs, comp_attr);
}
