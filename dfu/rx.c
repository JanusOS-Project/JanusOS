// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The receiving end of the transfer, answering as SiFli's dfu_ctrl_ext_sol.c (SiFli's SDK) does
 * for a NAND part, the code image path only:
 *
 *   FILE_INIT       -> FILE_INIT_RSP    no resource files: we take none
 *   INIT_EXT        -> INIT_EXT_RSP     the control packet, see pkg.c; never a resume
 *   INIT_COMPLETED_EXT                  no answer
 *   per image:
 *     IMAGE_START   -> IMAGE_START_RSP  the sink makes room
 *     IMAGE_PACKET  -> IMAGE_PACKET_RSP every num_of_rsp packets and after the last; a packet
 *                                       out of order or with a wrong hash gets LINK_LOSE_CHECK
 *                                       instead, which tells the sender where to go on from;
 *                                       those out of order the sender sent before it saw it
 *                                       are dropped without a word, but those it waits for an
 *                                       answer to, every num_of_rsp-th and the last
 *     IMAGE_END     -> IMAGE_END_RSP    the image read back and checked against its signature
 *   TRANSMISSION_END -> END_IND
 *
 * Anything else, but our own backup messages, is not answered. One transfer at a time; a new
 * FILE_INIT or INIT_EXT in the middle of one starts over, as a sender does after a
 * disconnect. A sink that stops the transfer (-EINTR from begin() or write()), as its user
 * asked, has the sender told DFU_ERR_USER_REJECT in place of the answer, and the transfer ends
 * there.
 *
 * The progress is of the whole package, of the sum of its images' sizes.
 *
 * Every message, these and all others, passes one gate first (session.c), in dispatch(): without a
 * client the watch's user has allowed nothing is handled here. And everything goes out through
 * dfu_send(), encrypted, to such a client only.
 */
#include "crypto.h"
#include "dfu/session.h"
#include "dfu_internal.h"

#include <errno.h>
#include <string.h>

/* SiFli's OTA_CODE_VERSION, which FILE_INIT_RSP gives */
#define OTA_CODE_VERSION 2
/* Senders of version 102 and later number packets in 4 bytes (dfu_image_send_packet_v2_t) */
#define REMOTE_VERSION_V2 102
/* A packet the sender cannot get across this many times in a row ends the transfer */
#define MAX_RETRIES 3

enum state {
	/* Nothing under way */
	ST_IDLE,
	/* The control packet taken, INIT_COMPLETED_EXT next */
	ST_NEGOTIATED,
	/* Between images */
	ST_READY,
	/* Packets of an image coming */
	ST_IMAGE,
};

static struct {
	const struct dfu_link *link;
	const struct dfu_sink *sink;
	uint32_t remote_version;

	/* The message being put together from fragments, of one category, and one opened */
	uint8_t msg[DFU_MSG_MAX + DFU_SEAL];
	size_t want, have;
	bool assembling;
	uint8_t category;
	uint8_t opened[DFU_MSG_MAX];

	enum state state;
	/* The sink's prepare() took the package: end() is owed */
	bool active;
	struct dfu_pkg pkg;
	bool done[DFU_MAX_IMAGES];
	uint32_t total_bytes, done_bytes;

	/* The image whose packets are coming */
	size_t cur;
	uint32_t packets, received, num_rsp;
	unsigned int retries;
	/* A LINK_LOSE_CHECK sent, and no packet taken since */
	bool rewinding;

	uint8_t out[DFU_MSG_MAX];
	uint8_t sealed[DFU_MSG_MAX + DFU_SEAL];
	uint8_t frag[512];
} s;

/* What a message became, in fragments: whole, or a first one and as many others as it takes */
static int send_fragments(uint8_t category, const uint8_t *m, size_t total)
{
	const struct dfu_link *l = s.link;
	size_t off;
	int ret;

	s.frag[0] = category;
	if (total + 4 <= l->mtu) {
		s.frag[1] = DFU_FRAG_WHOLE;
		put_le16(&s.frag[2], (uint16_t)total);
		memcpy(&s.frag[4], m, total);
		return l->send(s.frag, total + 4, l->user);
	}
	s.frag[1] = DFU_FRAG_FIRST;
	put_le16(&s.frag[2], (uint16_t)total);
	memcpy(&s.frag[4], m, l->mtu - 4u);
	ret = l->send(s.frag, l->mtu, l->user);
	for (off = l->mtu - 4u; ret == 0 && off < total;) {
		size_t n = total - off;

		if (n > l->mtu - 2u)
			n = l->mtu - 2u;
		s.frag[1] = off + n == total ? DFU_FRAG_LAST : DFU_FRAG_MIDDLE;
		memcpy(&s.frag[2], m + off, n);
		ret = l->send(s.frag, n + 2, l->user);
		off += n;
	}
	return ret;
}

