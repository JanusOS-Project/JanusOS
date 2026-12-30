/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Sealed messages, one direction of one connection: a sequence number (8 bytes), the message
 * encrypted with AES-256-GCM, and its tag (16), as in docs/architecture/link-session.md.
 */
#ifndef JBM_DFU_SEAL_H
#define JBM_DFU_SEAL_H

#include "crypto.h"

/* Messages not taken one after the other, after which the connection is to be ended */
#define DFU_WAY_FAILURES 8

/* All zeros before the first use, and after dfu_way_end() */
struct dfu_way {
	psa_key_id_t key;
	/* The number of the last message sealed, or taken */
	uint64_t last;
	/* Those not taken since then */
	unsigned int failures;
};

/* Start it with a key of its own, to seal with or to open, in place of what it was. 0, or -EIO */
int dfu_way_begin(struct dfu_way *w, const uint8_t key[DFU_KEY_LEN], bool seal);

/* Its key is destroyed */
void dfu_way_end(struct dfu_way *w);

/* The next message of len bytes into out, DFU_SEAL more, apart from in: their number, or -EIO */
int dfu_way_seal(struct dfu_way *w, const uint8_t *in, size_t len, uint8_t *out);

/*
 * A sealed message of len bytes into out, DFU_SEAL fewer, apart from in: their number. -EBADMSG,
 * counted, for one that must not be taken: too short, changed, not the client's, or not newer than
 * the last one
 */
int dfu_way_open(struct dfu_way *w, const uint8_t *in, size_t len, uint8_t *out);

#endif /* JBM_DFU_SEAL_H */
