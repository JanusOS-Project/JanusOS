// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's choice at power-on, see recovery.h.
 */
#include "jbm/start/recovery.h"

enum recovery_reason recovery_decide(const struct recovery_in *in)
{
	if (in->tables)
		return RECOVERY_TABLES;
	if (in->asked)
		return RECOVERY_ASKED;
	if (in->loaded)
		return RECOVERY_LOADED;
	if (in->keys)
		return RECOVERY_KEYS;
	if (in->failing)
		return RECOVERY_FAILED;
	if (!in->image_ok)
		return RECOVERY_INSTALL;
	if (!in->intact)
		return RECOVERY_DAMAGED;
	return RECOVERY_NONE;
}

const char *recovery_key(enum recovery_reason r)
{
	switch (r) {
	case RECOVERY_TABLES:
		return "tables";
	case RECOVERY_ASKED:
		return "asked";
	case RECOVERY_LOADED:
		return "loaded";
	case RECOVERY_KEYS:
		return "keys";
	case RECOVERY_INSTALL:
		return "first";
	case RECOVERY_DAMAGED:
		return "image";
	case RECOVERY_FAILED:
		return "fails";
	default:
		return "none";
	}
}

const char *recovery_why(enum recovery_reason r)
{
	switch (r) {
	case RECOVERY_TABLES:
		return "The watch's backup boot table could not be set right.";
	case RECOVERY_ASKED:
		return "JanusOS asked for this menu.";
	case RECOVERY_LOADED:
		return "This JBM runs from RAM.";
	case RECOVERY_KEYS:
		return "The crown and the down key were held at power-on.";
	case RECOVERY_INSTALL:
		return "JanusOS is not installed yet.";
	case RECOVERY_DAMAGED:
		return "JanusOS in the flash is damaged.";
	case RECOVERY_FAILED:
		return "JanusOS did not start, several times in a row.";
	default:
		return "";
	}
}
