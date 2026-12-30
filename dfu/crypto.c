// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The cryptography through PSA Crypto, see crypto.h. The keys are imported for each
 * call, volatile, and destroyed before it returns. AES in counter mode is done a block at a time
 * over ECB, the counter SiFli's, which carries only within its last four bytes where PSA's own
 * counter mode carries through all sixteen. A call that PSA Crypto fails leaves the output as
 * it was or zeroed, so that a hash or a check made from it does not match.
 */
#include "crypto.h"

#include <errno.h>
#include <string.h>

/* A signature's public exponent, 65537, as the DER of an INTEGER */
static const uint8_t s_e_der[] = { 0x02, 0x03, 0x01, 0x00, 0x01 };

/* Once, for every call: PSA Crypto's own init is idempotent */
static int ready(void)
{
	return psa_crypto_init() == PSA_SUCCESS ? 0 : -1;
}

void dfu_sha256_init(struct dfu_sha256 *c)
{
	c->op = psa_hash_operation_init();
	if (ready() == 0)
		(void)psa_hash_setup(&c->op, PSA_ALG_SHA_256);
}

void dfu_sha256_update(struct dfu_sha256 *c, const void *data, size_t len)
{
	(void)psa_hash_update(&c->op, data, len);
}

void dfu_sha256_final(struct dfu_sha256 *c, uint8_t out[DFU_SHA256_LEN])
{
	size_t n;

	if (psa_hash_finish(&c->op, out, DFU_SHA256_LEN, &n) != PSA_SUCCESS) {
		memset(out, 0, DFU_SHA256_LEN);
		(void)psa_hash_abort(&c->op);
	}
}

void dfu_sha256(const void *data, size_t len, uint8_t out[DFU_SHA256_LEN])
{
	size_t n;

	if (ready() != 0 ||
	    psa_hash_compute(PSA_ALG_SHA_256, data, len, out, DFU_SHA256_LEN, &n) != PSA_SUCCESS)
		memset(out, 0, DFU_SHA256_LEN);
}

static psa_key_id_t aes_key(const uint8_t key[32])
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t id = PSA_KEY_ID_NULL;

	if (ready() != 0)
		return PSA_KEY_ID_NULL;
	psa_set_key_type(&a, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&a, 256);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT);
	psa_set_key_algorithm(&a, PSA_ALG_ECB_NO_PADDING);
	if (psa_import_key(&a, key, 32, &id) != PSA_SUCCESS)
		return PSA_KEY_ID_NULL;
	return id;
}

static void block(psa_key_id_t id, const uint8_t in[16], uint8_t out[16])
{
	uint8_t tmp[16];
	size_t n;

	if (psa_cipher_encrypt(id, PSA_ALG_ECB_NO_PADDING, in, 16, tmp, sizeof(tmp), &n) !=
	    PSA_SUCCESS)
		memset(tmp, 0, sizeof(tmp));
	memcpy(out, tmp, 16);
}

void dfu_aes256_block(const uint8_t key[32], const uint8_t in[16], uint8_t out[16])
{
	psa_key_id_t id = aes_key(key);

	block(id, in, out);
	(void)psa_destroy_key(id);
}

void dfu_aes256_ctr(const uint8_t key[32], const uint8_t iv[16], uint8_t *buf, size_t len)
{
	psa_key_id_t id = aes_key(key);
	uint8_t ctr[16], ks[16];
	uint32_t count;

	memcpy(ctr, iv, sizeof(ctr));
	count = (uint32_t)ctr[12] << 24 | (uint32_t)ctr[13] << 16 | (uint32_t)ctr[14] << 8 |
		ctr[15];
	for (size_t off = 0; off < len; off += 16) {
		size_t n = len - off < 16 ? len - off : 16;

		block(id, ctr, ks);
		for (size_t i = 0; i < n; i++)
			buf[off + i] ^= ks[i];
		count++;
		ctr[12] = (uint8_t)(count >> 24);
		ctr[13] = (uint8_t)(count >> 16);
		ctr[14] = (uint8_t)(count >> 8);
		ctr[15] = (uint8_t)count;
	}
	(void)psa_destroy_key(id);
}

/*
 * The key of modulus n and exponent 65537 as PSA Crypto imports an RSA public key, the DER of
 * PKCS#1's RSAPublicKey: SEQUENCE { INTEGER n, INTEGER e }, n without its leading zeros, a zero
 * before it if its top bit is set. Its length, or 0 for a modulus of nothing but zeros.
 */
