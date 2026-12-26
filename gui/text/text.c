// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Labels bound to templates, to plain text and to a subject's value.
 *
 * A bound label observes every subject its template names itself, as XML's bind does: bind
 * sees those observers and keeps the topics subscribed to (bind_sync()). It also observes the
 * language version: a value change renders the template again, a language change compiles it
 * again too, as "@key" may now stand for another sentence naming other subjects. The observers
 * belong to the label, so LVGL removes them when the label is deleted; the binding itself is
 * freed by the label's delete event.
 *
 * Every text takes one path to the label: it is normalized (emoji sequences become one private
 * code point each, ignorable code points go, see unicode.h), and if the label wraps and the
 * text has CJK, Hangul or emoji, its lines are broken here by the rules of lb_can_break() and a
 * line feed put at each break, so LVGL never wraps those lines itself. Other text goes to LVGL
 * unchanged and LVGL breaks it as it always has. The lines are broken again when the label's
 * width changes.
 */
#include "gui/text.h"
#include "bind/bind.h"
#include "gui/still.h"
#include "text/text.h"
#include "text/unicode.h"
#include "loader/loader.h"

#include "src/misc/lv_text_private.h"

#include <string.h>

#define MAX_SUBJECTS 8
/* Observers a binding keeps: a template's subjects, the time and the 12 hour setting */
#define MAX_OBSERVERS (MAX_SUBJECTS + 2)
/* A notification's text in full, the longest a label shows */
#define RENDER_MAX 640

enum bind_kind {
	/* src is a template or "@key" */
	BIND_TEMPLATE,
	/* src is shown as it is */
	BIND_PLAIN,
	/* src is the printf format of value, "" for its default */
	BIND_VALUE,
};

/*
 * Every label with text has one, page literals too, so it is kept small: plain text has no
 * observers and does not follow the language.
 */
struct text_bind {
	struct text_bind *next;
	lv_obj_t *obj;
	char *src;
	/* The component the label was built from, whose subjects its names may be; or NULL */
	char *component;
	/* The template compiled, src's language pack entry if src is "@key"; NULL if none */
	char *resolved;
	/* The subject of BIND_VALUE */
	lv_subject_t *value;
	/* MAX_OBSERVERS of them, allocated with the first; nobs used */
	lv_observer_t **obs;
	struct tpl tpl;
	/* The width the lines were last broken for */
	int32_t width;
	uint8_t nobs;
	/* enum bind_kind */
	uint8_t kind;
	bool waiting;
	bool compiled;
	/* Hidden by us for showing nothing, rather than by the view */
	bool hid;
	/* Observes the language version: once bound to a template */
	bool versioned;
};

uint32_t text_next(const char *s, uint32_t *offset)
{
	return lv_text_encoded_next(s, offset);
}

static int32_t glyph_width(void *user, uint32_t cp, uint32_t next)
{
	return lv_font_get_glyph_width(user, cp, next);
}

/*
 * The width LVGL wraps the label's lines at, or 0 if it does not wrap them: not in wrap mode,
 * not laid out yet, or as wide as its text (LVGL's LV_TEXT_FLAG_FIT: content width, no maximum
 * and no width from a flex layout).
 */
static int32_t wrap_width(lv_obj_t *label)
{
	if (lv_label_get_long_mode(label) != LV_LABEL_LONG_MODE_WRAP)
		return 0;
	if (lv_obj_get_style_width(label, LV_PART_MAIN) == LV_SIZE_CONTENT &&
	    lv_obj_get_style_max_width(label, LV_PART_MAIN) == LV_COORD_MAX &&
	    lv_obj_get_style_flex_grow(label, LV_PART_MAIN) == 0)
		return 0;
	return LV_MAX(0, lv_obj_get_content_width(label));
}

size_t text_lines(lv_obj_t *label, const char *text, char *buf, size_t size)
{
	struct lb_measure m = { 0 };
	size_t len = 0;
	bool layout = false;

	m.max_width = wrap_width(label);
	while (text[len]) {
		size_t at = len;
		uint32_t cp = utf8_next(text, SIZE_MAX, &at);

		layout |= lb_needs_layout(cp);
		len = at;
	}
	if (m.max_width <= 0 || !layout)
		return lv_strlcpy(buf, text, size);
	m.width = glyph_width;
	m.user = (void *)lv_obj_get_style_text_font(label, LV_PART_MAIN);
	m.letter_space = lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
	return lb_layout(text, len, &m, buf, size);
}

/* Only the GUI sees bindings. The worker never receives a label pointer.
 * Re-evaluate the latest template on completion; a newer update wins. */
static struct text_bind *waiting, *resuming;

static void withdraw(struct text_bind *b)
{
	struct text_bind **link = &waiting;

	if (!b->waiting)
		return;
	while (*link && *link != b)
		link = &(*link)->next;
	if (!*link) {
		link = &resuming;
		while (*link && *link != b)
			link = &(*link)->next;
	}
	if (*link)
		*link = b->next;
	b->waiting = false;
	b->next = NULL;
}

