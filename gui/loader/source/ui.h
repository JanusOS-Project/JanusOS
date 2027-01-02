/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Typed Janus view data shared by the resource worker and GUI.
 */
#ifndef GUI_LOADER_SOURCE_UI_H
#define GUI_LOADER_SOURCE_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UI_BYTES  65536u
#define UI_DEPTH  16u
#define UI_NODES  256u
#define UI_FIELDS 48u
#define UI_TEXT	  2048u

/* The crown targets a page declares at most (docs/architecture/input.md) */
#define UI_CROWN_TARGETS 8u
/* The values a range Picker generates from its min to its max, at most */
#define UI_PICKER_VALUES 128u
/* The maximum of a Gauge or a Slider that names none; its minimum is 0 then */
#define UI_SHAPE_MAX 100
/* The items and the bytes of a Repeat's source, at most (docs/architecture/ui-format.md) */
#define UI_REPEAT_ITEMS 64u
#define UI_REPEAT_BYTES 4096u

enum ui_kind {
	UI_UNKNOWN,
	UI_RESOURCES,
	UI_COLOR,
	UI_NUMBER,
	UI_STYLE,
	UI_FONT,
	UI_IMAGE_SOURCE,
	UI_WHEN,
	UI_CONTAINER,
	UI_STACK,
	UI_SCROLL,
	UI_LABEL,
	UI_IMAGE,
	UI_BUTTON,
	UI_SPACER,
	UI_LIST,
	UI_SECTION,
	UI_ROW,
	UI_NAVIGATION_ROW,
	UI_VALUE_ROW,
	UI_HEADER,
	UI_SWITCH,
	UI_PICKER,
	UI_GAUGE,
	UI_SLIDER,
	UI_BARS,
	UI_USE,
	/* Its one child once per item of its source: ui_expand() replaces it before the GUI sees
	 * the document */
	UI_REPEAT,
	UI_CUSTOM,
};

enum ui_key {
	UI_INVALID,
	UI_ID,
	UI_VERSION,
	UI_AS,
	UI_SRC,
	UI_SIZE,
	UI_VALUE,
	UI_STYLES,
	UI_WIDTH,
	UI_HEIGHT,
	UI_X,
	UI_Y,
	UI_ALIGN,
	UI_DIRECTION,
	UI_GAP,
	UI_MAIN,
	UI_CROSS,
	UI_TRACK,
	UI_PADDING,
	UI_PADDING_X,
	UI_PADDING_Y,
	UI_PADDING_LEFT,
	UI_PADDING_RIGHT,
	UI_PADDING_TOP,
	UI_PADDING_BOTTOM,
	UI_SCROLLABLE,
	UI_SNAP_X,
	UI_SNAP_Y,
	UI_ONE_PAGE,
	UI_SCROLLBAR,
	UI_ELASTIC,
	UI_CLICKABLE,
	UI_BACKGROUND,
	UI_BACKGROUND_OPACITY,
	/* The whole element's, its children's with it */
	UI_OPACITY,
	UI_PRESSED_BACKGROUND,
	UI_CHECKED_BACKGROUND,
	UI_FOCUSED_BACKGROUND,
	UI_RADIUS,
	UI_BORDER_WIDTH,
	UI_BORDER_COLOR,
	UI_CHECKED_BORDER_COLOR,
	UI_FOCUSED_BORDER_COLOR,
	UI_BORDER_TOP,
	UI_TEXT_FONT,
	UI_TEXT_COLOR,
	UI_CHECKED_TEXT_COLOR,
	UI_DISABLED_TEXT_COLOR,
	UI_FOCUSED_TEXT_COLOR,
	UI_LETTER_SPACING,
	UI_LINE_SPACING,
	UI_TEXT_ALIGN,
	UI_CAPTION,
	UI_BIND,
	UI_FORMAT,
	UI_EQUALS,
	UI_ON_TAP,
	UI_ON_PRESS,
	UI_ON_RELEASE,
	UI_ON_HOLD,
	UI_ON_CHANGE,
	UI_DATA,
	UI_PAGE,
	UI_OPTIONS,
	UI_SELECTED,
	UI_COMPONENT,
	UI_CHECKED,
	UI_EXTENSION,
	/* A Font or an element names its fonts by text style or family */
	UI_TEXT_STYLE,
	UI_FAMILY,
	UI_WEIGHT,
	UI_TNUM,
	/* The crown targets of a page: crown, crownDefault, crownHaptic and crownHapticEvery a
	 * Scroll, a Picker or a Slider, crownStep and crownSnap a Scroll
	 * (docs/architecture/input.md) */
	UI_CROWN,
	UI_CROWN_DEFAULT,
	UI_CROWN_STEP,
	UI_CROWN_SNAP,
	/* Whether a target's turns are felt, and after how many moving detents */
	UI_CROWN_HAPTIC,
	UI_CROWN_HAPTIC_EVERY,
	/* A Picker's cyclic stepping, its numeric range in place of options, and the subject that
	 * lowers the range's upper limit at run time (docs/architecture/input.md). The range is a
	 * Gauge's and a Slider's, too, and its maximum the Bars', with the subject in its place */
	UI_WRAP,
	UI_MIN,
	UI_MAX,
	UI_MAX_BIND,
	/* The S: path of a Repeat's source */
	UI_SOURCE,
	/* A Button, Row or NavigationRow that closes the page it is in when tapped */
	UI_CLOSE,
	/* The text below a Picker's value while the crown does not turn it, and how it and the
	 * options around the selected one are written (docs/architecture/input.md) */
	UI_PICKER_CAPTION,
	UI_CAPTION_TEXT_STYLE,
	UI_CAPTION_TEXT_COLOR,
	UI_OPTION_TEXT_STYLE,
	UI_OPTION_TEXT_COLOR,
	/* A When that takes its element away, in place of a style */
	UI_HIDDEN,
	/* Values as shapes (docs/architecture/ui-format.md): a Gauge's kind, bar or ring; what is
	 * filled, what is not, and the stub of an entry of 0; the width of a ring's line; whether
	 * a change moves there; what a detent moves a Slider by; the line across Bars, or the
	 * subject with its value; and the series of where each column of Bars begins */
	UI_GAUGE_KIND,
	UI_FILL_COLOR,
	UI_TRACK_COLOR,
	UI_EMPTY_COLOR,
	UI_THICKNESS,
	UI_ANIMATED,
	UI_STEP,
	UI_MARK,
	UI_MARK_BIND,
	UI_FROM_BIND,
	/* The size of an element under a finger, in percent */
	UI_PRESSED_SCALE,
};

