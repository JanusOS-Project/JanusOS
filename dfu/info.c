// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the watch is, our own message on the DFU link: the web page asks before it sends
 * anything, to check the watch against the model the user picked, and says which one that is.
 *
 *   DEVICE_INFO      (model picked)             -> DEVICE_INFO_RSP
 *
 * DEVICE_INFO: the length of the model's name (1), the name (ASCII, up to 23, as
 * tools/webota/src/watches.js has them); length 0 if none was picked. An empty body is as
 * length 0.
 *
 * DEVICE_INFO_RSP, 332 bytes: result (2), version (2), the model the program takes the
 * watch for (24, NUL-padded), the program's version (32, NUL-padded), ID length (1), ID (8),
 * the program answering (1, DFU_INFO_*: 0 JBM, as the first JBMs left
 * it), ftab length (2), the first bytes of the ftab in effect, the backup's where that reads, else
 * the one's at 0x0 (260, zeros past the length).
 * Result 0, or DFU_ERR_NOT_READY with nothing past the version: the program has not said yet
 * (ask again). Version 1, or 2 from a program built since /sys in pages (DFU_IMG_SYS_SPARSE)
 * came: the page sends it only to one of 2 or later, which takes it if it is JBM that
 * writes the flash, and refuses it as it opens the package if not, JanusOS or JBM
 * that only reads. Version 3, of the programs that took /sys in blocks, is not given any more.
 * Version 4, 348 bytes, adds the chip's geometry past the ftab: page size, spare size, pages a
 * block, blocks (4 each), all 0 where the program does not read the chip. The page sizes the
 * whole-chip backup from it before it starts; one older says no size. Version 5, 349 bytes,
 * adds flags (1) past the geometry, DFU_INFO_*: bit 0 the program takes a program to load into
 * RAM; the page offers the load only where it is set, so never to one older. Version 6, 962
 * bytes, adds past the flags the program's whole version (48, NUL-padded), as long as it is,
 * the first 31 bytes of it in the field of 32 before; what the watch's own firmware says of the
 * watch, as JBM read it: its name (32), its number of the model (4) and its version
 * (16), "" and 0 if nothing was read; and its partitions: their count (1), then 16 of the name
 * (24, NUL-padded), offset and size in the NAND (4 each), those past the count all 0. Version 7,
 * 1010 bytes, adds past them the version of the JBM beside the JanusOS that answers (48,
 * NUL-padded), the version alone: "0.0.2". It is "" where JanusOS does not know it, which it does
 * not in the first seconds after its start either: the answer does not wait, and who asks again
 * later hears it. From JBM it is always "", as its own is the program's version.
 *
 * It is the one question a client may ask that the watch's user has not allowed (session.c), and
 * the flags say that there is a session to be had.
 */
#include "dfu/session.h"
#include "dfu_internal.h"

#include <errno.h>
#include <string.h>

#define INFO_VERSION 7
#define RSP_V5	     (4 + DFU_INFO_NAME + DFU_INFO_VERSION + 1 + 8 + 1 + 2 + DFU_INFO_FTAB + 16 + 1)
#define PART_SIZE    (DFU_INFO_PART_NAME + 8)
#define RSP_V6                                                                                     \
	(RSP_V5 + DFU_INFO_VERSION_FULL + DFU_INFO_VENDOR_NAME + 4 + DFU_INFO_VENDOR_VERSION + 1 + \
	 DFU_INFO_PARTS * PART_SIZE)
#define RSP_SIZE (RSP_V6 + DFU_INFO_VERSION_FULL)

_Static_assert(RSP_V6 == 962 && RSP_SIZE == 1010, "DEVICE_INFO_RSP of versions 6 and 7");

static struct {
	/* Another thread may replace it while an answer is made: read once for each */
	const struct dfu_device_info *_Atomic info;
	char peer[DFU_INFO_NAME];
} s;

