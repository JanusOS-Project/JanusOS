// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Which JanusOS to start, see boot/select.h.
 */
#include "boot/select.h"

#include <stddef.h>

uint8_t boot_sys_owner(const struct boot_rec_state *rec)
{
	uint8_t owner = BOOT_TARGET_NONE;

	for (uint8_t t = BOOT_TARGET_JANUS_A; t <= BOOT_TARGET_JANUS_B; t++) {
		const struct boot_slot *s = &rec->slot[t];

		if (!s->image_ok || s->sys.len == 0)
			continue;
		if (owner == BOOT_TARGET_NONE || s->image_seq > rec->slot[owner].image_seq)
			owner = t;
	}
	return owner;
}

/* JanusOS's slot with the latest image that may start, BOOT_TARGET_NONE for none; not skip */
static uint8_t latest(const struct boot_rec_state *rec, uint8_t skip)
{
	uint8_t best = BOOT_TARGET_NONE;
	uint8_t owner = boot_sys_owner(rec);

	for (uint8_t t = BOOT_TARGET_JANUS_A; t <= BOOT_TARGET_JANUS_B; t++) {
		const struct boot_slot *s = &rec->slot[t];

		if (t == skip || !s->image_ok || s->abandoned)
			continue;
		/* Its /sys overwritten by a later one's, another image of /sys */
		if (s->sys.len != 0 && t != owner &&
		    (s->sys.len != rec->slot[owner].sys.len ||
		     s->sys.crc != rec->slot[owner].sys.crc))
			continue;
		if (best == BOOT_TARGET_NONE || s->image_seq > rec->slot[best].image_seq)
			best = t;
	}
	return best;
}

void boot_select(const struct boot_rec_state *rec, const struct boot_state *bs, unsigned int limit,
		 struct boot_pick *pick)
{
	uint8_t t;

	pick->start = BOOT_TARGET_NONE;
	pick->trial = false;
	pick->why = 0;
	pick->abandon = BOOT_TARGET_NONE;
	if (bs->recovery) {
		pick->why = BOOT_MENU_ASKED;
		return;
	}
	t = latest(rec, BOOT_TARGET_NONE);
	/* The failures counted are of the slot they were counted for */
	if (t != BOOT_TARGET_NONE && bs->trying == t && bs->fails >= limit) {
		if (rec->slot[t].confirmed) {
			pick->why = BOOT_MENU_FAILING;
			return;
		}
		pick->abandon = t;
		t = latest(rec, t);
	}
	if (t == BOOT_TARGET_NONE) {
		pick->why = BOOT_MENU_NONE;
		return;
	}
	pick->start = t;
	pick->trial = !rec->slot[t].confirmed;
}
