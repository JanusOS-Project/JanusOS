/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the parts of the DFU receiver share: the messages, as SiFli's middleware/dfu numbers
 * them and our backup adds to them, the control packet once opened, and the way out.
 *
 * Two layers, as SiFli's serial transmission service has them. A write to the characteristic
 * is a fragment: a category byte (1 for DFU, 2 ours, a sealed message), a flag (0 whole, 1 first,
 * 2 middle, 3 last) and, on whole and first ones only, the message's length (2 bytes), then its
 * bytes. A message is its id (2 bytes), the length of its body (2 bytes) and the body. Sealed, it
 * is encrypted whole, with a number before it and a tag after it (session.c). Numbers are
 * little-endian.
 */
#ifndef JBM_DFU_INTERNAL_H
#define JBM_DFU_INTERNAL_H

#include "dfu/dfu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DFU_CATE	1
#define DFU_CATE_SEALED 2
#define DFU_FRAG_WHOLE	0
#define DFU_FRAG_FIRST	1
#define DFU_FRAG_MIDDLE 2
#define DFU_FRAG_LAST	3
#define DFU_MSG_HDR	4

/* The messages, SiFli's dfu_protocol_msg_id_t */
#define DFU_MSG_IMAGE_START	    6
#define DFU_MSG_IMAGE_START_RSP	    7
#define DFU_MSG_IMAGE_END	    8
#define DFU_MSG_IMAGE_END_RSP	    9
#define DFU_MSG_IMAGE_PACKET	    10
#define DFU_MSG_IMAGE_PACKET_RSP    11
#define DFU_MSG_TRANSMISSION_END    12
#define DFU_MSG_END_IND		    13
#define DFU_MSG_FILE_INIT	    21
#define DFU_MSG_FILE_INIT_RSP	    22
#define DFU_MSG_INIT_EXT	    32
#define DFU_MSG_INIT_EXT_RSP	    33
#define DFU_MSG_INIT_COMPLETED_EXT  34
#define DFU_MSG_LINK_LOSE_CHECK	    35
#define DFU_MSG_LINK_LOSE_CHECK_RSP 36
#define DFU_MSG_ABORT		    37

/* Ours, past SiFli's last (43): the backup, see backup.c */
#define DFU_MSG_BACKUP_INFO	 0x80
#define DFU_MSG_BACKUP_INFO_RSP	 0x81
#define DFU_MSG_BACKUP_READ	 0x82
#define DFU_MSG_BACKUP_PAGE	 0x83
#define DFU_MSG_BACKUP_READ_DONE 0x84
#define DFU_MSG_BACKUP_END	 0x86
#define DFU_MSG_BACKUP_END_RSP	 0x87
/* Ours too: what the watch is, see info.c */
#define DFU_MSG_DEVICE_INFO	0x88
#define DFU_MSG_DEVICE_INFO_RSP 0x89
/* And JBM's screen and buttons, see remote.c */
#define DFU_MSG_VIEW_GET   0x8a
#define DFU_MSG_VIEW	   0x8b
#define DFU_MSG_ANSWER	   0x8c
#define DFU_MSG_ANSWER_RSP 0x8d
/* And the program told to restart, see control.c */
#define DFU_MSG_REBOOT	   0x8e
#define DFU_MSG_REBOOT_RSP 0x8f
/* And the program's log and its last crash, see log.c */
#define DFU_MSG_LOG_SUBSCRIBE	  0x90
#define DFU_MSG_LOG_SUBSCRIBE_RSP 0x91
#define DFU_MSG_LOG_DATA	  0x92
#define DFU_MSG_CRASH_GET	  0x93
#define DFU_MSG_CRASH		  0x94
/* And a command line, see shell.c */
#define DFU_MSG_SHELL_RUN    0x95
#define DFU_MSG_SHELL_RESULT 0x96
#define DFU_MSG_RESOURCE     0x97
#define DFU_MSG_RESOURCE_RSP 0x98
/* And who may ask for all of these, see session.c */
#define DFU_MSG_PAIR	     0x99
#define DFU_MSG_PAIR_REPLY   0x9a
#define DFU_MSG_PAIR_NONCE   0x9b
#define DFU_MSG_PAIR_NUMBER  0x9c
#define DFU_MSG_SESSION	     0x9d
#define DFU_MSG_RESUME	     0x9e
#define DFU_MSG_RESUME_REPLY 0x9f

/* A packet's body ahead of its data: SHA-256 of the data (32 bytes), offset in the image */
#define DFU_BODY_HDR 36
/* The largest message: a backup page of 4096 bytes and 256 spare bytes, past a 16-byte head */
#define DFU_MSG_MAX (DFU_MSG_HDR + 16 + 4096 + 256)
/* What sealing adds to a message: its number (8 bytes) and the tag (16) */
#define DFU_SEAL 24

