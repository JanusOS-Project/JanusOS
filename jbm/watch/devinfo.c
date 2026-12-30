// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The device info block, see devinfo.h.
 */
#include "jbm/watch/devinfo.h"

#include "jbm/guard/bytes.h"
#include "jbm/guard/region.h"

#include <errno.h>
#include <string.h>

#define PAGE REGION_PAGE

#define FORMAT	    1
#define OFF_FORMAT  4
#define OFF_LENGTH  6
#define OFF_NAME    8
#define OFF_TYPE    40
#define OFF_VERSION 44
#define OFF_ID_LEN  60
#define OFF_ID	    61
#define OFF_INST    72
#define OFF_CRC	    120

_Static_assert(OFF_INST + DEVINFO_JBM == OFF_CRC, "JBM's version ends at the CRC");

static uint8_t s_page[PAGE];

/* The text at p of max bytes, NUL-terminated within them, into out */
static bool text(char *out, const uint8_t *p, size_t max)
{
	if (memchr(p, '\0', max) == NULL)
		return false;
	memcpy(out, p, max);
	return true;
}

/* src into the zeroed max bytes at p, cut to leave its NUL */
static void put_text(uint8_t *p, const char *src, size_t max)
{
	const char *end = memchr(src, '\0', max - 1);

	memcpy(p, src, end ? (size_t)(end - src) : max - 1);
}

int devinfo_read(struct devinfo *d)
{
	int rc = region_read(REGION_DEVINFO, 0, s_page, OFF_CRC + 4);

	if (rc != 0)
		return rc;
	if (memcmp(s_page, "JDEV", 4) != 0 || bytes_le16(&s_page[OFF_FORMAT]) != FORMAT ||
	    bytes_le16(&s_page[OFF_LENGTH]) != OFF_CRC ||
	    bytes_le32(&s_page[OFF_CRC]) != bytes_crc32(0, s_page, OFF_CRC))
		return -ENOENT;
	memset(d, 0, sizeof(*d));
	if (!text(d->name, &s_page[OFF_NAME], sizeof(d->name)) ||
	    !text(d->version, &s_page[OFF_VERSION], sizeof(d->version)) ||
	    !text(d->jbm, &s_page[OFF_INST], sizeof(d->jbm)) ||
	    s_page[OFF_ID_LEN] > sizeof(d->nand_id))
		return -ENOENT;
	d->type_id = bytes_le32(&s_page[OFF_TYPE]);
	d->nand_id_len = s_page[OFF_ID_LEN];
	memcpy(d->nand_id, &s_page[OFF_ID], d->nand_id_len);
	return 0;
}

const uint8_t *devinfo_encode(const struct devinfo *d, size_t *len)
{
	memset(s_page, 0xff, sizeof(s_page));
	memset(s_page, 0, OFF_CRC);
	memcpy(s_page, "JDEV", 4);
	bytes_put_le16(FORMAT, &s_page[OFF_FORMAT]);
	bytes_put_le16(OFF_CRC, &s_page[OFF_LENGTH]);
	put_text(&s_page[OFF_NAME], d->name, sizeof(d->name));
	bytes_put_le32(d->type_id, &s_page[OFF_TYPE]);
	put_text(&s_page[OFF_VERSION], d->version, sizeof(d->version));
	s_page[OFF_ID_LEN] = MIN(d->nand_id_len, sizeof(d->nand_id));
	memcpy(&s_page[OFF_ID], d->nand_id, s_page[OFF_ID_LEN]);
	put_text(&s_page[OFF_INST], d->jbm, sizeof(d->jbm));
	bytes_put_le32(bytes_crc32(0, s_page, OFF_CRC), &s_page[OFF_CRC]);
	*len = sizeof(s_page);
	return s_page;
}
