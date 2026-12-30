/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Internal interface between the XML reader and the page grammar.
 */
#ifndef GUI_LOADER_SOURCE_GRAMMAR_H
#define GUI_LOADER_SOURCE_GRAMMAR_H

#include "loader/source/ui.h"

/* The elements of a document in preorder, each one allocation of its own, released with
 * release. used is the bytes the reader charged for them against UI_BYTES and nodes their
 * number against UI_NODES; an expansion adds its copies to both. */
struct ui_document {
	const struct ui_node *first;
	void (*release)(void *ptr);
	size_t used;
	unsigned nodes;
};

/* The marker of a reference to a Repeat item's field in an attribute value: {item.<field>} */
#define UI_ITEM_MARK "{item."

enum ui_kind ui_kind_of(const char *name);
enum ui_key ui_key_of(const char *custom, const char *name);
enum ui_error ui_validate(const struct ui_document *doc, struct ui_node *node);

/* ui_validate() for an element of a Repeat's child as written: every attribute must be one
 * its kind takes, and a value is checked unless it refers to an item, which only the copies
 * ui_expand() makes can be. Presence and conflicts wait for the copies too when a value
 * refers to an item, and so does an id that does. */
enum ui_error ui_validate_template(const struct ui_document *doc, struct ui_node *node);

/* The crown targets of the whole document, in document order, once the root has passed
 * ui_validate(): at most UI_CROWN_TARGETS, exactly one crownDefault="true" when there are
 * several. The elements of a Repeat count once it is expanded, as their copies. On failure the
 * element at fault leaves its line in *line. Allocates nothing. */
enum ui_error ui_crown_targets(const struct ui_document *doc, uint32_t *line);
#endif /* GUI_LOADER_SOURCE_GRAMMAR_H */