static size_t rsa_der(const uint8_t n[DFU_RSA_LEN], uint8_t der[DFU_RSA_LEN + 16])
{
	size_t skip = 0, nlen, ilen, seq;
	uint8_t *p = der;

	while (skip < DFU_RSA_LEN && n[skip] == 0)
		skip++;
	if (skip == DFU_RSA_LEN)
		return 0;
	nlen = DFU_RSA_LEN - skip;
	ilen = nlen + (n[skip] & 0x80 ? 1 : 0);
	/* The INTEGER's header, 2 to 4 bytes for at most 257 bytes */
	seq = (ilen >= 256 ? 4 : ilen >= 128 ? 3 : 2) + ilen + sizeof(s_e_der);
	*p++ = 0x30;
	*p++ = 0x82;
	*p++ = (uint8_t)(seq >> 8);
	*p++ = (uint8_t)seq;
	*p++ = 0x02;
	if (ilen >= 256) {
		*p++ = 0x82;
		*p++ = (uint8_t)(ilen >> 8);
	} else if (ilen >= 128) {
		*p++ = 0x81;
	}
	*p++ = (uint8_t)ilen;
	if (ilen > nlen)
		*p++ = 0;
	memcpy(p, n + skip, nlen);
	p += nlen;
	memcpy(p, s_e_der, sizeof(s_e_der));
	p += sizeof(s_e_der);
	return (size_t)(p - der);
}

int dfu_rsa_sha256_verify(const uint8_t n[DFU_RSA_LEN], const uint8_t sig[DFU_RSA_LEN],
			  const uint8_t hash[DFU_SHA256_LEN])
{
	const psa_algorithm_t alg = PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256);
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	uint8_t der[DFU_RSA_LEN + 16];
	psa_key_id_t id;
	psa_status_t rc;
	size_t len = rsa_der(n, der);

	if (len == 0 || ready() != 0)
		return -1;
	psa_set_key_type(&a, PSA_KEY_TYPE_RSA_PUBLIC_KEY);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_VERIFY_HASH);
	psa_set_key_algorithm(&a, alg);
	if (psa_import_key(&a, der, len, &id) != PSA_SUCCESS)
		return -1;
	rc = psa_verify_hash(id, alg, hash, DFU_SHA256_LEN, sig, DFU_RSA_LEN);
	(void)psa_destroy_key(id);
	return rc == PSA_SUCCESS ? 0 : -1;
}

/* ---- a client's session */

void dfu_wipe(void *p, size_t len)
{
	volatile uint8_t *b = p;

	while (len--)
		*b++ = 0;
}

int dfu_hash(const struct dfu_piece *p, size_t n, uint8_t out[DFU_SHA256_LEN])
{
	psa_hash_operation_t op = psa_hash_operation_init();
	psa_status_t rc = psa_crypto_init();
	size_t len;

	if (rc == PSA_SUCCESS)
		rc = psa_hash_setup(&op, PSA_ALG_SHA_256);
	for (size_t i = 0; rc == PSA_SUCCESS && i < n; i++)
		rc = psa_hash_update(&op, p[i].data, p[i].len);
	if (rc == PSA_SUCCESS)
		rc = psa_hash_finish(&op, out, DFU_SHA256_LEN, &len);
	(void)psa_hash_abort(&op);
	return rc == PSA_SUCCESS ? 0 : -EIO;
}

/* A volatile key for one use of alg, or PSA_KEY_ID_NULL, *rc then the reason */
static psa_key_id_t secret_key(psa_key_type_t type, psa_key_usage_t usage, psa_algorithm_t alg,
			       const uint8_t *key, size_t len, psa_status_t *rc)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_key_id_t id = PSA_KEY_ID_NULL;

	*rc = psa_crypto_init();
	if (*rc != PSA_SUCCESS)
		return PSA_KEY_ID_NULL;
	psa_set_key_type(&a, type);
	psa_set_key_usage_flags(&a, usage);
	psa_set_key_algorithm(&a, alg);
	*rc = psa_import_key(&a, key, len, &id);
	return *rc == PSA_SUCCESS ? id : PSA_KEY_ID_NULL;
}

int dfu_hmac(const uint8_t key[DFU_KEY_LEN], const struct dfu_piece *p, size_t n,
	     uint8_t out[DFU_SHA256_LEN])
{
	const psa_algorithm_t alg = PSA_ALG_HMAC(PSA_ALG_SHA_256);
	psa_mac_operation_t op = psa_mac_operation_init();
	psa_status_t rc;
	psa_key_id_t id = secret_key(PSA_KEY_TYPE_HMAC, PSA_KEY_USAGE_SIGN_MESSAGE, alg, key,
				     DFU_KEY_LEN, &rc);
	size_t len;

	if (rc == PSA_SUCCESS)
		rc = psa_mac_sign_setup(&op, id, alg);
	for (size_t i = 0; rc == PSA_SUCCESS && i < n; i++)
		rc = psa_mac_update(&op, p[i].data, p[i].len);
	if (rc == PSA_SUCCESS)
		rc = psa_mac_sign_finish(&op, out, DFU_SHA256_LEN, &len);
	(void)psa_mac_abort(&op);
	(void)psa_destroy_key(id);
	return rc == PSA_SUCCESS ? 0 : -EIO;
}

