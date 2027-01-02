// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system surfaces window management defines, in launcher order, see wm/wm.h.
 */
#include "wm/wm.h"

#include "../breathe/breathe.h"
#include "../heart/heart.h"
#include "../music/music.h"
#include "../settings/settings.h"
#include "../steps/steps.h"

static const struct apps_desc *const surfaces[] = {
	&settings_desc, &steps_desc, &breathe_desc, &music_desc, &heart_desc,
};

const struct apps_desc *const *wm_system_surfaces(size_t *count)
{
	*count = DC_ARRAY_SIZE(surfaces);
	return surfaces;
}
