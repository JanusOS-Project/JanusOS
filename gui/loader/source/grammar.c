// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Janus page property types, reference resolution and range validation.
 */

/* Semantic checks are independent of both XML syntax and rendering. */
#include "loader/source/grammar.h"
#include "fonts/fonts.h"
#include "resources/path.h"

#include <stdatomic.h>
#include <string.h>

static const char *const kinds[] = {
	[UI_RESOURCES] = "Resources",
	[UI_COLOR] = "Color",
	[UI_NUMBER] = "Number",
	[UI_STYLE] = "Style",
	[UI_FONT] = "Font",
	[UI_IMAGE_SOURCE] = "ImageSource",
	[UI_WHEN] = "When",
	[UI_CONTAINER] = "Container",
	[UI_STACK] = "Stack",
	[UI_SCROLL] = "Scroll",
	[UI_LABEL] = "Label",
	[UI_IMAGE] = "Image",
	[UI_BUTTON] = "Button",
	[UI_SPACER] = "Spacer",
	[UI_LIST] = "List",
	[UI_SECTION] = "Section",
	[UI_ROW] = "Row",
	[UI_NAVIGATION_ROW] = "NavigationRow",
	[UI_VALUE_ROW] = "ValueRow",
	[UI_HEADER] = "Header",
	[UI_SWITCH] = "Switch",
	[UI_PICKER] = "Picker",
	[UI_GAUGE] = "Gauge",
	[UI_SLIDER] = "Slider",
	[UI_BARS] = "Bars",
	[UI_USE] = "Use",
	[UI_REPEAT] = "Repeat",
};

static const char *const names[] = {
	[UI_ID] = "id",
	[UI_VERSION] = "version",
	[UI_AS] = "as",
	[UI_SRC] = "src",
	[UI_SIZE] = "size",
	[UI_VALUE] = "value",
	[UI_STYLES] = "style",
	[UI_WIDTH] = "width",
	[UI_HEIGHT] = "height",
	[UI_X] = "x",
	[UI_Y] = "y",
	[UI_ALIGN] = "align",
	[UI_DIRECTION] = "direction",
	[UI_GAP] = "gap",
	[UI_MAIN] = "main",
	[UI_CROSS] = "cross",
	[UI_TRACK] = "trackAlign",
	[UI_PADDING] = "padding",
	[UI_PADDING_X] = "paddingX",
	[UI_PADDING_Y] = "paddingY",
	[UI_PADDING_LEFT] = "paddingLeft",
	[UI_PADDING_RIGHT] = "paddingRight",
	[UI_PADDING_TOP] = "paddingTop",
	[UI_PADDING_BOTTOM] = "paddingBottom",
	[UI_SCROLLABLE] = "scrollable",
	[UI_SNAP_X] = "snapX",
	[UI_SNAP_Y] = "snapY",
	[UI_ONE_PAGE] = "onePage",
	[UI_SCROLLBAR] = "scrollbar",
	[UI_ELASTIC] = "elastic",
	[UI_CLICKABLE] = "clickable",
	[UI_BACKGROUND] = "background",
	[UI_BACKGROUND_OPACITY] = "backgroundOpacity",
	[UI_OPACITY] = "opacity",
	[UI_PRESSED_BACKGROUND] = "pressedBackground",
	[UI_CHECKED_BACKGROUND] = "checkedBackground",
	[UI_FOCUSED_BACKGROUND] = "focusedBackground",
	[UI_RADIUS] = "radius",
	[UI_BORDER_WIDTH] = "borderWidth",
	[UI_BORDER_COLOR] = "borderColor",
	[UI_CHECKED_BORDER_COLOR] = "checkedBorderColor",
	[UI_FOCUSED_BORDER_COLOR] = "focusedBorderColor",
	[UI_BORDER_TOP] = "borderOnTop",
	[UI_TEXT_FONT] = "font",
	[UI_TEXT_COLOR] = "textColor",
	[UI_CHECKED_TEXT_COLOR] = "checkedTextColor",
	[UI_DISABLED_TEXT_COLOR] = "disabledTextColor",
	[UI_FOCUSED_TEXT_COLOR] = "focusedTextColor",
	[UI_LETTER_SPACING] = "letterSpacing",
	[UI_LINE_SPACING] = "lineSpacing",
	[UI_TEXT_ALIGN] = "textAlign",
	[UI_CAPTION] = "text",
	[UI_BIND] = "bind",
	[UI_FORMAT] = "format",
	[UI_EQUALS] = "equals",
	[UI_ON_TAP] = "onTap",
	[UI_ON_PRESS] = "onPress",
	[UI_ON_RELEASE] = "onRelease",
	[UI_ON_HOLD] = "onHold",
	[UI_ON_CHANGE] = "onChange",
	[UI_DATA] = "data",
	[UI_PAGE] = "page",
	[UI_OPTIONS] = "options",
	[UI_SELECTED] = "selected",
	[UI_COMPONENT] = "component",
	[UI_CHECKED] = "checked",
	[UI_TEXT_STYLE] = "textStyle",
	[UI_FAMILY] = "family",
	[UI_WEIGHT] = "weight",
	[UI_TNUM] = "tnum",
	[UI_CROWN] = "crown",
	[UI_CROWN_DEFAULT] = "crownDefault",
	[UI_CROWN_STEP] = "crownStep",
	[UI_CROWN_SNAP] = "crownSnap",
	[UI_CROWN_HAPTIC] = "crownHaptic",
	[UI_CROWN_HAPTIC_EVERY] = "crownHapticEvery",
	[UI_WRAP] = "wrap",
	[UI_MIN] = "min",
	[UI_MAX] = "max",
	[UI_MAX_BIND] = "maxBind",
	[UI_SOURCE] = "source",
	[UI_CLOSE] = "close",
	[UI_PICKER_CAPTION] = "caption",
	[UI_CAPTION_TEXT_STYLE] = "captionTextStyle",
	[UI_CAPTION_TEXT_COLOR] = "captionTextColor",
	[UI_OPTION_TEXT_STYLE] = "optionTextStyle",
	[UI_OPTION_TEXT_COLOR] = "optionTextColor",
	[UI_HIDDEN] = "hidden",
	[UI_GAUGE_KIND] = "kind",
	[UI_FILL_COLOR] = "color",
	[UI_TRACK_COLOR] = "trackColor",
	[UI_EMPTY_COLOR] = "emptyColor",
	[UI_THICKNESS] = "thickness",
	[UI_ANIMATED] = "animated",
	[UI_STEP] = "step",
	[UI_MARK] = "mark",
	[UI_MARK_BIND] = "markBind",
	[UI_FROM_BIND] = "fromBind",
	[UI_PRESSED_SCALE] = "pressedScale",
};