enum ui_unit {
	UI_STRING,
	UI_INTEGER,
	UI_RGB,
	UI_CONTENT,
	UI_PERCENT,
};

enum ui_error {
	UI_OK,
	UI_INCOMPATIBLE,
	UI_SYNTAX,
	UI_LIMIT,
	UI_MEMORY,
	UI_ELEMENT,
	UI_ATTRIBUTE,
	UI_RANGE,
	UI_DUPLICATE,
	UI_REFERENCE,
	UI_CONFLICT,
	UI_CANCELLED,
	/* A Repeat's source is not one the reader takes */
	UI_REPEAT_SOURCE,
};

struct ui_diagnostic {
	enum ui_error error;
	uint32_t line;
};

/* The worker accounts for Expat and the entire returned document. */
struct ui_memory {
	void *(*alloc)(size_t size);
	void *(*resize)(void *ptr, size_t size);
	void (*free)(void *ptr);
};

struct ui_field {
	const char *text;
	const char *extension;
	int32_t number;
	uint8_t key;
	uint8_t unit;
};

/* Immutable preorder. All strings and fields die with the document. */
struct ui_node {
	const struct ui_node *next;
	const char *custom;
	uint32_t line;
	uint8_t kind;
	uint8_t depth;
	uint8_t count;
	struct ui_field fields[];
};

struct ui_document;
typedef bool (*ui_cancel_fn)(void *owner);

/* Parse one UTF-8 page of version 2. No caller buffer is retained. On
 * failure return NULL, free partial state and report a reason and source
 * line. */
struct ui_document *ui_parse(const void *bytes, size_t len, const struct ui_memory *mem,
			     ui_cancel_fn cancelled, void *owner, struct ui_diagnostic *diagnostic);
void ui_destroy(struct ui_document *doc);

/* Lend the bytes of the source file at path, the S: path a Repeat names, for the duration of
 * ui_expand(). False when there are none, which fails the expansion. */
typedef bool (*ui_source_fn)(void *owner, const char *path, const char **bytes, size_t *len);

/* Replace each Repeat of a parsed document by its one child, once per item of its source, with
 * {item.<field>} in the child's attribute values replaced by the item's field
 * (docs/architecture/ui-format.md, "Repeated rows"), then check the copies as the reader checks
 * any element. mem must be the allocator the document was parsed with. Returns UI_OK, or the
 * reason with the line of the element at fault in *diagnostic; on failure the document stays
 * whole for ui_destroy(), with or without its Repeats expanded. A document without a Repeat
 * is left as it is. */
enum ui_error ui_expand(struct ui_document *doc, const struct ui_memory *mem, ui_source_fn source,
			ui_cancel_fn cancelled, void *owner, struct ui_diagnostic *diagnostic);
const struct ui_node *ui_first(const struct ui_document *doc);
const struct ui_node *ui_resource(const struct ui_document *doc, enum ui_kind kind, const char *id);
const struct ui_field *ui_field(const struct ui_node *node, enum ui_key key);
const char *ui_text(const struct ui_node *node, enum ui_key key);
/* Whether the page has the element take taps, or lets the code that knows it by its id do so */
bool ui_takes_taps(const struct ui_node *node);
const char *ui_message(enum ui_error error);

/* Register immutable extension metadata before publishing pages that use
 * it. Registration has one writer. Readers can only see complete entries. */
bool ui_register(const char *name, const char *const *attributes);
#endif /* GUI_LOADER_SOURCE_UI_H */