static void on_info(const uint8_t *body, size_t len)
{
	const struct dfu_device_info *i = s.info;
	uint8_t r[RSP_SIZE] = { 0 };
	uint8_t *p = &r[4];
	size_t n = len > 0 ? body[0] : 0;

	/* Cut to what came, and to the buffer: a name that long is none JBM knows */
	if (len > 0 && n > len - 1)
		n = len - 1;
	if (n > DFU_INFO_NAME - 1)
		n = DFU_INFO_NAME - 1;
	memcpy(s.peer, &body[1], n);
	s.peer[n] = '\0';

	put_le16(&r[0], i ? DFU_ERR_NONE : DFU_ERR_NOT_READY);
	put_le16(&r[2], INFO_VERSION);
	if (i) {
		memcpy(p, i->model, DFU_INFO_NAME);
		p += DFU_INFO_NAME;
		/* Cut to the field, its NUL kept: the whole of it follows */
		memcpy(p, i->version, DFU_INFO_VERSION - 1);
		p += DFU_INFO_VERSION;
		*p++ = i->nand_id_len;
		memcpy(p, i->nand_id, i->nand_id_len);
		p += 8;
		*p++ = i->program;
		put_le16(p, i->ftab_len);
		memcpy(p + 2, i->ftab, i->ftab_len);
		p += 2 + DFU_INFO_FTAB;
		put_le32(p, i->page_size);
		put_le32(p + 4, i->spare_size);
		put_le32(p + 8, i->pages_per_block);
		put_le32(p + 12, i->blocks);
		p[16] = i->flags | dfu_session_flags();
		p += 17;
		memcpy(p, i->version, DFU_INFO_VERSION_FULL);
		p += DFU_INFO_VERSION_FULL;
		memcpy(p, i->vendor_name, DFU_INFO_VENDOR_NAME);
		p += DFU_INFO_VENDOR_NAME;
		put_le32(p, i->vendor_type_id);
		p += 4;
		memcpy(p, i->vendor_version, DFU_INFO_VENDOR_VERSION);
		p += DFU_INFO_VENDOR_VERSION;
		*p++ = i->parts;
		for (uint8_t n = 0; n < i->parts; n++, p += PART_SIZE) {
			memcpy(p, i->part[n].name, DFU_INFO_PART_NAME);
			put_le32(p + DFU_INFO_PART_NAME, i->part[n].base);
			put_le32(p + DFU_INFO_PART_NAME + 4, i->part[n].size);
		}
		/* Past the room for all of the partitions, however many there are */
		memcpy(&r[RSP_V6], i->boot_manager, DFU_INFO_VERSION_FULL);
	}
	/* Anybody may ask: sealed to who asked so, and in the plain to all others */
	if (dfu_session_trusted())
		dfu_send(DFU_MSG_DEVICE_INFO_RSP, r, sizeof(r));
	else
		dfu_send_plain(DFU_MSG_DEVICE_INFO_RSP, r, sizeof(r));
}

bool dfu_info_handle(uint16_t id, const uint8_t *body, size_t len)
{
	if (id != DFU_MSG_DEVICE_INFO)
		return false;
	on_info(body, len);
	return true;
}

void dfu_info_reset(void)
{
	s.peer[0] = '\0';
}

int dfu_set_device_info(const struct dfu_device_info *info)
{
	if (info != NULL &&
	    (memchr(info->model, '\0', sizeof(info->model)) == NULL ||
	     memchr(info->version, '\0', sizeof(info->version)) == NULL ||
	     memchr(info->vendor_name, '\0', sizeof(info->vendor_name)) == NULL ||
	     memchr(info->vendor_version, '\0', sizeof(info->vendor_version)) == NULL ||
	     memchr(info->boot_manager, '\0', sizeof(info->boot_manager)) == NULL ||
	     info->parts > DFU_INFO_PARTS || info->nand_id_len > sizeof(info->nand_id) ||
	     info->ftab_len > sizeof(info->ftab) || info->program > DFU_INFO_JANUS))
		return -EINVAL;
	s.info = info;
	return 0;
}

const char *dfu_peer_model(void)
{
	return s.peer;
}