#define EXTENSIONS 16
static struct {
	const char *name;
	const char *const *attributes;
} registered[EXTENSIONS];
static atomic_uint published;

enum ui_kind ui_kind_of(const char *name)
{
	for (size_t k = 1; k < sizeof(kinds) / sizeof(*kinds); k++)
		if (!strcmp(name, kinds[k]))
			return (enum ui_kind)k;
	for (unsigned i = 0, count = atomic_load(&published); i < count; i++)
		if (!strcmp(registered[i].name, name))
			return UI_CUSTOM;
	return UI_UNKNOWN;
}

bool ui_register(const char *name, const char *const *attributes)
{
	unsigned slot = atomic_load(&published);

	if (slot >= EXTENSIONS || !name || !*name || !strcmp(name, "Page") || ui_kind_of(name))
		return false;
	registered[slot].name = name;
	registered[slot].attributes = attributes;
	atomic_store(&published, slot + 1);
	return true;
}

enum ui_key ui_key_of(const char *custom, const char *name)
{
	if (custom) {
		for (unsigned i = 0, count = atomic_load(&published); i < count; i++) {
			if (strcmp(registered[i].name, custom))
				continue;
			for (const char *const *p = registered[i].attributes; p && *p; p++)
				if (!strcmp(*p, name))
					return UI_EXTENSION;
		}
	}
	for (size_t k = 1; k < sizeof(names) / sizeof(*names); k++)
		if (names[k] && !strcmp(name, names[k]))
			return (enum ui_key)k;
	return UI_INVALID;
}

bool ui_takes_taps(const struct ui_node *node)
{
	static const enum ui_key keys[] = { UI_ON_TAP, UI_ON_PRESS, UI_ON_RELEASE, UI_ON_HOLD,
					    UI_PAGE };
	const struct ui_field *close = ui_field(node, UI_CLOSE);
	const struct ui_field *clickable = ui_field(node, UI_CLICKABLE);

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (ui_field(node, keys[i]))
			return true;
	}
	return node->kind == UI_BUTTON || node->kind == UI_NAVIGATION_ROW ||
	       node->kind == UI_SWITCH || node->kind == UI_PICKER || node->kind == UI_SLIDER ||
	       (close && close->number) || (clickable && clickable->number);
}