/* A subject's value as LVGL's lv_label_bind_text() shows it */
static void format_value(const struct text_bind *b, char *buf, size_t size)
{
	const char *fmt = b->src[0] ? b->src : NULL;
	const char *str;

	if (b->value->type == LV_SUBJECT_TYPE_INT) {
		lv_snprintf(buf, size, fmt ? fmt : "%d", (int)lv_subject_get_int(b->value));
		return;
	}
	str = b->value->type == LV_SUBJECT_TYPE_STRING ? lv_subject_get_string(b->value) :
							 lv_subject_get_pointer(b->value);
	lv_snprintf(buf, size, fmt ? fmt : "%s", str ? str : "");
}

/*
 * Show the text: rendered, normalized, its lines broken if it needs it. A text whose glyphs are
 * still being staged waits, and the label keeps what it showed, until text_resume().
 */
static void render(struct text_bind *b)
{
	/* Room for the line feeds lb_layout() puts in */
	char buf[RENDER_MAX + LB_MAX_BREAKS], norm[RENDER_MAX];

	if (b->compiled)
		tpl_render(&b->tpl, 0, buf, RENDER_MAX, 0);
	else if (b->kind == BIND_VALUE)
		format_value(b, buf, RENDER_MAX);
	else
		lv_snprintf(buf, RENDER_MAX, "%s", b->src);
	withdraw(b);
	text_normalize(buf, RENDER_MAX, norm, sizeof(norm));
	if (!loader_text_ready(lv_obj_get_style_text_font(b->obj, LV_PART_MAIN), norm)) {
		b->next = waiting;
		waiting = b;
		b->waiting = true;
		return;
	}
	b->width = wrap_width(b->obj);
	text_lines(b->obj, norm, buf, sizeof(buf));
	if (strcmp(lv_label_get_text(b->obj), buf) != 0) {
		gui_still_changed(b->obj);
		lv_label_set_text(b->obj, buf);
	}
	/*
	 * A label with nothing to say takes no room, e.g. a row's empty second line. A value's
	 * label stays, as LVGL's binding left it.
	 */
	if (b->kind == BIND_VALUE)
		return;
	if (buf[0] == '\0' ? lv_obj_is_hidden(b->obj) : !b->hid)
		return;
	/* What is beside it moves, even where the label itself keeps its place */
	gui_still_changed(lv_obj_get_parent(b->obj));
	b->hid = buf[0] == '\0';
	lv_obj_set_hidden(b->obj, b->hid);
}

static void on_value(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(s);
	render(lv_observer_get_user_data(o));
}

static void detach(struct text_bind *b)
{
	for (size_t i = 0; i < b->nobs; i++)
		lv_observer_remove(b->obs[i]);
	b->nobs = 0;
	if (b->compiled)
		tpl_free(&b->tpl);
	b->compiled = false;
}

/* The observer is the label's: deleting the label removes it */
static int observe(struct text_bind *b, lv_subject_t *s)
{
	lv_observer_t *o;

	if (s == NULL)
		return 0;
	if (b->obs == NULL)
		b->obs = lv_malloc(MAX_OBSERVERS * sizeof(*b->obs));
	if (b->obs == NULL || b->nobs == MAX_OBSERVERS)
		return -1;
	o = lv_subject_add_observer_obj(s, on_value, b->obj, b);
	if (o == NULL)
		return -1;
	b->obs[b->nobs++] = o;
	return 0;
}

/*
 * Compile the template, or the language pack entry it names, observe what it uses and render
 * it. A template that does not compile, or names too much, shows as it is: -1, with a warning.
 */
static int attach(struct text_bind *b)
{
	const char *src = b->src;
	lv_subject_t *subj[MAX_SUBJECTS + 1];
	char err[96];
	size_t n;

	if (b->kind == BIND_PLAIN) {
		render(b);
		return 0;
	}
	if (b->kind == BIND_VALUE) {
		if (observe(b, b->value) != 0)
			return -1;
		render(b);
		return 0;
	}
	if (src[0] == '@')
		src = gui_tr(src + 1);
	lv_free(b->resolved);
	b->resolved = lv_strdup(src);
	if (tpl_compile(&b->tpl, src, b->component, err, sizeof(err)) != 0) {
		LV_LOG_WARN("text \"%s\": %s", b->src, err);
		render(b);
		return -1;
	}
	b->compiled = true;
	/* One more than fits tells a template naming too many from one naming just enough */
	n = tpl_subjects(&b->tpl, subj, ARRAY_LEN(subj));
	if (n > MAX_SUBJECTS) {
		LV_LOG_WARN("text \"%s\": more than %d names", b->src, MAX_SUBJECTS);
		goto err;
	}
	for (size_t i = 0; i < n; i++) {
		if (observe(b, subj[i]) != 0)
			goto err;
	}
	if ((b->tpl.deps & TPL_DEP_NOW && observe(b, text_now_subject()) != 0) ||
	    (b->tpl.deps & TPL_DEP_HOUR12 && observe(b, text_hour12_subject()) != 0))
		goto err;
	render(b);
	return 0;

err:
	detach(b);
	render(b);
	return -1;
}

