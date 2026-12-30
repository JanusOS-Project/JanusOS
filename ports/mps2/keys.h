/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The crown and the keys, as a hand moves them. Private to the mps2 port, see keys.c.
 */
#ifndef PORTS_MPS2_KEYS_H
#define PORTS_MPS2_KEYS_H

#include <stdbool.h>

/* Turn the crown by so many detents more, positive as the crown's driver counts them */
void keys_turn(int detents);

/*
 * "crown down", "crown up", "side down" or "side up": press the key and hold it, or let it go.
 * False for anything else.
 */
bool keys_move(const char *args);

#endif /* PORTS_MPS2_KEYS_H */