static bool allowed(enum ui_kind kind, enum ui_key key, bool root)
{
	bool shape = kind == UI_GAUGE || kind == UI_SLIDER || kind == UI_BARS;

	if (key == UI_AS || key == UI_VERSION)
		return root;
	/* A Repeat leaves no element of its own to name */
	if (key == UI_ID)
		return kind != UI_RESOURCES && kind != UI_WHEN && kind != UI_REPEAT;
	switch (kind) {
	case UI_RESOURCES:
		return false;
	/* A series runs from the left, and nothing else */
	case UI_BARS:
		if (key == UI_DIRECTION)
			return false;
		break;
	case UI_REPEAT:
		return key == UI_SOURCE;
	case UI_COLOR:
	case UI_NUMBER:
		return key == UI_VALUE;
	case UI_FONT:
		/* A text style or a family, never a file */
		return key == UI_TEXT_STYLE || key == UI_FAMILY || key == UI_WEIGHT ||
		       key == UI_TNUM || key == UI_SIZE;
	case UI_IMAGE_SOURCE:
		return key == UI_SRC;
	case UI_STYLE:
		return (key >= UI_PADDING && key <= UI_PADDING_BOTTOM) ||
		       (key >= UI_BACKGROUND && key <= UI_TEXT_ALIGN) || key == UI_TEXT_STYLE;
	case UI_WHEN:
		return key == UI_STYLES || key == UI_BIND || key == UI_EQUALS || key == UI_HIDDEN;
	default:
		break;
	}
	switch (key) {
	case UI_INVALID:
	case UI_SIZE:
	case UI_EQUALS:
	case UI_FAMILY:
	case UI_WEIGHT:
	case UI_TNUM:
	case UI_SOURCE:
	case UI_HIDDEN:
		return false;
	case UI_VALUE:
		return kind == UI_VALUE_ROW;
	case UI_SRC:
		return kind == UI_IMAGE;
	case UI_TEXT_FONT:
	case UI_TEXT_STYLE:
	case UI_TEXT_ALIGN:
		return true;
	case UI_CAPTION:
		return kind == UI_LABEL || kind == UI_HEADER || kind == UI_VALUE_ROW ||
		       kind == UI_NAVIGATION_ROW;
	case UI_BIND:
		return kind == UI_LABEL || kind == UI_VALUE_ROW || kind == UI_SWITCH ||
		       kind == UI_PICKER || shape;
	/* The format of a Label, a ValueRow or a range Picker */
	case UI_FORMAT:
		return kind == UI_LABEL || kind == UI_VALUE_ROW || kind == UI_PICKER;
	/* The range of a Picker, a Gauge or a Slider. The Bars' begins at 0 */
	case UI_MIN:
		return kind == UI_PICKER || kind == UI_GAUGE || kind == UI_SLIDER;
	case UI_MAX:
	case UI_MAX_BIND:
		return kind == UI_PICKER || shape;
	/* Values as shapes (docs/architecture/ui-format.md) */
	case UI_FILL_COLOR:
		return shape;
	case UI_TRACK_COLOR:
	case UI_ANIMATED:
		return kind == UI_GAUGE || kind == UI_SLIDER;
	case UI_GAUGE_KIND:
	case UI_THICKNESS:
		return kind == UI_GAUGE;
	case UI_STEP:
		return kind == UI_SLIDER;
	case UI_EMPTY_COLOR:
	case UI_MARK:
	case UI_MARK_BIND:
	case UI_FROM_BIND:
		return kind == UI_BARS;
	/* What shows a finger in a way of its own has none for this */
	case UI_PRESSED_SCALE:
		return kind != UI_PICKER && kind != UI_SLIDER && kind != UI_SWITCH;
	case UI_COMPONENT:
		return kind == UI_USE;
	case UI_OPTIONS:
	case UI_SELECTED:
	case UI_WRAP:
	case UI_PICKER_CAPTION:
	case UI_CAPTION_TEXT_STYLE:
	case UI_CAPTION_TEXT_COLOR:
	case UI_OPTION_TEXT_STYLE:
	case UI_OPTION_TEXT_COLOR:
		return kind == UI_PICKER;
	/* The crown targets of a page: the crown, its default and its feedback a Scroll, a Picker
	 * or a Slider, its step and its snap a Scroll (docs/architecture/input.md) */
	case UI_CROWN:
	case UI_CROWN_DEFAULT:
	case UI_CROWN_HAPTIC:
	case UI_CROWN_HAPTIC_EVERY:
		return kind == UI_SCROLL || kind == UI_PICKER || kind == UI_SLIDER;
	case UI_CROWN_STEP:
	case UI_CROWN_SNAP:
		return kind == UI_SCROLL;
	case UI_ON_CHANGE:
		return (kind == UI_SWITCH || kind == UI_PICKER || kind == UI_SLIDER) &&
		       CONFIG_JANUS_APP_EVENT_DATA_MAX >= 6;
	case UI_CHECKED:
		return kind == UI_SWITCH;
	/* The controls a tap closes a page with (docs/architecture/ui-format.md) */
	case UI_CLOSE:
		return kind == UI_BUTTON || kind == UI_ROW || kind == UI_NAVIGATION_ROW;
	default:
		return true;
	}
}

static enum ui_error integer(struct ui_field *f, int low, int high, bool dimension)
{
	const char *p = f->text;
	bool negative = *p == '-';
	int n = 0;