/* The message into s.out: its length, or -EINVAL without a link or if it is too long */
static int compose(uint16_t id, const void *body, size_t len)
{
	if (s.link == NULL || DFU_MSG_HDR + len > sizeof(s.out))
		return -EINVAL;
	put_le16(s.out, id);
	put_le16(s.out + 2, (uint16_t)len);
	if (len)
		memmove(s.out + DFU_MSG_HDR, body, len);
	return (int)(DFU_MSG_HDR + len);
}

int dfu_send_plain(uint16_t id, const void *body, size_t len)
{
	int n = compose(id, body, len);

	return n < 0 ? n : send_fragments(DFU_CATE, s.out, (size_t)n);
}

int dfu_send_sealed(uint16_t id, const void *body, size_t len)
{
	int n = compose(id, body, len);

	if (n >= 0)
		n = dfu_session_seal(s.out, (size_t)n, s.sealed);
	return n < 0 ? n : send_fragments(DFU_CATE_SEALED, s.sealed, (size_t)n);
}

int dfu_send(uint16_t id, const void *body, size_t len)
{
	if (!dfu_session_trusted())
		return -EPERM;
	return dfu_session_local() ? dfu_send_plain(id, body, len) : dfu_send_sealed(id, body, len);
}

static void reply_code(uint16_t id, uint16_t code)
{
	uint8_t b[2];

	put_le16(b, code);
	dfu_send(id, b, sizeof(b));
}

/* The transfer is over: tell the sink, once, and wait for a new one */
static void finish(int status)
{
	bool owed = s.active;

	s.state = ST_IDLE;
	s.active = false;
	if (owed)
		s.sink->end(status, s.sink->user);
}

static void on_file_init(const uint8_t *b, size_t len)
{
	uint8_t r[12] = { 0 };
	uint16_t vlen;

	if (len < 12)
		return;
	/* count, total length, phone type, version length, version */
	vlen = get_le16(&b[10]);
	s.remote_version = 0;
	if (vlen >= 4 && len >= 12u + vlen)
		s.remote_version = get_le32(&b[12]);
	if (s.state != ST_IDLE)
		finish(-ECANCELED);
	/* Resource files are not ours to take; SiFli's code 14 has the sender skip them */
	put_le16(&r[0], get_le32(&b[0]) || get_le32(&b[4]) ? DFU_ERR_UPDATING : DFU_ERR_NONE);
	r[8] = OTA_CODE_VERSION;
	dfu_send(DFU_MSG_FILE_INIT_RSP, r, sizeof(r));
}

static void on_init_ext(const uint8_t *b, size_t len)
{
	struct dfu_image imgs[DFU_MAX_IMAGES];
	uint8_t r[12] = { 0 };
	int code;

	if (s.state != ST_IDLE)
		finish(-ECANCELED);
	code = dfu_pkg_open(b, len, &s.pkg);
	if (code == DFU_ERR_NONE) {
		for (size_t i = 0; i < s.pkg.n; i++)
			imgs[i] = s.pkg.img[i].img;
		code = s.sink->prepare(imgs, s.pkg.n, s.sink->user);
		if (code < 0)
			code = DFU_ERR_GENERAL;
	}
	if (code == DFU_ERR_NONE) {
		s.state = ST_NEGOTIATED;
		s.active = true;
		memset(s.done, 0, sizeof(s.done));
		s.total_bytes = 0;
		s.done_bytes = 0;
		for (size_t i = 0; i < s.pkg.n; i++)
			s.total_bytes += s.pkg.img[i].img.size;
	}
	/* result, then resume, restart, packet, image, num_of_rsp, boot and version: all 0 */
	put_le16(r, (uint16_t)code);
	dfu_send(DFU_MSG_INIT_EXT_RSP, r, sizeof(r));
}

/* The package's image of that id; pkg.n if it has none */
static size_t find_image(uint8_t id)
{
	size_t i;

	for (i = 0; i < s.pkg.n; i++) {
		if (s.pkg.img[i].img.id == id)
			break;
	}
	return i;
}