int dfu_hkdf(const uint8_t secret[DFU_KEY_LEN], const uint8_t salt[DFU_SHA256_LEN],
	     const char *info, uint8_t out[DFU_KEY_LEN])
{
	const psa_algorithm_t alg = PSA_ALG_HKDF(PSA_ALG_SHA_256);
	psa_key_derivation_operation_t op = psa_key_derivation_operation_init();
	psa_status_t rc;
	psa_key_id_t id = secret_key(PSA_KEY_TYPE_DERIVE, PSA_KEY_USAGE_DERIVE, alg, secret,
				     DFU_KEY_LEN, &rc);

	if (rc == PSA_SUCCESS)
		rc = psa_key_derivation_setup(&op, alg);
	if (rc == PSA_SUCCESS)
		rc = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt,
						    DFU_SHA256_LEN);
	if (rc == PSA_SUCCESS)
		rc = psa_key_derivation_input_key(&op, PSA_KEY_DERIVATION_INPUT_SECRET, id);
	if (rc == PSA_SUCCESS)
		rc = psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_INFO,
						    (const uint8_t *)info, strlen(info));
	if (rc == PSA_SUCCESS)
		rc = psa_key_derivation_output_bytes(&op, out, DFU_KEY_LEN);
	(void)psa_key_derivation_abort(&op);
	(void)psa_destroy_key(id);
	return rc == PSA_SUCCESS ? 0 : -EIO;
}

static int curve_result(psa_status_t rc)
{
	return rc == PSA_SUCCESS ? 0 : rc == PSA_ERROR_INVALID_ARGUMENT ? -EINVAL : -EIO;
}

static psa_key_id_t curve_key(const uint8_t private[DFU_KEY_LEN], psa_status_t *rc)
{
	return secret_key(PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1), PSA_KEY_USAGE_DERIVE,
			  PSA_ALG_ECDH, private, DFU_KEY_LEN, rc);
}

int dfu_p256_public(const uint8_t private[DFU_KEY_LEN], uint8_t public[DFU_P256_PUBLIC_LEN])
{
	psa_status_t rc;
	psa_key_id_t id = curve_key(private, &rc);
	size_t len;

	if (rc == PSA_SUCCESS)
		rc = psa_export_public_key(id, public, DFU_P256_PUBLIC_LEN, &len);
	(void)psa_destroy_key(id);
	return curve_result(rc);
}

int dfu_p256_agree(const uint8_t private[DFU_KEY_LEN], const uint8_t public[DFU_P256_PUBLIC_LEN],
		   uint8_t secret[DFU_KEY_LEN])
{
	psa_status_t rc;
	psa_key_id_t id;
	size_t len;

	/* PSA Crypto may take other forms of a point */
	if (public[0] != 4)
		return -EINVAL;
	id = curve_key(private, &rc);
	if (rc == PSA_SUCCESS)
		rc = psa_raw_key_agreement(PSA_ALG_ECDH, id, public, DFU_P256_PUBLIC_LEN, secret,
					   DFU_KEY_LEN, &len);
	(void)psa_destroy_key(id);
	return curve_result(rc);
}

int dfu_gcm_key(const uint8_t key[DFU_KEY_LEN], bool seal, psa_key_id_t *id)
{
	psa_status_t rc;

	*id = secret_key(PSA_KEY_TYPE_AES, seal ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT,
			 PSA_ALG_GCM, key, DFU_KEY_LEN, &rc);
	return rc == PSA_SUCCESS ? 0 : -EIO;
}

int dfu_gcm_seal(psa_key_id_t id, const uint8_t nonce[DFU_GCM_NONCE_LEN], const uint8_t *in,
		 size_t len, uint8_t *out)
{
	size_t n;

	return psa_aead_encrypt(id, PSA_ALG_GCM, nonce, DFU_GCM_NONCE_LEN, NULL, 0, in, len, out,
				len + DFU_GCM_TAG_LEN, &n) == PSA_SUCCESS ?
		       0 :
		       -EIO;
}

int dfu_gcm_open(psa_key_id_t id, const uint8_t nonce[DFU_GCM_NONCE_LEN], const uint8_t *in,
		 size_t len, uint8_t *out)
{
	size_t n;

	return psa_aead_decrypt(id, PSA_ALG_GCM, nonce, DFU_GCM_NONCE_LEN, NULL, 0, in, len, out,
				len - DFU_GCM_TAG_LEN, &n) == PSA_SUCCESS ?
		       0 :
		       -EBADMSG;
}