	if (f->unit == UI_INTEGER) {
		n = f->number;
	} else {
		if (dimension && !strcmp(p, "content")) {
			f->unit = UI_CONTENT;
			return UI_OK;
		}
		if (negative)
			p++;
		if (*p < '0' || *p > '9')
			return UI_RANGE;
		for (; *p >= '0' && *p <= '9'; p++) {
			n = n * 10 + (*p - '0');
			if (n > 32768)
				return UI_RANGE;
		}
		if (negative)
			n = -n;
		if (dimension && !strcmp(p, "%") && n >= 0 && n <= 100) {
			f->number = n;
			f->unit = UI_PERCENT;
			return UI_OK;
		}
		if (*p)
			return UI_RANGE;
	}
	if (n < low || n > high)
		return UI_RANGE;
	f->unit = UI_INTEGER;
	f->number = n;
	return UI_OK;
}

static enum ui_error rgb(struct ui_field *f)
{
	const char *p = f->text;
	int rgb = 0;

	if (f->unit == UI_RGB)
		return UI_OK;
	if (strlen(p) != 8 || strncmp(p, "0x", 2))
		return UI_RANGE;
	for (p += 2; *p; p++) {
		int digit = *p >= '0' && *p <= '9' ? *p - '0' :
			    *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 :
			    *p >= 'A' && *p <= 'F' ? *p - 'A' + 10 :
						     -1;
		if (digit < 0)
			return UI_RANGE;
		rgb = rgb * 16 + digit;
	}
	f->unit = UI_RGB;
	f->number = rgb;
	return UI_OK;
}

static enum ui_error choice(struct ui_field *f, const char *values)
{
	size_t len = strlen(f->text);
	int index = 0;

	while (*values) {
		size_t n = strcspn(values, " ");

		if (n == len && !memcmp(values, f->text, len)) {
			f->number = index;
			f->unit = UI_INTEGER;
			return UI_OK;
		}
		values += n;
		if (*values)
			values++;
		index++;
	}
	return UI_RANGE;
}

/* There is exactly one signed int argument. Limit width and reject
 * precision, length modifiers, positional indices and indirect arguments. */
static bool valid_format(const char *p)
{
	unsigned conversions = 0;

	while (*p) {
		if (*p++ != '%')
			continue;
		if (*p == '%') {
			p++;
			continue;
		}
		if (*p == '0')
			p++;
		if (*p >= '1' && *p <= '9')
			p++;
		if (*p != 'd')
			return false;
		p++;
		conversions++;
	}
	return conversions == 1;
}

static enum ui_error style_list(const struct ui_document *doc, const char *p)
{
	char name[64];

	if (!*p)
		return UI_RANGE;
	while (*p) {
		size_t n = strcspn(p, " ");

		if (!n || n >= sizeof(name))
			return UI_RANGE;
		memcpy(name, p, n);
		name[n] = 0;
		if (!ui_resource(doc, UI_STYLE, name))
			return UI_REFERENCE;
		p += n;
		if (*p)
			p++;
	}
	return UI_OK;
}

static bool lower(char ch)
{
	return ch >= 'a' && ch <= 'z';
}

static bool digit(char ch)
{
	return ch >= '0' && ch <= '9';
}

/* The form of a text style's or a family's name, as the catalog's own parser has it
 * (gui/fonts/catalog.c): a style is a lower case letter, then letters and digits; a family a
 * lower case letter or a digit, then lower case letters, digits and '-'. Each under FONTS_NAME
 * bytes with its NUL. Whether the catalog has the name is decided on the resource worker. */
static bool font_name(const char *p, bool style)
{
	size_t n = strlen(p);

	if (!n || n >= FONTS_NAME || !(lower(*p) || (!style && digit(*p))))
		return false;
	for (p++; *p; p++) {
		bool ok = lower(*p) || digit(*p);

		if (style)
			ok = ok || (*p >= 'A' && *p <= 'Z');
		else
			ok = ok || *p == '-';
		if (!ok)
			return false;
	}
	return true;
}

static enum ui_error attribute(const struct ui_document *doc, struct ui_node *node,
			       struct ui_field *f)
{
	enum ui_key key = f->key;
	const char *p = f->text;