/*
 * The packs changed. Another face's packs alone leave a label whose template is the same as it
 * was: compiling and rendering it again would show the same, and with many labels on the screen
 * that is a frame's work, on every face put on and every picture of one. Its filters' words, as
 * the names of the days, are the system pack's, which stays.
 */
static void on_version(lv_observer_t *o, lv_subject_t *s)
{
	struct text_bind *b = lv_observer_get_user_data(o);
	const char *src = b->src;

	LV_UNUSED(s);
	/* Rebound to plain text or a value since: the language says nothing about them */
	if (b->kind != BIND_TEMPLATE)
		return;
	if (src[0] == '@')
		src = gui_tr(src + 1);
	if (text_version_face_only() && b->compiled && b->resolved && strcmp(b->resolved, src) == 0)
		return;
	detach(b);
	attach(b);
}

/* Laid out, or at another width: the lines break elsewhere */
static void on_size(lv_event_t *e)
{
	struct text_bind *b = lv_event_get_user_data(e);

	if (wrap_width(b->obj) != b->width)
		render(b);
}

void text_resume(void)
{
	/* Completion can change or delete another label. Both lists remain
	 * visible to withdraw(), and each binding gets at most one attempt. */
	resuming = waiting;
	waiting = NULL;
	while (resuming)
		render(resuming);
}

/* Whether a label of one list is in the tree */
static bool waits(const struct text_bind *list, const lv_obj_t *tree)
{
	for (const struct text_bind *b = list; b != NULL; b = b->next) {
		for (const lv_obj_t *o = b->obj; o != NULL; o = lv_obj_get_parent(o)) {
			if (o == tree)
				return true;
		}
	}
	return false;
}

bool gui_text_settled(const lv_obj_t *tree)
{
	return !waits(waiting, tree) && !waits(resuming, tree);
}

static void on_delete(lv_event_t *e)
{
	struct text_bind *b = lv_event_get_user_data(e);

	withdraw(b);
	/* The observers go with the label; only the template and the binding are ours */
	b->nobs = 0;
	if (b->compiled)
		tpl_free(&b->tpl);
	lv_free(b->src);
	lv_free(b->component);
	lv_free(b->resolved);
	lv_free(b->obs);
	lv_free(b);
}

static struct text_bind *find_binding(lv_obj_t *obj)
{
	uint32_t n = lv_obj_get_event_count(obj);

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == on_delete)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

/* Bind label to text, replacing what it was bound to before; value for BIND_VALUE */
static int bind(lv_obj_t *label, const char *text, const char *component, enum bind_kind kind,
		lv_subject_t *value)
{
	struct text_bind *b;
	char *src, *comp = NULL;

	if (label == NULL || text == NULL)
		return -1;
	src = lv_strdup(text);
	if (component)
		comp = lv_strdup(component);
	if (src == NULL || (component && comp == NULL))
		goto err;

	b = find_binding(label);
	if (b) {
		detach(b);
		lv_free(b->src);
		lv_free(b->component);
	} else {
		b = lv_malloc_zeroed(sizeof(*b));
		if (b == NULL)
			goto err;
		b->obj = label;
		lv_obj_add_event_cb(label, on_delete, LV_EVENT_DELETE, b);
		lv_obj_add_event_cb(label, on_size, LV_EVENT_SIZE_CHANGED, b);
	}
	b->src = src;
	b->component = comp;
	b->kind = (uint8_t)kind;
	b->value = value;
	if (kind != BIND_TEMPLATE || b->versioned)
		return attach(b);
	/*
	 * A template follows the language from now on, kept across language changes, unlike the
	 * value observers. Plain text and values do not depend on it. Adding the observer calls it
	 * at once, which attaches.
	 */
	if (!text_version() ||
	    lv_subject_add_observer_obj(text_version(), on_version, label, b) == NULL)
		return -1;
	b->versioned = true;
	return b->compiled ? 0 : -1;

err:
	lv_free(src);
	lv_free(comp);
	return -1;
}

int text_bind_in(lv_obj_t *label, const char *text, const char *component)
{
	return bind(label, text, component, BIND_TEMPLATE, NULL);
}

int text_bind_value(lv_obj_t *label, lv_subject_t *subject, const char *format)
{
	if (subject == NULL ||
	    (subject->type != LV_SUBJECT_TYPE_INT && subject->type != LV_SUBJECT_TYPE_STRING &&
	     (subject->type != LV_SUBJECT_TYPE_POINTER || bind_series(subject) != NULL)))
		return -1;
	return bind(label, format ? format : "", NULL, BIND_VALUE, subject);
}

int gui_text_bind(lv_obj_t *label, const char *text)
{
	return bind(label, text, NULL, BIND_TEMPLATE, NULL);
}

int gui_text_set(lv_obj_t *label, const char *text)
{
	return bind(label, text, NULL, BIND_PLAIN, NULL);
}
