// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The control packet of a package, the body of INIT_EXT. As SiFli's middleware/dfu has it
 * (dfu_ctrl_request_init_handler_ext() and dfu_ctrl_ctrl_header_alloc()):
 *
 *   hash (32) | content, AES-256-CTR with the root key | signature of the content (256)
 *
 * and the content:
 *
 *   dfu_id (1) | HW version (4) | SDK version (4) | FW version (4) | image key (32) |
 *   length of what follows (2) | block size (2) | image count (1) |
 *   per image: signature (256) | length (4) | flags (2) | id (1)
 *
 * The hash is the SHA-256 of the content; the signatures are RSA-2048 PKCS#1 v1.5 over SHA-256, of
 * the content and of each image, the image's checked once all of it is in. The image key is for
 * images stored encrypted, which we do not take, so it is not read.
 */
#include "crypto.h"
#include "dfu_internal.h"

#include <string.h>

#define CONTENT_HEAD 50
#define IMAGE_ENTRY  263
#define CONTENT_MAX  (CONTENT_HEAD + DFU_MAX_IMAGES * IMAGE_ENTRY)

/* SiFli's DFU_ID_CODE and DFU_ID_CODE_MIX, the ones that carry code images */
#define DFU_ID_CODE_MIX 1
/* SiFli's DFU_FLAG_ENC: the image is kept encrypted on flash */
#define DFU_FLAG_ENC 1
/* SiFli's DFU_IMG_ID_MAX for a NAND part is 10: ours go one further, to DFU_IMG_SYS_SPARSE */
#define DFU_IMG_ID_MAX DFU_IMG_SYS_SPARSE

int dfu_pkg_open(const uint8_t *ctrl, size_t len, struct dfu_pkg *pkg)
{
	static uint8_t c[CONTENT_MAX];
	uint8_t iv[16] = { 0 }, hash[DFU_SHA256_LEN];
	size_t clen, hlen;

	if (len < DFU_SHA256_LEN + CONTENT_HEAD + DFU_RSA_LEN ||
	    len - DFU_SHA256_LEN - DFU_RSA_LEN > sizeof(c))
		return DFU_ERR_CONTROL_INVALID;
	clen = len - DFU_SHA256_LEN - DFU_RSA_LEN;
	memcpy(c, ctrl + DFU_SHA256_LEN, clen);

	/* The counter starts at the efuse's 8 bytes of key hash and zeros (dfu_get_counter()) */
	memcpy(iv, dfu_sig_hash, 8);
	dfu_aes256_ctr(dfu_root_key, iv, c, clen);
	dfu_sha256(c, clen, hash);
	if (memcmp(hash, ctrl, DFU_SHA256_LEN) != 0)
		return DFU_ERR_CONTROL_INVALID;
	if (dfu_rsa_sha256_verify(dfu_sig_modulus, ctrl + len - DFU_RSA_LEN, hash) != 0)
		return DFU_ERR_CONTROL_INVALID;

	memset(pkg, 0, sizeof(*pkg));
	pkg->dfu_id = c[0];
	pkg->hw_version = get_le32(&c[1]);
	pkg->sdk_version = get_le32(&c[5]);
	pkg->fw_version = get_le32(&c[9]);
	hlen = get_le16(&c[45]);
	pkg->n = c[49];
	if (pkg->dfu_id > DFU_ID_CODE_MIX)
		return DFU_ERR_CONTROL_INVALID;
	if (get_le16(&c[47]) != DFU_PACKET_DATA)
		return DFU_ERR_PARAMETER_INVALID;
	if (pkg->n == 0 || pkg->n > DFU_MAX_IMAGES || hlen != 3 + pkg->n * IMAGE_ENTRY ||
	    clen != CONTENT_HEAD + pkg->n * IMAGE_ENTRY)
		return DFU_ERR_CONTROL_INVALID;

	for (size_t i = 0; i < pkg->n; i++) {
		const uint8_t *e = &c[CONTENT_HEAD + i * IMAGE_ENTRY];

		pkg->img[i].img.size = get_le32(&e[256]);
		pkg->img[i].flag = get_le16(&e[260]);
		pkg->img[i].img.id = e[262];
		if (pkg->img[i].img.id > DFU_IMG_ID_MAX || pkg->img[i].img.size == 0)
			return DFU_ERR_PARAMETER_INVALID;
		for (size_t j = 0; j < i; j++) {
			if (pkg->img[j].img.id == pkg->img[i].img.id)
				return DFU_ERR_PARAMETER_INVALID;
		}
		/* An image kept encrypted needs the chip's key to be decrypted: none of ours */
		if (pkg->img[i].flag & DFU_FLAG_ENC)
			return DFU_ERR_FW_INVALID;
		/* Checked against the image once it is in (rx.c) */
		memcpy(pkg->img[i].sig, e, DFU_RSA_LEN);
	}
	return DFU_ERR_NONE;
}