	if (!allowed(node->kind, key, !node->depth))
		return UI_ATTRIBUTE;
	/* weight, crownStep, crownHapticEvery, min, max, thickness, step, mark and pressedScale
	 * take a Number reference as size does, and captionTextColor, optionTextColor and the
	 * colors of the shapes a Color as textColor does; the text styles, family, tnum and the
	 * crown's choices, crownHaptic among them, never do, so a '#' in them is no name */
	if (*p == '#' &&
	    ((key >= UI_WIDTH && key <= UI_TEXT_ALIGN) || key == UI_EXTENSION || key == UI_SIZE ||
	     key == UI_EQUALS || key == UI_SELECTED || key == UI_WEIGHT || key == UI_CROWN_STEP ||
	     key == UI_CROWN_HAPTIC_EVERY || key == UI_MIN || key == UI_MAX ||
	     key == UI_CAPTION_TEXT_COLOR || key == UI_OPTION_TEXT_COLOR || key == UI_FILL_COLOR ||
	     key == UI_TRACK_COLOR || key == UI_EMPTY_COLOR || key == UI_THICKNESS ||
	     key == UI_STEP || key == UI_MARK || key == UI_PRESSED_SCALE)) {
		const struct ui_node *ref = ui_resource(doc, UI_NUMBER, p + 1);
		const struct ui_field *v;

		if (!ref)
			ref = ui_resource(doc, UI_COLOR, p + 1);
		v = ui_field(ref, UI_VALUE);
		if (!v)
			return UI_REFERENCE;
		f->number = v->number;
		f->unit = v->unit;
		p = f->text = v->text;
		if (key == UI_EXTENSION)
			return UI_OK;
		if (f->unit == UI_RGB && key != UI_BACKGROUND && key != UI_PRESSED_BACKGROUND &&
		    key != UI_CHECKED_BACKGROUND && key != UI_FOCUSED_BACKGROUND &&
		    key != UI_BORDER_COLOR && key != UI_CHECKED_BORDER_COLOR &&
		    key != UI_FOCUSED_BORDER_COLOR && key != UI_TEXT_COLOR &&
		    key != UI_CHECKED_TEXT_COLOR && key != UI_DISABLED_TEXT_COLOR &&
		    key != UI_FOCUSED_TEXT_COLOR && key != UI_CAPTION_TEXT_COLOR &&
		    key != UI_OPTION_TEXT_COLOR && key != UI_FILL_COLOR && key != UI_TRACK_COLOR &&
		    key != UI_EMPTY_COLOR)
			return UI_RANGE;
	}
	switch (key) {
	case UI_COMPONENT:
		return *p && strlen(p) < 64 && !strpbrk(p, ":/ ") ? UI_OK : UI_RANGE;
	case UI_ID:
		return *p && strlen(p) < 64 && !strpbrk(p, " \t\n\r#") ? UI_OK : UI_RANGE;
	case UI_SRC:
		if (node->kind == UI_IMAGE)
			return ui_resource(doc, UI_IMAGE_SOURCE, p) ? UI_OK : UI_REFERENCE;
		return strlen(p) < 128 && resource_root(p) && resource_path(p) ? UI_OK : UI_RANGE;
	/* A file under a resource root, named on drive S: as the page is */
	case UI_SOURCE:
		return !strncmp(p, "S:", 2) && strlen(p + 2) < 128 && resource_root(p + 2) &&
				       resource_path(p + 2) ?
			       UI_OK :
			       UI_RANGE;
	case UI_TEXT_FONT:
		if (!strcmp(p, "montserrat_14") || !strcmp(p, "montserrat_16") ||
		    !strcmp(p, "montserrat_24") || !strcmp(p, "montserrat_32"))
			return UI_OK;
		return ui_resource(doc, UI_FONT, p) ? UI_OK : UI_REFERENCE;
	case UI_TEXT_STYLE:
	case UI_CAPTION_TEXT_STYLE:
	case UI_OPTION_TEXT_STYLE:
		return font_name(p, true) ? UI_OK : UI_RANGE;
	case UI_FAMILY:
		return font_name(p, false) ? UI_OK : UI_RANGE;
	case UI_WEIGHT:
		return integer(f, 100, 900, false);
	case UI_TNUM:
		return choice(f, "false true");
	case UI_STYLES:
		return style_list(doc, p);
	case UI_VALUE:
		if (node->kind == UI_COLOR)
			return rgb(f);
		if (node->kind == UI_NUMBER)
			return integer(f, -32768, 32767, false);
		return UI_OK;
	case UI_ON_TAP:
	case UI_ON_PRESS:
	case UI_ON_RELEASE:
	case UI_ON_HOLD:
	case UI_ON_CHANGE:
	case UI_PAGE:
		return *p && strlen(p) < CONFIG_JANUS_APP_EVENT_NAME_MAX ? UI_OK : UI_RANGE;
	case UI_DATA:
		return strlen(p) < CONFIG_JANUS_APP_EVENT_DATA_MAX ? UI_OK : UI_RANGE;
	case UI_BIND:
	case UI_MAX_BIND:
	case UI_MARK_BIND:
	case UI_FROM_BIND:
		return *p && strlen(p) < 128 ? UI_OK : UI_RANGE;
	case UI_OPTIONS:
		return *p ? UI_OK : UI_RANGE;
	/* The bounds of a range Picker, a Gauge or a Slider, and the value selected: signed, each
	 * within an event's payload and a Number's */
	case UI_MIN:
	case UI_MAX:
	case UI_SELECTED:
		return integer(f, -9999, 32767, false);
	/* What a detent moves a Slider by, and the value of the Bars' line */
	case UI_STEP:
		return integer(f, 1, 32767, false);
	case UI_MARK:
		return integer(f, 0, 32767, false);
	case UI_GAUGE_KIND:
		return choice(f, "bar ring");
	/* px of a ring's line */
	case UI_THICKNESS:
		return integer(f, 1, 256, false);
	/* percent, no less than what is still under a finger */
	case UI_PRESSED_SCALE:
		return integer(f, 50, 100, false);
	case UI_WRAP:
		return choice(f, "false true");
	case UI_FORMAT:
		return valid_format(p) ? UI_OK : UI_RANGE;
	case UI_SIZE:
		return integer(f, 1, 256, false);
	case UI_WIDTH:
	case UI_HEIGHT:
		return integer(f, 0, 4096, true);
	/* An integer, compared with an integer subject, where the text is one or names a Number;
	 * any other text is compared with a string subject as text. Which a subject is, the GUI
	 * knows when it binds the When (paint.c), and an integer subject rejects text there */
	case UI_EQUALS:
		if (integer(f, -32768, 32767, false) != UI_OK) {
			f->unit = UI_STRING;
			f->number = 0;
		}
		return UI_OK;
	case UI_LETTER_SPACING:
	case UI_LINE_SPACING:
	case UI_PADDING:
	case UI_PADDING_X:
	case UI_PADDING_Y:
	case UI_PADDING_LEFT:
	case UI_PADDING_RIGHT:
	case UI_PADDING_TOP:
	case UI_PADDING_BOTTOM:
	case UI_GAP:
	case UI_X:
	case UI_Y:
		return integer(f, -4096, 4096, false);
	case UI_RADIUS:
	case UI_BORDER_WIDTH:
		return integer(f, 0, 4096, false);
	case UI_BACKGROUND_OPACITY:
	case UI_OPACITY:
		return integer(f, 0, 255, false);
	case UI_BACKGROUND:
	case UI_PRESSED_BACKGROUND:
	case UI_CHECKED_BACKGROUND:
	case UI_FOCUSED_BACKGROUND:
	case UI_BORDER_COLOR:
	case UI_CHECKED_BORDER_COLOR:
	case UI_FOCUSED_BORDER_COLOR:
	case UI_TEXT_COLOR:
	case UI_CHECKED_TEXT_COLOR:
	case UI_DISABLED_TEXT_COLOR:
	case UI_FOCUSED_TEXT_COLOR:
	case UI_CAPTION_TEXT_COLOR:
	case UI_OPTION_TEXT_COLOR:
	case UI_FILL_COLOR:
	case UI_TRACK_COLOR:
	case UI_EMPTY_COLOR:
		return rgb(f);
	case UI_SCROLLABLE:
	case UI_ONE_PAGE:
	case UI_ELASTIC:
	case UI_CLICKABLE:
	case UI_BORDER_TOP:
	case UI_CHECKED:
	case UI_CLOSE:
	case UI_HIDDEN:
	case UI_ANIMATED:
		return choice(f, "false true");
	case UI_ALIGN:
		return choice(
			f, "topLeft top topRight left center right bottomLeft bottom bottomRight");
	case UI_DIRECTION:
		return choice(f, "row column");
	case UI_MAIN:
	case UI_CROSS:
	case UI_TRACK:
		return choice(f, "start end center spaceEvenly spaceAround spaceBetween");
	/* Hides the indicator, which is there without the attribute */
	case UI_SCROLLBAR:
		return choice(f, "off");
	case UI_SNAP_X:
	case UI_SNAP_Y:
		return choice(f, "none start end center");
	case UI_TEXT_ALIGN:
		return choice(f, "left center right auto");
	case UI_CROWN:
	case UI_CROWN_DEFAULT:
		return choice(f, "false true");
	/* pixels */
	case UI_CROWN_STEP:
		return integer(f, 1, 4096, false);
	case UI_CROWN_SNAP:
		return choice(f, "none item");
	/* none: a turn is felt neither as a detent nor as an edge */
	case UI_CROWN_HAPTIC:
		return choice(f, "none detent");
	/* moving detents per detent pulse; a Number may stand for it, as for the step */
	case UI_CROWN_HAPTIC_EVERY:
		return integer(f, 1, 16, false);
	default:
		return UI_OK;
	}
}

