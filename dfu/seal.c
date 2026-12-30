// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Sealed messages, see seal.h. A number is used once under one key: it counts up from 1, a key is
 * one connection's and one direction's, and dfu_way_begin() alone sets it back.
 */
#include "seal.h"

#include "dfu_internal.h"

#include <errno.h>
#include <string.h>

#define NUMBER_LEN 8

_Static_assert(NUMBER_LEN + DFU_GCM_TAG_LEN == DFU_SEAL, "what sealing adds");

/* Four zeros and the number, as it is sent */
static void nonce_of(const uint8_t number[NUMBER_LEN], uint8_t nonce[DFU_GCM_NONCE_LEN])
{
	memset(nonce, 0, DFU_GCM_NONCE_LEN - NUMBER_LEN);
	memcpy(&nonce[DFU_GCM_NONCE_LEN - NUMBER_LEN], number, NUMBER_LEN);
}

void dfu_way_end(struct dfu_way *w)
{
	(void)psa_destroy_key(w->key);
	memset(w, 0, sizeof(*w));
}

int dfu_way_begin(struct dfu_way *w, const uint8_t key[DFU_KEY_LEN], bool seal)
{
	dfu_way_end(w);
	return dfu_gcm_key(key, seal, &w->key);
}

int dfu_way_seal(struct dfu_way *w, const uint8_t *in, size_t len, uint8_t *out)
{
	uint8_t nonce[DFU_GCM_NONCE_LEN];

	/* Counted before it is used, so that nothing that goes wrong uses it again */
	w->last++;
	put_le32(out, (uint32_t)w->last);
	put_le32(out + 4, (uint32_t)(w->last >> 32));
	nonce_of(out, nonce);
	if (dfu_gcm_seal(w->key, nonce, in, len, out + NUMBER_LEN) != 0)
		return -EIO;
	return (int)(len + DFU_SEAL);
}

int dfu_way_open(struct dfu_way *w, const uint8_t *in, size_t len, uint8_t *out)
{
	uint8_t nonce[DFU_GCM_NONCE_LEN];
	uint64_t number;

	if (len >= DFU_SEAL + DFU_MSG_HDR) {
		number = get_le32(in) | (uint64_t)get_le32(in + 4) << 32;
		nonce_of(in, nonce);
		if (number > w->last &&
		    dfu_gcm_open(w->key, nonce, in + NUMBER_LEN, len - NUMBER_LEN, out) == 0) {
			w->last = number;
			w->failures = 0;
			return (int)(len - DFU_SEAL);
		}
	}
	w->failures++;
	return -EBADMSG;
}
