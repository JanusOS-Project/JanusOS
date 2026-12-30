/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The cryptography a SiFli DFU package needs, through PSA Crypto (crypto.c, Zephyr's
 * TF-PSA-Crypto): SHA-256, AES-256 in counter mode to open the control packet, and RSA-2048
 * PKCS#1 v1.5 signatures over SHA-256 checked. And what a client's session needs (session.c):
 * P-256, HMAC and HKDF with SHA-256, and AES-256-GCM. Each function works on what it is given and
 * keeps nothing, but for the keys of dfu_gcm_key(), which are the caller's to destroy. A driver of
 * the chip's AES and hash engines under PSA Crypto would stand in for the software ones.
 *
 * Those of a package leave a hash or a check that does not match if PSA Crypto fails. Those of the
 * session say so: a secret made of zeros must never be used.
 */
#ifndef JBM_DFU_CRYPTO_H
#define JBM_DFU_CRYPTO_H

#include <psa/crypto.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DFU_SHA256_LEN 32
#define DFU_RSA_LEN    256

struct dfu_sha256 {
	psa_hash_operation_t op;
};

void dfu_sha256_init(struct dfu_sha256 *c);
void dfu_sha256_update(struct dfu_sha256 *c, const void *data, size_t len);
void dfu_sha256_final(struct dfu_sha256 *c, uint8_t out[DFU_SHA256_LEN]);
void dfu_sha256(const void *data, size_t len, uint8_t out[DFU_SHA256_LEN]);

/* One AES-256 block, encrypted; out may be in */
void dfu_aes256_block(const uint8_t key[32], const uint8_t in[16], uint8_t out[16]);

/*
 * AES-256 in counter mode over buf, in place: the counter block starts at iv and its last four
 * bytes count up, big-endian, every 16 bytes, as SiFli's engine does
 */
void dfu_aes256_ctr(const uint8_t key[32], const uint8_t iv[16], uint8_t *buf, size_t len);

/*
 * Whether sig is an RSA-2048 PKCS#1 v1.5 signature over SHA-256 of hash, by the key of modulus n
 * and exponent 65537, both big-endian: 0, or -1 if it is not
 */
int dfu_rsa_sha256_verify(const uint8_t n[DFU_RSA_LEN], const uint8_t sig[DFU_RSA_LEN],
			  const uint8_t hash[DFU_SHA256_LEN]);

#define DFU_KEY_LEN	    32
#define DFU_P256_PUBLIC_LEN 65
#define DFU_GCM_NONCE_LEN   12
#define DFU_GCM_TAG_LEN	    16

/* What is hashed or signed, in pieces one after the other */
struct dfu_piece {
	const void *data;
	size_t len;
};

/* SHA-256 of n pieces. 0, or -EIO */
int dfu_hash(const struct dfu_piece *p, size_t n, uint8_t out[DFU_SHA256_LEN]);

/* HMAC-SHA-256 of n pieces. 0, or -EIO */
int dfu_hmac(const uint8_t key[DFU_KEY_LEN], const struct dfu_piece *p, size_t n,
	     uint8_t out[DFU_SHA256_LEN]);

/* HKDF-SHA-256, 32 bytes of it, info a text without its NUL. 0, or -EIO */
int dfu_hkdf(const uint8_t secret[DFU_KEY_LEN], const uint8_t salt[DFU_SHA256_LEN],
	     const char *info, uint8_t out[DFU_KEY_LEN]);

/*
 * The public key of a private one, 04 | X | Y. 0; -EINVAL if it is none, 0 or not below the curve's
 * order, which random bytes are once in 2^32 times; -EIO
 */
int dfu_p256_public(const uint8_t private[DFU_KEY_LEN], uint8_t public[DFU_P256_PUBLIC_LEN]);

/* The shared point's X. 0; -EINVAL if public is not a point of the curve in the form above; -EIO */
int dfu_p256_agree(const uint8_t private[DFU_KEY_LEN], const uint8_t public[DFU_P256_PUBLIC_LEN],
		   uint8_t secret[DFU_KEY_LEN]);

/* An AES-256-GCM key to seal with, or to open: until psa_destroy_key(). 0, or -EIO */
int dfu_gcm_key(const uint8_t key[DFU_KEY_LEN], bool seal, psa_key_id_t *id);

/* len bytes sealed into out, len + DFU_GCM_TAG_LEN of them, apart from in. 0, or -EIO */
int dfu_gcm_seal(psa_key_id_t id, const uint8_t nonce[DFU_GCM_NONCE_LEN], const uint8_t *in,
		 size_t len, uint8_t *out);

/*
 * The opposite: len bytes, tag included, into len - DFU_GCM_TAG_LEN at out, apart from in. 0, or
 * -EBADMSG, and then out has nothing to be used
 */
int dfu_gcm_open(psa_key_id_t id, const uint8_t nonce[DFU_GCM_NONCE_LEN], const uint8_t *in,
		 size_t len, uint8_t *out);

/* Zeros over a secret that is no longer needed, which the compiler does not leave out */
void dfu_wipe(void *p, size_t len);

#endif /* JBM_DFU_CRYPTO_H */