/* A value as a shape is that of a subject, between two ends or up to a maximum, which the page or
 * another subject says. A subject may say anything; the page's own maximum is above the minimum */
static enum ui_error required_shape(const struct ui_node *n)
{
	const struct ui_field *min = ui_field(n, UI_MIN), *max = ui_field(n, UI_MAX);
	const struct ui_field *kind = ui_field(n, UI_GAUGE_KIND);
	const struct ui_field *crown = ui_field(n, UI_CROWN);
	bool ring = kind && kind->number;

	if (!ui_field(n, UI_BIND))
		return UI_ATTRIBUTE;
	if ((max && ui_field(n, UI_MAX_BIND)) ||
	    (ui_field(n, UI_MARK) && ui_field(n, UI_MARK_BIND)))
		return UI_CONFLICT;
	/* The line of a ring has a width and no direction, a bar is as thick as its element; and
	 * a step is the crown's */
	if ((ui_field(n, UI_THICKNESS) && !ring) || (ui_field(n, UI_DIRECTION) && ring) ||
	    (ui_field(n, UI_STEP) && !(crown && crown->number)))
		return UI_CONFLICT;
	if (n->kind == UI_BARS)
		return max && max->number < 1 ? UI_RANGE : UI_OK;
	if (ui_field(n, UI_MAX_BIND))
		return UI_OK;
	return (min ? min->number : 0) < (max ? max->number : UI_SHAPE_MAX) ? UI_OK : UI_RANGE;
}