static void on_image_start(const uint8_t *b, size_t len)
{
	uint8_t r[4] = { 0 };
	uint32_t length, packets, size;
	uint16_t code = DFU_ERR_PARAMETER_INVALID;
	int rc;
	size_t i;

	if (len < 10)
		return;
	length = get_le32(&b[0]);
	packets = get_le32(&b[4]);
	if (s.state != ST_READY) {
		code = DFU_ERR_UNEXPECT_STATE;
		goto out;
	}
	i = find_image(b[9]);
	if (i == s.pkg.n || s.done[i])
		goto out;
	/* The length the sender counts has every packet's hash and offset in it */
	size = s.pkg.img[i].img.size;
	if (packets != (size + DFU_PACKET_DATA - 1) / DFU_PACKET_DATA ||
	    length != size + packets * DFU_BODY_HDR)
		goto out;
	rc = s.sink->begin(b[9], size, s.sink->user);
	if (rc != 0) {
		code = rc == -EINTR ? DFU_ERR_USER_REJECT : DFU_ERR_FLASH;
		goto out;
	}
	s.state = ST_IMAGE;
	s.cur = i;
	s.packets = packets;
	s.received = 0;
	s.num_rsp = b[8];
	s.retries = 0;
	s.rewinding = false;
	code = DFU_ERR_NONE;
out:
	put_le16(r, code);
	dfu_send(DFU_MSG_IMAGE_START_RSP, r, sizeof(r));
	if (code != DFU_ERR_NONE)
		finish(code == DFU_ERR_USER_REJECT ? -EINTR :
		       code == DFU_ERR_FLASH	   ? -EIO :
						     -EPROTO);
}

/* Ask the sender to go on from the packet after the last one taken */
static void lose_check(void)
{
	uint8_t r[8] = { 0 };

	if (++s.retries > MAX_RETRIES) {
		reply_code(DFU_MSG_IMAGE_PACKET_RSP, DFU_ERR_MISS_PACKET);
		finish(-EPROTO);
		return;
	}
	s.rewinding = true;
	put_le16(&r[2], (uint16_t)s.num_rsp);
	put_le32(&r[4], s.received);
	dfu_send(DFU_MSG_LINK_LOSE_CHECK, r, sizeof(r));
}

static void on_image_packet(const uint8_t *b, size_t len)
{
	uint8_t hash[DFU_SHA256_LEN];
	uint32_t index, size, off, data, want;
	size_t head;
	uint8_t id;
	int rc;

	/* image id, index from 1 and size of what follows, in 6 bytes or, from v2, in 8 */
	if (s.remote_version >= REMOTE_VERSION_V2) {
		head = 8;
		if (len < head)
			return;
		index = get_le32(&b[0]);
		id = b[4];
		size = get_le16(&b[6]);
	} else {
		head = 6;
		if (len < head)
			return;
		id = b[0];
		index = get_le16(&b[2]);
		size = get_le16(&b[4]);
	}
	if (s.state != ST_IMAGE || id != s.pkg.img[s.cur].img.id) {
		reply_code(DFU_MSG_IMAGE_PACKET_RSP, DFU_ERR_UNEXPECT_STATE);
		finish(-EPROTO);
		return;
	}
	if (index != s.received + 1) {
		/*
		 * Sent before the sender saw the last LINK_LOSE_CHECK: dropped, as it goes back
		 * anyway. One it waits for an answer to is answered again, should the
		 * LINK_LOSE_CHECK have been lost.
		 */
		if (s.rewinding && index != s.packets && (s.num_rsp == 0 || index % s.num_rsp != 0))
			return;
		lose_check();
		return;
	}

	/* Every packet carries 2048 bytes of data but the last, which carries the rest */
	off = s.received * DFU_PACKET_DATA;
	want = s.pkg.img[s.cur].img.size - off;
	if (want > DFU_PACKET_DATA)
		want = DFU_PACKET_DATA;
	data = size - DFU_BODY_HDR;
	if (size < DFU_BODY_HDR || len != head + size || data != want ||
	    get_le32(&b[head + 32]) != off) {
		lose_check();
		return;
	}
	dfu_sha256(&b[head + DFU_BODY_HDR], data, hash);
	if (memcmp(hash, &b[head], sizeof(hash)) != 0) {
		lose_check();
		return;
	}
	rc = s.sink->write(id, off, &b[head + DFU_BODY_HDR], data, s.sink->user);
	if (rc != 0) {
		reply_code(DFU_MSG_IMAGE_PACKET_RSP,
			   rc == -EINTR ? DFU_ERR_USER_REJECT : DFU_ERR_FLASH);
		finish(rc == -EINTR ? -EINTR : -EIO);
		return;
	}
	s.received++;
	s.retries = 0;
	s.rewinding = false;
	s.done_bytes += data;
	if (s.sink->progress)
		s.sink->progress(s.done_bytes, s.total_bytes, s.sink->user);
	/* With num_of_rsp 0, as webota sends, only the last packet is answered */
	if ((s.num_rsp && s.received % s.num_rsp == 0) || s.received == s.packets)
		reply_code(DFU_MSG_IMAGE_PACKET_RSP, DFU_ERR_NONE);
}