/* SiFli's sifli02 keys, keys.c */
extern const uint8_t dfu_root_key[32];
extern const uint8_t dfu_sig_hash[32];
extern const uint8_t dfu_sig_modulus[256];

/* A control packet, opened and checked */
struct dfu_pkg {
	uint8_t dfu_id;
	uint32_t hw_version, sdk_version, fw_version;
	size_t n;
	struct {
		struct dfu_image img;
		uint16_t flag;
		/* The image's signature, RSA-2048 over its SHA-256 */
		uint8_t sig[256];
	} img[DFU_MAX_IMAGES];
};

/*
 * Open a control packet: decrypt it with the root key, check its hash and its signature, and
 * read what it lists, each image's signature checked as well. 0, or the DFU_ERR_* the sender
 * is told. ctrl is not changed.
 */
int dfu_pkg_open(const uint8_t *ctrl, size_t len, struct dfu_pkg *pkg);

/*
 * Send a message of id and body, in as many notifications as it takes, sealed but on a local link:
 * the one way out for everything but the messages below. 0, or <0: -EPERM without a trusted client
 */
int dfu_send(uint16_t id, const void *body, size_t len);

/*
 * The same in the plain, to anybody: only what anybody may know, DEVICE_INFO's answer, the steps of
 * a session and that a client is not trusted
 */
int dfu_send_plain(uint16_t id, const void *body, size_t len);
/* And sealed to a client that is not trusted, which is told why: the session's own */
int dfu_send_sealed(uint16_t id, const void *body, size_t len);

/*
 * The gate, session.c: whether a message may be handled, for every one that comes in, before
 * anything else sees it. Those of the session it handles itself, and it answers those refused.
 */
bool dfu_session_admits(bool sealed, uint16_t id, const uint8_t *body, size_t len);

/*
 * A sealed message, its number and tag included, into the message, up to DFU_MSG_MAX bytes, apart
 * from in: its length, or <0 if it is not to be taken. in has at most DFU_MSG_MAX + DFU_SEAL
 */
int dfu_session_open(const uint8_t *in, size_t len, uint8_t *out);

/* A message sealed for the client, DFU_SEAL bytes longer, apart from in: its length, or <0 */
int dfu_session_seal(const uint8_t *in, size_t len, uint8_t *out);

/* A link is started, local as dfu_link has it, and its peer gone, or it stopped */
void dfu_session_begin(bool local);
void dfu_session_end(void);
bool dfu_session_local(void);

/* An exchange or a question is under way */
bool dfu_session_busy(void);

/* DEVICE_INFO's flags of the session's */
uint8_t dfu_session_flags(void);

/*
 * A message of ours, the backup's: true if it was one. Called by the receiver for every
 * message it has no use for itself.
 */
bool dfu_backup_handle(uint16_t id, const uint8_t *body, size_t len);

/* The same for DEVICE_INFO, info.c; and the sender's model forgotten, at dfu_rx_start() */
bool dfu_info_handle(uint16_t id, const uint8_t *body, size_t len);
void dfu_info_reset(void);

/*
 * The same for VIEW_GET and ANSWER, remote.c; and the page's asking forgotten, at
 * dfu_rx_start() and as the sender goes
 */
bool dfu_remote_handle(uint16_t id, const uint8_t *body, size_t len);
void dfu_remote_reset(void);
bool dfu_remote_subscribed(void);

/* The same for REBOOT, control.c */
bool dfu_control_handle(uint16_t id, const uint8_t *body, size_t len);

/*
 * The same for LOG_SUBSCRIBE and CRASH_GET, log.c; and the subscription dropped, at
 * dfu_rx_start() and as the sender goes
 */
bool dfu_log_handle(uint16_t id, const uint8_t *body, size_t len);
void dfu_log_reset(void);
bool dfu_log_subscribed(void);

/* The same for SHELL_RUN, shell.c */
bool dfu_shell_handle(uint16_t id, const uint8_t *body, size_t len);

/* The bytes of a message's body that one notification has room for now, 0 without a link */
size_t dfu_link_room(void);

/* Whether dfu_rx_start() was called, and dfu_rx_stop() not since */
bool dfu_rx_started(void);

/* CRC-32 of IEEE 802.3, as zlib has it, carried on from crc (0 to start) */
uint32_t dfu_crc32(uint32_t crc, const void *data, size_t len);

static inline uint16_t get_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline void put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

#endif /* JBM_DFU_INTERNAL_H */