static enum ui_error required(const struct ui_node *n)
{
	const char *bind = ui_text(n, UI_BIND);
	const struct ui_field *crown = ui_field(n, UI_CROWN);
	const struct ui_field *snap = ui_field(n, UI_CROWN_SNAP);
	const struct ui_field *haptic = ui_field(n, UI_CROWN_HAPTIC);

	/* A format binds a Label or a ValueRow to the subject it formats; a range Picker needs
	 * no bind, as it formats its own values. A tap opens a page or closes this one, never
	 * both, whatever close says */
	if ((ui_field(n, UI_FORMAT) && !bind && n->kind != UI_PICKER) ||
	    (ui_field(n, UI_ON_TAP) && ui_field(n, UI_PAGE)) ||
	    (ui_field(n, UI_CLOSE) && ui_field(n, UI_PAGE)) ||
	    (ui_field(n, UI_DATA) && !ui_field(n, UI_ON_TAP) && !ui_field(n, UI_ON_PRESS) &&
	     !ui_field(n, UI_ON_RELEASE) && !ui_field(n, UI_ON_HOLD)))
		return UI_CONFLICT;
	/* An element or a Style names its font one way */
	if (ui_field(n, UI_TEXT_STYLE) && ui_field(n, UI_TEXT_FONT))
		return UI_CONFLICT;
	/* A default, a step, a snap and the feedback belong to a crown target; and an item snap
	 * takes no step, because the child item size defines the step */
	if (!(crown && crown->number) &&
	    (ui_field(n, UI_CROWN_DEFAULT) || ui_field(n, UI_CROWN_STEP) || snap || haptic ||
	     ui_field(n, UI_CROWN_HAPTIC_EVERY)))
		return UI_CONFLICT;
	if (ui_field(n, UI_CROWN_STEP) && snap && snap->number)
		return UI_CONFLICT;
	/* Feedback that is off has no detents to count: crownHapticEvery names none */
	if (haptic && !haptic->number && ui_field(n, UI_CROWN_HAPTIC_EVERY))
		return UI_CONFLICT;
	/* No finger ever presses what takes no taps */
	if (ui_field(n, UI_PRESSED_SCALE) && !ui_takes_taps(n))
		return UI_CONFLICT;
	switch (n->kind) {
	case UI_FONT: {
		bool style = ui_field(n, UI_TEXT_STYLE), family = ui_field(n, UI_FAMILY);

		/* Exactly one of textStyle and family; weight and tnum go with family */
		if (style && family)
			return UI_CONFLICT;
		if (!style && !family)
			return UI_ATTRIBUTE;
		if (style && (ui_field(n, UI_WEIGHT) || ui_field(n, UI_TNUM)))
			return UI_CONFLICT;
		/* size is required with a family and optional with a style */
		return family && !ui_field(n, UI_SIZE) ? UI_ATTRIBUTE : UI_OK;
	}
	case UI_IMAGE_SOURCE:
	case UI_IMAGE:
		return ui_field(n, UI_SRC) ? UI_OK : UI_ATTRIBUTE;
	case UI_COLOR:
	case UI_NUMBER:
		return ui_field(n, UI_VALUE) ? UI_OK : UI_ATTRIBUTE;
	case UI_WHEN: {
		const struct ui_field *hidden = ui_field(n, UI_HIDDEN);

		/* What it does while it matches: a style, or its element away */
		if (hidden && ui_field(n, UI_STYLES))
			return UI_CONFLICT;
		if (!bind || !ui_field(n, UI_EQUALS))
			return UI_ATTRIBUTE;
		return ui_field(n, UI_STYLES) || (hidden && hidden->number) ? UI_OK : UI_ATTRIBUTE;
	}
	case UI_LABEL:
		return bind && ui_field(n, UI_CAPTION) ? UI_CONFLICT : UI_OK;
	case UI_USE:
		return ui_field(n, UI_COMPONENT) ? UI_OK : UI_ATTRIBUTE;
	case UI_REPEAT:
		return ui_field(n, UI_SOURCE) ? UI_OK : UI_ATTRIBUTE;
	/* A destination: the page it opens, or with close="true" the page below this one */
	case UI_NAVIGATION_ROW: {
		const struct ui_field *close = ui_field(n, UI_CLOSE);

		return ui_field(n, UI_PAGE) || (close && close->number) ? UI_OK : UI_ATTRIBUTE;
	}
	case UI_VALUE_ROW:
		return bind && ui_field(n, UI_VALUE) ? UI_CONFLICT : UI_OK;
	case UI_PICKER: {
		const char *options = ui_text(n, UI_OPTIONS);
		const struct ui_field *selected = ui_field(n, UI_SELECTED);
		const struct ui_field *min = ui_field(n, UI_MIN), *max = ui_field(n, UI_MAX);
		bool caption = ui_field(n, UI_PICKER_CAPTION);
		int32_t count;

		/* A caption stands in for the options while the crown turns another target, so its
		 * Picker is one; and a look of the caption needs one */
		if ((caption && !(crown && crown->number)) ||
		    (!caption &&
		     (ui_field(n, UI_CAPTION_TEXT_STYLE) || ui_field(n, UI_CAPTION_TEXT_COLOR))))
			return UI_CONFLICT;
		/* The options as they are, selected an index among them: a format and a maxBind are
		 * a range's */
		if (options) {
			if (min || max || ui_field(n, UI_FORMAT) || ui_field(n, UI_MAX_BIND))
				return UI_CONFLICT;
			for (count = 1; *options; options++)
				if (*options == '\n')
					count++;
			return selected && (selected->number < 0 || selected->number >= count) ?
				       UI_RANGE :
				       UI_OK;
		}
		/* A range: both bounds, min no greater than max, at most UI_PICKER_VALUES values,
		 * and selected among them */
		if (!min || !max)
			return UI_ATTRIBUTE;
		if (min->number > max->number)
			return UI_RANGE;
		if (selected && (selected->number < min->number || selected->number > max->number))
			return UI_RANGE;
		count = max->number - min->number + 1;
		return count > (int32_t)UI_PICKER_VALUES ? UI_LIMIT : UI_OK;
	}
	case UI_GAUGE:
	case UI_SLIDER:
	case UI_BARS:
		return required_shape(n);
	default:
		return UI_OK;
	}
}