/* Read the image back through the sink and check its signature against its hash */
static uint16_t verify(void)
{
	static uint8_t buf[DFU_PACKET_DATA];
	uint32_t size = s.pkg.img[s.cur].img.size;
	uint8_t id = s.pkg.img[s.cur].img.id, hash[DFU_SHA256_LEN];
	struct dfu_sha256 c;

	dfu_sha256_init(&c);
	for (uint32_t off = 0; off < size; off += DFU_PACKET_DATA) {
		uint32_t n = size - off < DFU_PACKET_DATA ? size - off : DFU_PACKET_DATA;

		if (s.sink->read(id, off, buf, n, s.sink->user) != 0)
			return DFU_ERR_FLASH;
		dfu_sha256_update(&c, buf, n);
	}
	dfu_sha256_final(&c, hash);
	return dfu_rsa_sha256_verify(dfu_sig_modulus, s.pkg.img[s.cur].sig, hash) != 0 ?
		       DFU_ERR_FW_INVALID :
		       0;
}

static void on_image_end(const uint8_t *b, size_t len)
{
	uint16_t code;

	if (len < 2)
		return;
	if (s.state != ST_IMAGE)
		code = DFU_ERR_UNEXPECT_STATE;
	else if (b[0] != s.pkg.img[s.cur].img.id || s.received != s.packets)
		code = DFU_ERR_PARAMETER_INVALID;
	else
		code = verify();
	reply_code(DFU_MSG_IMAGE_END_RSP, code);
	if (code == DFU_ERR_NONE) {
		s.done[s.cur] = true;
		s.state = ST_READY;
	} else {
		finish(code == DFU_ERR_FW_INVALID ? -EBADMSG :
		       code == DFU_ERR_FLASH	  ? -EIO :
						    -EPROTO);
	}
}

static void on_transmission_end(void)
{
	uint8_t r = DFU_ERR_NONE;

	if (s.state != ST_READY)
		r = DFU_ERR_UNEXPECT_STATE;
	for (size_t i = 0; r == DFU_ERR_NONE && i < s.pkg.n; i++) {
		if (!s.done[i])
			r = DFU_ERR_PARAMETER_INVALID;
	}
	dfu_send(DFU_MSG_END_IND, &r, sizeof(r));
	finish(r == DFU_ERR_NONE ? 0 : -EPROTO);
}

static void dispatch(bool sealed, const uint8_t *m, size_t len)
{
	uint16_t id, blen;
	const uint8_t *b = m + DFU_MSG_HDR;

	if (len < DFU_MSG_HDR)
		return;
	id = get_le16(m);
	blen = get_le16(m + 2);
	if (blen > len - DFU_MSG_HDR)
		return;
	if (!dfu_session_admits(sealed, id, b, blen))
		return;

	switch (id) {
	case DFU_MSG_FILE_INIT:
		on_file_init(b, blen);
		break;
	case DFU_MSG_INIT_EXT:
		on_init_ext(b, blen);
		break;
	case DFU_MSG_INIT_COMPLETED_EXT:
		if (s.state == ST_NEGOTIATED)
			s.state = ST_READY;
		break;
	case DFU_MSG_IMAGE_START:
		on_image_start(b, blen);
		break;
	case DFU_MSG_IMAGE_PACKET:
		on_image_packet(b, blen);
		break;
	case DFU_MSG_IMAGE_END:
		on_image_end(b, blen);
		break;
	case DFU_MSG_TRANSMISSION_END:
		on_transmission_end();
		break;
	case DFU_MSG_ABORT:
		finish(-ECANCELED);
		break;
	default:
		if (!dfu_info_handle(id, b, blen) && !dfu_remote_handle(id, b, blen) &&
		    !dfu_control_handle(id, b, blen) && !dfu_log_handle(id, b, blen) &&
		    !dfu_shell_handle(id, b, blen))
			dfu_backup_handle(id, b, blen);
		break;
	}
}

