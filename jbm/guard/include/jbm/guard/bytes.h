/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Bytes as the flash, the tables and the packages have them, for JBM's layers above the
 * guard, which do not see Zephyr: little-endian numbers in a buffer, their CRC-32, and the helpers
 * of Zephyr's they used, by the same names: the smaller of two, an array's length, rounding up.
 */
#ifndef JBM_GUARD_BYTES_H
#define JBM_GUARD_BYTES_H

#include <stddef.h>
#include <stdint.h>

#ifndef MIN
/** The smaller of a and b, each evaluated twice. */
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef ARRAY_SIZE
/** An array's elements. */
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#ifndef DIV_ROUND_UP
/** n / d, rounded up. */
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#endif
#ifndef ROUND_UP
/** x rounded up to a multiple of align. */
#define ROUND_UP(x, align) (DIV_ROUND_UP(x, align) * (align))
#endif

/**
 * @brief A little-endian 16-bit number in a buffer.
 *
 * @param p Its first byte.
 *
 * @return The number.
 */
static inline uint16_t bytes_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

/**
 * @brief A little-endian 32-bit number in a buffer.
 *
 * @param p Its first byte.
 *
 * @return The number.
 */
static inline uint32_t bytes_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/**
 * @brief Put a 16-bit number into a buffer, little-endian.
 *
 * @param v The number.
 * @param p Where its first byte goes.
 */
static inline void bytes_put_le16(uint16_t v, uint8_t *p)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

/**
 * @brief Put a 32-bit number into a buffer, little-endian.
 *
 * @param v The number.
 * @param p Where its first byte goes.
 */
static inline void bytes_put_le32(uint32_t v, uint8_t *p)
{
	bytes_put_le16((uint16_t)v, p);
	bytes_put_le16((uint16_t)(v >> 16), p + 2);
}

/**
 * @brief The CRC-32 of len bytes at buf, IEEE's as zlib's, on from crc: 0 for the first bytes, the
 * last result for the next ones.
 *
 * @param crc 0, or the last result.
 * @param buf The bytes.
 * @param len How many.
 *
 * @return The CRC-32 so far.
 */
uint32_t bytes_crc32(uint32_t crc, const void *buf, size_t len);

#endif /* JBM_GUARD_BYTES_H */