static bool refers_to_item(const struct ui_field *f)
{
	return strstr(f->text, UI_ITEM_MARK) != NULL;
}

/* An element as written, or with the values of a Repeat's item in its template's attributes,
 * where those refer to one, left for its copies when in_repeat is set */
static enum ui_error validate(const struct ui_document *doc, struct ui_node *node, bool in_repeat)
{
	const char *id = ui_text(node, UI_ID);
	bool resource = node->kind >= UI_COLOR && node->kind <= UI_IMAGE_SOURCE;
	bool deferred = false;

	if (resource && !id)
		return UI_ATTRIBUTE;
	for (unsigned i = 0; i < node->count; i++) {
		struct ui_field *f = &node->fields[i];
		enum ui_error err;

		if (in_repeat && refers_to_item(f)) {
			if (!allowed(node->kind, f->key, !node->depth))
				return UI_ATTRIBUTE;
			deferred = true;
			continue;
		}
		err = attribute(doc, node, f);
		if (err != UI_OK)
			return err;
	}
	if (deferred)
		return UI_OK;
	if (id) {
		for (const struct ui_node *n = ui_first(doc); n; n = n->next) {
			const char *other = ui_text(n, UI_ID);
			bool named = n->kind >= UI_COLOR && n->kind <= UI_IMAGE_SOURCE;

			if (node != n && named == resource && other && !strcmp(id, other))
				return UI_DUPLICATE;
		}
	}
	return required(node);
}

enum ui_error ui_validate(const struct ui_document *doc, struct ui_node *node)
{
	return validate(doc, node, false);
}

enum ui_error ui_validate_template(const struct ui_document *doc, struct ui_node *node)
{
	return validate(doc, node, true);
}

/* The crown targets of one document, read in document order once every element has passed
 * ui_validate(). A page declares at most UI_CROWN_TARGETS, and exactly one crownDefault="true"
 * once it declares several; the element at fault keeps its line in *line. Nothing here
 * allocates, and the document stays immutable. */
enum ui_error ui_crown_targets(const struct ui_document *doc, uint32_t *line)
{
	const struct ui_node *second = NULL;
	bool once = false;
	unsigned targets = 0, repeat = 0;

	for (const struct ui_node *n = ui_first(doc); n; n = n->next) {
		const struct ui_field *crown = ui_field(n, UI_CROWN);
		const struct ui_field *is_default = ui_field(n, UI_CROWN_DEFAULT);

		/* A Repeat's child is no target until ui_expand() has copied it, once per item */
		if (repeat && n->depth > repeat)
			continue;
		repeat = n->kind == UI_REPEAT ? n->depth : 0;
		if (!crown || !crown->number)
			continue;
		if (++targets > UI_CROWN_TARGETS) {
			*line = n->line;
			return UI_LIMIT;
		}
		if (targets == 2)
			second = n;
		if (is_default && is_default->number) {
			if (once) {
				*line = n->line;
				return UI_DUPLICATE;
			}
			once = true;
		}
	}
	if (targets > 1 && !once) {
		*line = second->line;
		return UI_ATTRIBUTE;
	}
	return UI_OK;
}