/* What the fragments of a category carried, whole */
static void arrived(uint8_t category, const uint8_t *m, size_t len)
{
	int n;

	if (category == DFU_CATE) {
		dispatch(false, m, len);
		return;
	}
	n = len <= sizeof(s.opened) + DFU_SEAL ? dfu_session_open(m, len, s.opened) : -1;
	if (n >= 0)
		dispatch(true, s.opened, (size_t)n);
}

int dfu_rx_start(const struct dfu_link *link, const struct dfu_sink *sink)
{
	if (s.link)
		return -EBUSY;
	if (link == NULL || link->send == NULL || link->mtu < 20 || link->mtu > sizeof(s.frag) ||
	    sink == NULL || sink->prepare == NULL || sink->begin == NULL || sink->write == NULL ||
	    sink->read == NULL || sink->end == NULL)
		return -EINVAL;
	memset(&s, 0, sizeof(s));
	s.link = link;
	s.sink = sink;
	dfu_session_begin(link->local);
	dfu_info_reset();
	dfu_remote_reset();
	dfu_log_reset();
	return 0;
}

bool dfu_rx_started(void)
{
	return s.link != NULL;
}

bool dfu_rx_busy(void)
{
	return dfu_rx_started() &&
	       (s.active || s.assembling || dfu_remote_subscribed() || dfu_session_busy());
}

bool dfu_rx_poll_needed(void)
{
	return dfu_rx_started() && (dfu_remote_subscribed() || dfu_log_subscribed());
}

size_t dfu_link_room(void)
{
	size_t head = 4 + DFU_MSG_HDR + (dfu_session_local() ? 0 : DFU_SEAL);

	return s.link != NULL && s.link->mtu > head ? s.link->mtu - head : 0;
}

void dfu_rx_stop(void)
{
	if (s.link == NULL)
		return;
	finish(-ECANCELED);
	dfu_session_end();
	s.link = NULL;
	s.sink = NULL;
}

void dfu_rx_disconnected(void)
{
	s.assembling = false;
	dfu_remote_reset();
	dfu_log_reset();
	if (s.link) {
		finish(-ECONNRESET);
		dfu_session_end();
	}
}

/*
 * One fragment, as SiFli's ble_serial_tran_set_cbk() takes them: a first fragment starts a
 * message of the length it gives, middle ones add to it, the last one hands it on if it adds
 * up. A fragment that does not fit drops the message; the sender's timeout deals with it.
 */
void dfu_rx_input(const void *buf, size_t len)
{
	const uint8_t *p = buf;
	size_t n;

	if (s.link == NULL || len < 2 || (p[0] != DFU_CATE && p[0] != DFU_CATE_SEALED))
		return;
	switch (p[1]) {
	case DFU_FRAG_WHOLE:
		s.assembling = false;
		if (len >= 4 && get_le16(&p[2]) <= len - 4)
			arrived(p[0], &p[4], get_le16(&p[2]));
		break;
	case DFU_FRAG_FIRST:
		s.assembling = false;
		if (len < 4)
			break;
		s.want = get_le16(&p[2]);
		s.category = p[0];
		n = len - 4;
		if (s.want > DFU_MSG_MAX + (s.category == DFU_CATE ? 0 : DFU_SEAL) || n > s.want)
			break;
		memcpy(s.msg, &p[4], n);
		s.have = n;
		s.assembling = true;
		break;
	case DFU_FRAG_MIDDLE:
	case DFU_FRAG_LAST:
		n = len - 2;
		if (!s.assembling || s.category != p[0] || s.have + n > s.want) {
			s.assembling = false;
			break;
		}
		memcpy(&s.msg[s.have], &p[2], n);
		s.have += n;
		if (p[1] == DFU_FRAG_LAST) {
			s.assembling = false;
			if (s.have == s.want)
				arrived(s.category, s.msg, s.have);
		}
		break;
	default:
		break;
	}
}
