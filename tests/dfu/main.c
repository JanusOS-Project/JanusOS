// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * DFU receiver tests: the cryptography on known vectors, then recordings of webota's sender
 * (tools/webota/record.mjs, run against a stand-in that answers as the receiver should)
 * played to dfu, each with a sink in RAM that keeps NAND's rule of one write a byte.
 * The recordings are in rec/, one per scenario; their images are the patterns below, which
 * record.mjs makes the same.
 */
#include "common/check.h"
#include "crypto.h"
#include "dfu/dfu.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nand.h"
#include "rsa_vector.h"
#include "test_session.h"

int test_failures;

/* The recordings as arrays rec_<name>, made by CMakeLists.txt */
#include "recordings.h"

/* ---------------------------------------------------------------- the test images */

/* As tools/webota/test/model.mjs pattern() and record.mjs */
#define HCPU_LEN 5000
#define RES_LEN	 3000

static uint8_t pattern_byte(uint32_t i, uint32_t seed)
{
	return (uint8_t)(i * 7 + seed + (i >> 11));
}

/* ---------------------------------------------------------------- a sink in RAM */

static struct {
	uint8_t hcpu[16384], res[4096];
	uint8_t hcpu_written[16384], res_written[4096];
	uint32_t hcpu_size, res_size;
	/* What prepare() answers; begin(), end() and the statuses end() was given */
	int refuse;
	/* The model JBM takes the watch for: a package for another is refused */
	const char *own;
	unsigned int prepares, begins, ends;
	int status[4];
	/* Spoil a byte of the main program on its way to "flash" */
	bool spoil;
	/* Stop the transfer at the main program's second packet, as JBM sent to its menu */
	bool stop;
	/* A write to a byte written already since its begin(), which NAND does not allow */
	bool rewrite;
	uint32_t progress, progress_total;
} sk;

static uint8_t *region(uint8_t id, uint8_t **written, uint32_t *size)
{
	if (id == DFU_IMG_HCPU) {
		*written = sk.hcpu_written;
		*size = sizeof(sk.hcpu);
		return sk.hcpu;
	}
	if (id == DFU_IMG_RES) {
		*written = sk.res_written;
		*size = sizeof(sk.res);
		return sk.res;
	}
	return NULL;
}

static int sk_prepare(const struct dfu_image *imgs, size_t n, void *user)
{
	(void)user;
	sk.prepares++;
	if (sk.refuse)
		return sk.refuse;
	if (sk.own != NULL && dfu_peer_model()[0] != '\0' && strcmp(dfu_peer_model(), sk.own) != 0)
		return DFU_ERR_HW_VERSION;
	for (size_t i = 0; i < n; i++) {
		uint8_t *w;
		uint32_t size;

		if (region(imgs[i].id, &w, &size) == NULL || imgs[i].size > size)
			return DFU_ERR_SPACE_NOT_ENOUGH;
	}
	return 0;
}

static int sk_begin(uint8_t id, uint32_t size, void *user)
{
	uint8_t *w, *r = region(id, &w, &(uint32_t){ 0 });

	(void)user;
	if (r == NULL)
		return -EINVAL;
	sk.begins++;
	/* As an erase: all 0xff, and every byte writable once again */
	memset(r, 0xff, id == DFU_IMG_HCPU ? sizeof(sk.hcpu) : sizeof(sk.res));
	memset(w, 0, id == DFU_IMG_HCPU ? sizeof(sk.hcpu) : sizeof(sk.res));
	if (id == DFU_IMG_HCPU)
		sk.hcpu_size = size;
	else
		sk.res_size = size;
	return 0;
}

static int sk_write(uint8_t id, uint32_t off, const void *buf, size_t len, void *user)
{
	uint32_t size;
	uint8_t *w, *r = region(id, &w, &size);

	(void)user;
	if (r == NULL || off + len > size)
		return -EINVAL;
	if (sk.stop && id == DFU_IMG_HCPU && off == DFU_PACKET_DATA)
		return -EINTR;
	for (size_t i = 0; i < len; i++) {
		sk.rewrite |= w[off + i] != 0;
		w[off + i] = 1;
	}
	memcpy(&r[off], buf, len);
	if (sk.spoil && id == DFU_IMG_HCPU && off == DFU_PACKET_DATA)
		r[off + 10] ^= 0x40;
	return 0;
}

static int sk_read(uint8_t id, uint32_t off, void *buf, size_t len, void *user)
{
	uint32_t size;
	uint8_t *w, *r = region(id, &w, &size);

	(void)user;
	if (r == NULL || off + len > size)
		return -EINVAL;
	memcpy(buf, &r[off], len);
	return 0;
}

static void sk_progress(uint32_t done, uint32_t total, void *user)
{
	(void)user;
	sk.progress = done;
	sk.progress_total = total;
}

static void sk_end(int status, void *user)
{
	(void)user;
	if (sk.ends < sizeof(sk.status) / sizeof(sk.status[0]))
		sk.status[sk.ends] = status;
	sk.ends++;
}

static const struct dfu_sink sink = {
	.prepare = sk_prepare,
	.begin = sk_begin,
	.write = sk_write,
	.read = sk_read,
	.progress = sk_progress,
	.end = sk_end,
};

static void sink_reset(void)
{
	memset(&sk, 0, sizeof(sk));
}

/* Both images there as the patterns, and nothing written twice */
static void check_images(void)
{
	bool hcpu = true, res = true;

	CHECK_EQ(sk.hcpu_size, HCPU_LEN);
	CHECK_EQ(sk.res_size, RES_LEN);
	for (uint32_t i = 0; i < HCPU_LEN; i++)
		hcpu &= sk.hcpu[i] == pattern_byte(i, 1);
	for (uint32_t i = 0; i < RES_LEN; i++)
		res &= sk.res[i] == pattern_byte(i, 2);
	CHECK(hcpu);
	CHECK(res);
	CHECK(!sk.rewrite);
	CHECK_EQ(sk.progress, HCPU_LEN + RES_LEN);
	CHECK_EQ(sk.progress_total, HCPU_LEN + RES_LEN);
}

static int play(const char *name, const uint8_t *rec, size_t len)
{
	char why[128];
	int ret = dfu_replay(rec, len, &sink, why, sizeof(why));

	if (ret)
		printf("  %s: %d, %s\n", name, ret, why);
	return ret;
}

#define PLAY(name) play(#name, rec_##name, sizeof(rec_##name))

/* ---------------------------------------------------------------- the tests */

static void test_crypto(void)
{
	/* FIPS 180-4's "abc", and FIPS 197's AES-256 example (C.3) */
	static const uint8_t abc[32] = {
		0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
		0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
		0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
	};
	static const uint8_t ct[16] = { 0x8e, 0xa2, 0xb7, 0xca, 0x51, 0x67, 0x45, 0xbf,
					0xea, 0xfc, 0x49, 0x90, 0x4b, 0x49, 0x60, 0x89 };
	uint8_t key[32], pt[16], out[32], buf[100], iv[16] = { 0 }, sig[256];

	printf("crypto\n");
	dfu_sha256("abc", 3, out);
	CHECK(memcmp(out, abc, 32) == 0);
	for (int i = 0; i < 32; i++)
		key[i] = (uint8_t)i;
	for (int i = 0; i < 16; i++)
		pt[i] = (uint8_t)(i * 0x11);
	dfu_aes256_block(key, pt, out);
	CHECK(memcmp(out, ct, 16) == 0);
	/* Counter mode undoes itself, across a carry out of the last byte */
	iv[15] = 0xfe;
	for (int i = 0; i < 100; i++)
		buf[i] = (uint8_t)i;
	dfu_aes256_ctr(key, iv, buf, sizeof(buf));
	CHECK(buf[0] != 0 || buf[1] != 1);
	dfu_aes256_ctr(key, iv, buf, sizeof(buf));
	for (int i = 0; i < 100; i++)
		CHECK_EQ(buf[i], i);

	/* A good signature is of its hash, not of another; a bit off anywhere spoils it */
	CHECK_EQ(dfu_rsa_sha256_verify(rsa_n, rsa_sig_abc, abc), 0);
	memcpy(out, abc, 32);
	out[31] ^= 0x01;
	CHECK_EQ(dfu_rsa_sha256_verify(rsa_n, rsa_sig_abc, out), -1);
	memcpy(sig, rsa_sig_abc, sizeof(sig));
	sig[200] ^= 0x01;
	CHECK_EQ(dfu_rsa_sha256_verify(rsa_n, sig, abc), -1);
	/* A signature not below the modulus is none */
	memset(sig, 0xff, sizeof(sig));
	CHECK_EQ(dfu_rsa_sha256_verify(rsa_n, sig, abc), -1);
}

static void test_good(void)
{
	printf("transfers\n");
	sink_reset();
	CHECK_EQ(PLAY(good), 0);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], 0);
	check_images();

	/* The smallest link, every packet answered */
	sink_reset();
	CHECK_EQ(PLAY(good_mtu20), 0);
	CHECK_EQ(sk.status[0], 0);
	check_images();

	/* Packets numbered in 4 bytes, answered every second one */
	sink_reset();
	CHECK_EQ(PLAY(good_v2), 0);
	CHECK_EQ(sk.status[0], 0);
	check_images();

	/* JanusOS alone, without its /sys */
	sink_reset();
	CHECK_EQ(PLAY(code_only), 0);
	CHECK_EQ(sk.status[0], 0);
	CHECK_EQ(sk.begins, 1);
	CHECK_EQ(sk.hcpu_size, HCPU_LEN);
	CHECK_EQ(sk.res_size, 0);
	CHECK_EQ(sk.progress_total, HCPU_LEN);
}

static void test_restart(void)
{
	printf("restart\n");
	sink_reset();
	CHECK_EQ(PLAY(restart), 0);
	/* The first transfer ends with the link, the second gets everything across */
	CHECK_EQ(sk.ends, 2);
	CHECK_EQ(sk.status[0], -ECONNRESET);
	CHECK_EQ(sk.status[1], 0);
	check_images();
}

static void test_refused(void)
{
	printf("refused\n");
	/* A damaged control packet never gets to the sink */
	sink_reset();
	CHECK_EQ(PLAY(bad_ctrl), 0);
	CHECK_EQ(sk.prepares, 0);
	CHECK_EQ(sk.ends, 0);

	/* Whole, but signed over something else */
	sink_reset();
	CHECK_EQ(PLAY(bad_sig), 0);
	CHECK_EQ(sk.prepares, 0);

	/* A package the sink will not take is not ended: it never started */
	sink_reset();
	sk.refuse = DFU_ERR_SPACE_NOT_ENOUGH;
	CHECK_EQ(PLAY(refused), 0);
	CHECK_EQ(sk.prepares, 1);
	CHECK_EQ(sk.begins, 0);
	CHECK_EQ(sk.ends, 0);
}

static void test_held(void)
{
	char why[128];

	printf("held\n");
	/* A sender gone quiet halfway, the link up: what came in is not ended */
	sink_reset();
	CHECK_EQ(dfu_replay_held(rec_stall, sizeof(rec_stall), &sink, why, sizeof(why)), 0);
	CHECK_EQ(sk.prepares, 1);
	CHECK_EQ(sk.ends, 0);
	CHECK_EQ(sk.progress, 2 * DFU_PACKET_DATA);
	CHECK(dfu_rx_busy());
	/* The next replay stops it first, then gets the whole package across */
	CHECK_EQ(PLAY(good), 0);
	CHECK_EQ(sk.ends, 2);
	CHECK_EQ(sk.status[0], -ECANCELED);
	CHECK(!dfu_rx_busy());
	CHECK_EQ(sk.status[1], 0);
	check_images();
}

/* A recording read a record at a time, as from a file */
static struct {
	const uint8_t *rec;
	size_t len, most;
	/* Reads of it before one fails, 0 for none that does */
	unsigned int left;
} rd;

static int rd_read(size_t off, void *buf, size_t len, void *user)
{
	CHECK(user == &rd);
	CHECK(off + len <= rd.len);
	if (rd.left != 0 && --rd.left == 0)
		return -EIO;
	if (len > rd.most)
		rd.most = len;
	memcpy(buf, &rd.rec[off], len);
	return 0;
}

static int play_read(const uint8_t *rec, size_t len, unsigned int left, char *why, size_t size)
{
	rd.rec = rec;
	rd.len = len;
	rd.most = 0;
	rd.left = left;
	return dfu_replay_read(rd_read, &rd, len, &sink, why, size);
}

static void test_read(void)
{
	char why[128] = "";

	printf("read as it is played\n");
	sink_reset();
	CHECK_EQ(play_read(rec_good, sizeof(rec_good), 0, why, sizeof(why)), 0);
	CHECK_EQ(sk.status[0], 0);
	check_images();
	/* Never more than a write at a time */
	CHECK(rd.most <= 244);
	/* An answer that is not the one recorded is found as in one in the RAM */
	sink_reset();
	sk.refuse = DFU_ERR_SPACE_NOT_ENOUGH;
	CHECK_EQ(play_read(rec_good, sizeof(rec_good), 0, why, sizeof(why)), -EPROTO);
	CHECK(strstr(why, "not the result recorded") != NULL);
	/* It stops reading halfway, or at once: said, and what came in given up */
	sink_reset();
	CHECK_EQ(play_read(rec_good, sizeof(rec_good), 40, why, sizeof(why)), -EINVAL);
	CHECK_EQ(sk.ends, 1);
	CHECK(sk.status[0] != 0);
	CHECK_EQ(play_read(rec_good, sizeof(rec_good), 1, why, sizeof(why)), -EIO);
	CHECK_EQ(play_read(rec_good, 7, 0, why, sizeof(why)), -EINVAL);
	CHECK_EQ(dfu_replay_read(NULL, NULL, 100, &sink, why, sizeof(why)), -EINVAL);
}

static void test_packets(void)
{
	printf("packets\n");
	/* A packet with a byte changed is asked for again, not written */
	sink_reset();
	CHECK_EQ(PLAY(bad_packet), 0);
	CHECK_EQ(sk.status[0], 0);
	check_images();

	/* A packet lost: the next one is out of order, and asked for again */
	sink_reset();
	CHECK_EQ(PLAY(lost_packet), 0);
	CHECK_EQ(sk.status[0], 0);
	check_images();

	/*
	 * Packet 2 of 5 lost, the ask to go back reaching the sender after the fourth and the
	 * last: the fourth dropped without a word, the last asked again, then all of it taken
	 */
	sink_reset();
	CHECK_EQ(PLAY(lost_in_flight), 0);
	CHECK_EQ(sk.status[0], 0);
	CHECK_EQ(sk.hcpu_size, 5 * DFU_PACKET_DATA);
	for (uint32_t i = 0; i < 5 * DFU_PACKET_DATA; i++) {
		if (sk.hcpu[i] != pattern_byte(i, 1)) {
			CHECK(sk.hcpu[i] == pattern_byte(i, 1));
			break;
		}
	}
	CHECK(!sk.rewrite);

	/* What was written reads back wrong: the image does not match its signature */
	sink_reset();
	sk.spoil = true;
	CHECK_EQ(PLAY(readback), 0);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], -EBADMSG);

	/* All of it arrives, but the main program is not the one its signature is of */
	sink_reset();
	CHECK_EQ(PLAY(wrong_image), 0);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], -EBADMSG);

	sink_reset();
	CHECK_EQ(PLAY(abort), 0);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], -ECANCELED);
	CHECK(!dfu_rx_busy());

	/*
	 * The sink stops it at the second packet, a safe point: the sender told so in the packet's
	 * answer, out of turn, and nothing more comes
	 */
	sink_reset();
	sk.stop = true;
	CHECK_EQ(PLAY(stopped), 0);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], -EINTR);
	CHECK_EQ(sk.progress, DFU_PACKET_DATA);
}

static void test_backup(void)
{
	printf("backup\n");
	nand_reset();
	CHECK_EQ(dfu_backup_offer(&nand_backup), 0);
	sink_reset();
	CHECK_EQ(PLAY(backup), 0);
	CHECK_EQ(nand_ends, 1);
	CHECK_EQ(nand_status, 0);
	CHECK_EQ(nand_progress, NAND_PAGES);

	nand_reset();
	dfu_backup_decline();
	CHECK_EQ(PLAY(backup_declined), 0);
	CHECK_EQ(nand_ends, 0);
}

/* What JBM says of the watch, as test/model.mjs's DEVICE has it */
static void test_device_info(void)
{
	static struct dfu_device_info info = {
		.model = "hk10promax",
		.version = "test 1",
		.nand_id = { 0xef, 0xaa, 0x21 },
		.nand_id_len = 3,
		.ftab_len = DFU_INFO_FTAB,
		.page_size = 2048,
		.spare_size = 64,
		.pages_per_block = 4,
		.blocks = 3,
		.flags = DFU_INFO_RAM_LOAD,
	};

	printf("device info\n");
	for (size_t i = 0; i < DFU_INFO_FTAB; i++)
		info.ftab[i] = (uint8_t)(i * 5 + 1);
	CHECK_EQ(dfu_set_device_info(&info), 0);
	sink_reset();
	CHECK_EQ(PLAY(device_info), 0);
	/* Kept past the stop, till the next start */
	CHECK_EQ(strcmp(dfu_peer_model(), "hk10promaxplus"), 0);

	CHECK_EQ(dfu_set_device_info(NULL), 0);
	CHECK_EQ(PLAY(device_info_none), 0);
	CHECK_EQ(strcmp(dfu_peer_model(), ""), 0);

	/* The page picked a model: JBM's rule, as JBM has it */
	CHECK_EQ(dfu_set_device_info(&info), 0);
	sink_reset();
	sk.own = "hk10promax";
	CHECK_EQ(PLAY(pick_promax_good), 0);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], 0);
	check_images();
	sink_reset();
	sk.own = "hk10promax";
	CHECK_EQ(PLAY(pick_promaxplus_refused), 0);
	CHECK_EQ(sk.prepares, 1);
	CHECK_EQ(sk.begins, 0);
	CHECK_EQ(sk.ends, 0);

	info.nand_id_len = 9;
	CHECK_EQ(dfu_set_device_info(&info), -EINVAL);
	info.nand_id_len = 3;
	info.program = 2;
	CHECK_EQ(dfu_set_device_info(&info), -EINVAL);
	info.program = DFU_INFO_JBM;
	memset(info.model, 'x', sizeof(info.model));
	CHECK_EQ(dfu_set_device_info(&info), -EINVAL);
}

/* ---------------------------------------------------------------- JBM's screen */

/* What the receiver sent, its fragments put together, as at an mtu of 244 */
static struct {
	uint8_t msg[8][1024];
	size_t len[8];
	size_t n;
	/* Of the message whose fragments are coming: its length, and how much of it came */
	size_t want, got;
} cap;

static int cap_send(const void *buf, size_t len, void *user)
{
	const uint8_t *p = buf;
	size_t head = p[1] == 0 || p[1] == 1 ? 4 : 2, n = len - head;

	(void)user;
	if (cap.n >= 8 || len < head)
		return 0;
	if (head == 4) {
		cap.want = p[2] | p[3] << 8;
		cap.got = 0;
	}
	if (cap.got + n > sizeof(cap.msg[0]) || cap.got + n > cap.want)
		return 0;
	memcpy(&cap.msg[cap.n][cap.got], p + head, n);
	cap.got += n;
	if (cap.got == cap.want)
		cap.len[cap.n++] = cap.want;
	return 0;
}

static const struct dfu_link cap_link = { .send = cap_send, .mtu = 244, .local = true };
/* One that takes DEVICE_INFO_RSP in fewer fragments */
static const struct dfu_link cap_link_big = { .send = cap_send, .mtu = 512, .local = true };

/* A message of the page's, whole: id and body */
static void cap_input(uint16_t id, const uint8_t *body, size_t len)
{
	uint8_t w[64] = { 1, 0 };

	w[2] = (uint8_t)(len + 4);
	w[4] = (uint8_t)id;
	w[5] = (uint8_t)(id >> 8);
	w[6] = (uint8_t)len;
	if (len)
		memcpy(&w[8], body, len);
	dfu_rx_input(w, len + 8);
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static struct dfu_view r_view;
static int r_answers, r_last = -1;

static void r_get(struct dfu_view *v, void *user)
{
	(void)user;
	*v = r_view;
}

/*
 * As jbm/front/remote.c: the answers of jbm/session/view.h, 0 to 11, and 0x80, on the screen shown;
 * the restart, powering off and the menu (9 to 11) on any
 */
static int r_answer(uint8_t a, uint8_t screen, void *user)
{
	(void)user;
	r_answers++;
	r_last = a;
	if (screen != r_view.screen && (a < 9 || a > 11))
		return 12;
	return a > 11 && a != 0x80 ? 2 : 0;
}

static const struct dfu_remote remote = { .view = r_get, .answer = r_answer };

/* VIEW_GET, VIEW and its pushes, ANSWER, as remote.c has them */
static void test_remote(void)
{
	static const uint8_t yes[] = { 0, 3 }, odd[] = { 99, 3 }, stale[] = { 0, 11 };

	printf("remote\n");
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link, &sink), 0);

	/* No JBM yet: told to wait, for the view and for an answer */
	dfu_remote_set(NULL);
	cap_input(0x8a, NULL, 0);
	CHECK(!dfu_rx_poll_needed());
	cap_input(0x8c, yes, 2);
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0]), 0x8b);
	CHECK_EQ(le16(cap.msg[0] + 2), 4);
	CHECK_EQ(le16(cap.msg[0] + 4), 4);
	CHECK_EQ(le16(cap.msg[1]), 0x8d);
	CHECK_EQ(le16(cap.msg[1] + 4), 4);

	/* The view, as asked, 80 bytes of version 2: erasing, the blocks erased of all */
	r_view = (struct dfu_view){ .seq = 7,
				    .screen = 22,
				    .battery = 80,
				    .flags = 0x0e,
				    .percent = 0,
				    .done = 37,
				    .total = 1210,
				    .why = "asked" };
	dfu_remote_set(&remote);
	CHECK(dfu_rx_poll_needed());
	cap.n = 0;
	dfu_remote_poll();
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(le16(cap.msg[0]), 0x8b);
	CHECK_EQ(le16(cap.msg[0] + 2), 80);
	CHECK_EQ(le16(cap.msg[0] + 4), 0);
	CHECK_EQ(le16(cap.msg[0] + 6), 2);
	CHECK_EQ(cap.msg[0][8], 7);
	CHECK_EQ(cap.msg[0][12], 22);
	CHECK_EQ(cap.msg[0][13], 80);
	CHECK_EQ(cap.msg[0][14], 0x0e);
	CHECK_EQ(le16(cap.msg[0] + 16), 37);
	CHECK_EQ(le16(cap.msg[0] + 18), 1210);
	CHECK(!memcmp(&cap.msg[0][20], "asked", 6));

	/* Sent again only as it changes */
	cap.n = 0;
	dfu_remote_poll();
	CHECK_EQ(cap.n, 0);
	r_view.seq = 8;
	r_view.screen = 3;
	r_view.percent = 42;
	dfu_remote_poll();
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(cap.msg[0][12], 3);
	CHECK_EQ(cap.msg[0][15], 42);

	/*
	 * Answers: taken; one JBM has not got; one for a screen gone; and ones too
	 * short, without their screen, which JBM does not see
	 */
	cap.n = 0;
	cap_input(0x8c, yes, 2);
	cap_input(0x8c, odd, 2);
	cap_input(0x8c, stale, 2);
	cap_input(0x8c, yes, 1);
	cap_input(0x8c, NULL, 0);
	CHECK_EQ(r_answers, 3);
	CHECK_EQ(r_last, 0);
	CHECK_EQ(cap.n, 5);
	CHECK_EQ(le16(cap.msg[0] + 4), 0);
	CHECK_EQ(le16(cap.msg[1] + 4), 2);
	CHECK_EQ(le16(cap.msg[2] + 4), 12);
	CHECK_EQ(le16(cap.msg[3] + 4), 2);
	CHECK_EQ(le16(cap.msg[4] + 4), 2);

	/* The page goes: nothing is pushed till the next one asks */
	dfu_rx_disconnected();
	r_view.seq = 9;
	CHECK(!dfu_rx_poll_needed());
	cap.n = 0;
	dfu_remote_poll();
	CHECK_EQ(cap.n, 0);
	cap_input(0x8a, NULL, 0);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(cap.msg[0][8], 9);

	/* Nor once stopped */
	dfu_rx_stop();
	r_view.seq = 10;
	cap.n = 0;
	dfu_remote_poll();
	CHECK_EQ(cap.n, 0);

	/* The page's own Remote, as record.mjs has it, against test/model.mjs's VIEW */
	r_view = (struct dfu_view){
		.seq = 7, .screen = 11, .battery = 80, .flags = 0x0e, .why = "asked"
	};
	r_answers = 0;
	sink_reset();
	CHECK_EQ(PLAY(remote), 0);
	CHECK_EQ(r_answers, 2);
	CHECK_EQ(r_last, 99);

	/*
	 * The page's Stop of a JBM, in the middle of a package: the menu, taken though the
	 * screen given is not the one shown, then the abort, which ends the package
	 */
	r_answers = 0;
	sink_reset();
	CHECK_EQ(PLAY(stop_abort), 0);
	CHECK_EQ(r_answers, 1);
	CHECK_EQ(r_last, 11);
	CHECK_EQ(sk.ends, 1);
	CHECK_EQ(sk.status[0], -ECANCELED);
	CHECK(!dfu_rx_busy());
	dfu_remote_set(NULL);
}

/*
 * DEVICE_INFO_RSP's byte 69 says which program answers: 0 JBM, 1 JanusOS; the
 * geometry past the ftab, version 4's, is 0 where the program reads no chip; the flags past it,
 * version 5's, what the program takes; past them, version 6's, the whole version, what the
 * JBM read of the watch's own firmware, and its partitions; past those, version 7's, the version of
 * the JBM beside a JanusOS
 */
static void test_device_program(void)
{
	static struct dfu_device_info info = { .model = "hk10promax",
					       .version = "JanusOS 0.1",
					       .program = DFU_INFO_JANUS };
	static const char full[] = "Janus Boot Manager 10.10.10-0123456-dirty+debug";

	printf("device program\n");
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link_big, &sink), 0);
	CHECK_EQ(dfu_set_device_info(&info), 0);
	cap_input(0x88, NULL, 0);
	info.program = DFU_INFO_JBM;
	cap_input(0x88, NULL, 0);
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0]), 0x89);
	CHECK_EQ(le16(cap.msg[0] + 2), 1010);
	CHECK_EQ(le16(cap.msg[0] + 6), 7);
	CHECK_EQ(cap.msg[0][4 + 69], 1);
	for (size_t i = 332; i < 349; i++)
		CHECK_EQ(cap.msg[0][4 + i], 0);
	CHECK_EQ(cap.msg[1][4 + 69], 0);
	CHECK(!memcmp(&cap.msg[0][4 + 28], "JanusOS 0.1", 12));

	/* JBM's, the chip's geometry past the ftab */
	info.page_size = 2048;
	info.blocks = 1024;
	cap.n = 0;
	cap_input(0x88, NULL, 0);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(le16(cap.msg[0] + 4 + 332), 2048);
	CHECK_EQ(le16(cap.msg[0] + 4 + 344), 1024);
	CHECK_EQ(cap.msg[0][4 + 348], 0);

	/* One that loads a program into RAM */
	info.flags = DFU_INFO_RAM_LOAD;
	cap.n = 0;
	cap_input(0x88, NULL, 0);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(cap.msg[0][4 + 348], 1);

	/* The whole version, the first 31 bytes of it before; the watch's firmware and its table */
	snprintf(info.version, sizeof(info.version), "%s", full);
	strcpy(info.vendor_name, "HK10 PRO MAX ");
	info.vendor_type_id = 6248;
	strcpy(info.vendor_version, "3.03");
	info.parts = 2;
	strcpy(info.part[0].name, "sys");
	info.part[0].base = 0xc0000;
	info.part[0].size = 0x200000;
	strcpy(info.part[1].name, "solution_code_Y");
	info.part[1].base = 0x660000;
	info.part[1].size = 0x389000;
	cap.n = 0;
	CHECK_EQ(dfu_set_device_info(&info), 0);
	cap_input(0x88, NULL, 0);
	CHECK_EQ(cap.n, 1);
	CHECK(!memcmp(&cap.msg[0][4 + 28], full, 31) && cap.msg[0][4 + 59] == 0);
	CHECK(!strcmp((const char *)&cap.msg[0][4 + 349], full));
	CHECK(!strcmp((const char *)&cap.msg[0][4 + 397], "HK10 PRO MAX "));
	CHECK_EQ(le16(cap.msg[0] + 4 + 429), 6248);
	CHECK(!strcmp((const char *)&cap.msg[0][4 + 433], "3.03"));
	CHECK_EQ(cap.msg[0][4 + 449], 2);
	CHECK(!strcmp((const char *)&cap.msg[0][4 + 450 + 32], "solution_code_Y"));
	CHECK_EQ(le16(cap.msg[0] + 4 + 450 + 32 + 26), 0x66);
	CHECK_EQ(cap.msg[0][4 + 450 + 64], 0);
	/* More partitions than the message has, or a name with no room for its NUL: refused */
	info.parts = DFU_INFO_PARTS + 1;
	CHECK_EQ(dfu_set_device_info(&info), -EINVAL);
	info.parts = 2;
	memset(info.vendor_name, 'x', sizeof(info.vendor_name));
	CHECK_EQ(dfu_set_device_info(&info), -EINVAL);
	dfu_rx_stop();
	CHECK_EQ(dfu_set_device_info(NULL), 0);
}

/* Where DEVICE_INFO_RSP has version 7's field, in the messages captured: past version 6's 962 */
#define AT_JBM (4 + 962)

/*
 * The version of the JBM beside a JanusOS, 48 bytes at the end: padded with NULs, and none of what
 * a reader of version 6 knows changed by it. JBM says none beside it, as its own is its version
 */
static void test_device_boot_manager(void)
{
	/* 47 characters, the most there is room for with the NUL */
	static const char longest[] = "10.10.10-1a2b3c4-dirty+debug.0123456789.0123456";
	static struct dfu_device_info none = { .model = "hk10promax",
					       .version = "JanusOS 0.0.2",
					       .program = DFU_INFO_JANUS,
					       .parts = DFU_INFO_PARTS };
	static struct dfu_device_info known;

	printf("device boot manager\n");
	CHECK_EQ(sizeof(longest), DFU_INFO_VERSION_FULL);
	/* The last partition of the most there are ends where the field begins */
	none.part[DFU_INFO_PARTS - 1].size = 0xa5a5a5a5;
	known = none;
	strcpy(known.boot_manager, "0.0.1-1a2b3c4+debug");
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link_big, &sink), 0);
	CHECK_EQ(dfu_set_device_info(&none), 0);
	cap_input(0x88, NULL, 0);
	/* Known only later: from then on every answer has it */
	CHECK_EQ(dfu_set_device_info(&known), 0);
	cap_input(0x88, NULL, 0);
	CHECK_EQ(cap.n, 2);
	for (int i = 0; i < 2; i++) {
		CHECK_EQ(le16(cap.msg[i] + 2), 1010);
		CHECK_EQ(le16(cap.msg[i] + 6), 7);
	}
	CHECK_EQ(le16(cap.msg[0] + AT_JBM - 2), 0xa5a5);
	CHECK(!memcmp(cap.msg[0], cap.msg[1], AT_JBM));
	for (int i = 0; i < DFU_INFO_VERSION_FULL; i++) {
		CHECK_EQ(cap.msg[0][AT_JBM + i], 0);
		CHECK_EQ(cap.msg[1][AT_JBM + i], known.boot_manager[i]);
	}
	CHECK(!strcmp((const char *)&cap.msg[1][AT_JBM], "0.0.1-1a2b3c4+debug"));

	/*
	 * All of its characters but one: whole, and its NUL the message's last byte. In its place
	 * however few partitions there are before it
	 */
	known.parts = 1;
	strcpy(known.boot_manager, longest);
	CHECK_EQ(dfu_set_device_info(&known), 0);
	cap.n = 0;
	cap_input(0x88, NULL, 0);
	CHECK(!strcmp((const char *)&cap.msg[0][AT_JBM], longest));
	CHECK_EQ(cap.msg[0][4 + 1009], 0);
	/* One more, without room for the NUL: refused, and the one before goes on being told */
	CHECK_EQ(dfu_set_device_info(&none), 0);
	memset(known.boot_manager, '1', sizeof(known.boot_manager));
	CHECK_EQ(dfu_set_device_info(&known), -EINVAL);
	cap.n = 0;
	cap_input(0x88, NULL, 0);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(cap.msg[0][AT_JBM], 0);

	/* JBM, whose own version is in the version's field alone */
	none.program = DFU_INFO_JBM;
	strcpy(none.version, "Janus Boot Manager 0.0.2");
	cap.n = 0;
	cap_input(0x88, NULL, 0);
	CHECK_EQ(le16(cap.msg[0] + 2), 1010);
	CHECK(!strcmp((const char *)&cap.msg[0][4 + 349], "Janus Boot Manager 0.0.2"));
	for (int i = 0; i < DFU_INFO_VERSION_FULL; i++)
		CHECK_EQ(cap.msg[0][AT_JBM + i], 0);
	/* Not said yet, by neither program: nothing past the version, as ever */
	CHECK_EQ(dfu_set_device_info(NULL), 0);
	cap.n = 0;
	cap_input(0x88, NULL, 0);
	CHECK_EQ(le16(cap.msg[0] + 4), DFU_ERR_NOT_READY);
	CHECK_EQ(cap.msg[0][4 + 349], 0);
	dfu_rx_stop();
}

/* ---------------------------------------------------------------- restarting the program */

static int c_reboots, c_into = -1, c_code;

static int c_reboot(uint8_t into, void *user)
{
	(void)user;
	c_reboots++;
	c_into = into;
	return c_code;
}

static const struct dfu_control control = { .reboot = c_reboot };

/* REBOOT, as control.c has it */
static void test_reboot(void)
{
	static const uint8_t again[] = { 0 }, jbm[] = { 1 }, odd[] = { 2 };

	printf("reboot\n");
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link, &sink), 0);

	/* A program that takes none: told to wait, and nothing called */
	dfu_control_set(NULL);
	cap_input(0x8e, again, 1);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(le16(cap.msg[0]), 0x8f);
	CHECK_EQ(le16(cap.msg[0] + 2), 2);
	CHECK_EQ(le16(cap.msg[0] + 4), 4);
	CHECK_EQ(c_reboots, 0);

	/* Taken, into itself or JBM; the program's own answer passed on */
	dfu_control_set(&control);
	cap.n = 0;
	cap_input(0x8e, again, 1);
	CHECK_EQ(c_into, 0);
	cap_input(0x8e, jbm, 1);
	CHECK_EQ(c_into, 1);
	c_code = 14;
	cap_input(0x8e, jbm, 1);
	c_code = 0;
	CHECK_EQ(c_reboots, 3);
	CHECK_EQ(cap.n, 3);
	CHECK_EQ(le16(cap.msg[0] + 4), 0);
	CHECK_EQ(le16(cap.msg[1] + 4), 0);
	CHECK_EQ(le16(cap.msg[2] + 4), 14);

	/* Where it does not go, or no body: refused, the program not asked */
	cap.n = 0;
	cap_input(0x8e, odd, 1);
	cap_input(0x8e, NULL, 0);
	CHECK_EQ(c_reboots, 3);
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0] + 4), 2);
	CHECK_EQ(le16(cap.msg[1] + 4), 2);

	dfu_rx_stop();
	dfu_control_set(NULL);
}

/* ---------------------------------------------------------------- the log and the crash */

/* As tools/webota/test/model.mjs LOG: line k is "line kkkk\n", bytes 100 to 1300 held */
static uint64_t l_oldest = 100, l_end = 1300;
static bool l_crash = true;

static size_t l_read(uint64_t seq, void *buf, size_t len, uint64_t *from, void *user)
{
	uint8_t *p = buf;
	size_t n = 0;

	(void)user;
	if (seq < l_oldest)
		seq = l_oldest;
	*from = seq;
	for (; n < len && seq < l_end; n++, seq++) {
		char line[16];

		snprintf(line, sizeof(line), "line %04u\n", (unsigned int)(seq / 10));
		p[n] = (uint8_t)line[seq % 10];
	}
	return n;
}

static uint64_t l_end_get(uint32_t *session, void *user)
{
	(void)user;
	*session = 3;
	return l_end;
}

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

/*
 * BACKUP_INFO's range (0x80): the progress counted over its pages only, those read (0x82)
 * outside it not; none, the whole chip again
 */
static void test_backup_range(void)
{
	uint8_t info[8], read[8];

	printf("backup range\n");
	nand_reset();
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link, &sink), 0);
	CHECK_EQ(dfu_backup_offer(&nand_backup), 0);
	/* Pages 3 to 9 of the made-up NAND's 12, the last one in part */
	put32(&info[0], 3 * 2048);
	put32(&info[4], 7 * 2048 - 100);
	cap_input(0x80, info, sizeof(info));
	put32(&read[0], 0);
	put32(&read[4], 4);
	cap_input(0x82, read, sizeof(read));
	CHECK_EQ(nand_progress, 1);
	CHECK_EQ(nand_progress_total, 7);
	put32(&read[0], 8);
	cap_input(0x82, read, sizeof(read));
	CHECK_EQ(nand_progress, 7);
	put32(&read[0], 4);
	cap_input(0x82, read, sizeof(read));
	CHECK_EQ(nand_progress, 5);
	cap_input(0x80, NULL, 0);
	put32(&read[0], 0);
	cap_input(0x82, read, sizeof(read));
	CHECK_EQ(nand_progress, 4);
	CHECK_EQ(nand_progress_total, NAND_PAGES);
	dfu_backup_decline();
	dfu_rx_stop();
}

/* As model.mjs crashRecord(): a fault in gui, 16 stack bytes */
static size_t l_crash_get(void *buf, size_t size, void *user)
{
	uint8_t *p = buf;
	static const uint32_t head[] = { 2, 1, 4, 1 };

	(void)user;
	if (!l_crash || size < 136)
		return 0;
	memset(p, 0, 136);
	for (int i = 0; i < 4; i++)
		put32(p + 4 * i, head[i]);
	memcpy(p + 16, "JanusOS 0.1", 11);
	memcpy(p + 40, "gui", 3);
	put32(p + 56, 1234);
	for (int i = 0; i < 8; i++)
		put32(p + 64 + 4 * i, 0x1000 + i);
	for (int i = 0; i < 4; i++)
		put32(p + 96 + 4 * i, 0x100 + i);
	put32(p + 112, 0x20001000);
	put32(p + 116, 16);
	for (int i = 0; i < 16; i++)
		p[120 + i] = (uint8_t)(i * 3 + 1);
	return 136;
}

static const struct dfu_log t_log = { .read = l_read, .end = l_end_get, .crash = l_crash_get };

static uint64_t le64(const uint8_t *p)
{
	uint64_t v = 0;

	for (int i = 7; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}

/* LOG_SUBSCRIBE's body: on, from */
static void subscribe(uint8_t on, uint64_t from)
{
	uint8_t b[9] = { on };

	for (int i = 0; i < 8; i++)
		b[1 + i] = (uint8_t)(from >> (8 * i));
	cap_input(0x90, b, sizeof(b));
}

/* LOG_SUBSCRIBE, LOG_DATA, CRASH_GET, as log.c has them */
static void test_log(void)
{
	printf("log\n");
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link, &sink), 0);

	/* No log: told to wait, for the log and the crash; nothing polled out */
	dfu_log_set(NULL);
	subscribe(1, 0);
	CHECK(!dfu_rx_poll_needed());
	cap_input(0x93, NULL, 0);
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0]), 0x91);
	CHECK_EQ(le16(cap.msg[0] + 2), 4);
	CHECK_EQ(le16(cap.msg[0] + 4), 4);
	CHECK_EQ(le16(cap.msg[1]), 0x94);
	CHECK_EQ(le16(cap.msg[1] + 4), 4);
	CHECK_EQ(dfu_log_poll(), 0);

	/* From a byte held: told the session and what is held, then sent it, 228 bytes at most */
	dfu_log_set(&t_log);
	cap.n = 0;
	subscribe(1, 1000);
	CHECK(dfu_rx_poll_needed());
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(le16(cap.msg[0]), 0x91);
	CHECK_EQ(le16(cap.msg[0] + 2), 24);
	CHECK_EQ(le16(cap.msg[0] + 4), 0);
	CHECK_EQ(le16(cap.msg[0] + 6), 1);
	CHECK_EQ(cap.msg[0][8], 3);
	CHECK_EQ(le64(cap.msg[0] + 12), 100);
	CHECK_EQ(le64(cap.msg[0] + 20), 1300);
	cap.n = 0;
	CHECK_EQ(dfu_log_poll(), 2);
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0]), 0x92);
	CHECK_EQ(le16(cap.msg[0] + 2), 8 + 228);
	CHECK_EQ(le64(cap.msg[0] + 4), 1000);
	CHECK(!memcmp(cap.msg[0] + 12, "line 0100\n", 10));
	CHECK_EQ(le64(cap.msg[1] + 4), 1228);
	CHECK_EQ(le16(cap.msg[1] + 2), 8 + 72);
	cap.n = 0;
	CHECK_EQ(dfu_log_poll(), 0);

	/* More logged, and the oldest of it gone round before it is sent: the gap shows */
	l_end = 2000;
	l_oldest = 1500;
	CHECK_EQ(dfu_log_poll(), 3);
	CHECK_EQ(le64(cap.msg[0] + 4), 1500);
	l_end = 1300;
	l_oldest = 100;

	/* At most four messages a poll */
	cap.n = 0;
	subscribe(1, 0);
	CHECK_EQ(le64(cap.msg[0] + 12), 100);
	cap.n = 0;
	CHECK_EQ(dfu_log_poll(), 4);
	CHECK_EQ(le64(cap.msg[0] + 4), 100);
	CHECK_EQ(dfu_log_poll(), 2);

	/* What comes next only; past the end or before the oldest, from the oldest */
	cap.n = 0;
	subscribe(1, DFU_LOG_NEW);
	CHECK_EQ(dfu_log_poll(), 0);
	subscribe(1, 5000);
	CHECK_EQ(dfu_log_poll(), 4);
	CHECK_EQ(le64(cap.msg[2] + 4), 100);

	/* Stopped; one too short is refused, and stops nothing */
	cap.n = 0;
	subscribe(0, 0);
	CHECK_EQ(dfu_log_poll(), 0);
	CHECK(!dfu_rx_poll_needed());
	subscribe(1, 1200);
	cap_input(0x90, (const uint8_t *)"\1", 1);
	CHECK_EQ(le16(cap.msg[2] + 4), 2);
	CHECK_EQ(dfu_log_poll(), 1);

	/* The page goes: nothing is sent till the next one subscribes */
	subscribe(1, 0);
	dfu_rx_disconnected();
	CHECK_EQ(dfu_log_poll(), 0);
	CHECK(!dfu_rx_poll_needed());

	/* The crash record, as it is laid out; none */
	cap.n = 0;
	cap_input(0x93, NULL, 0);
	l_crash = false;
	cap_input(0x93, NULL, 0);
	l_crash = true;
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0]), 0x94);
	CHECK_EQ(le16(cap.msg[0] + 2), 4 + 136);
	CHECK_EQ(le16(cap.msg[0] + 4), 0);
	CHECK(!memcmp(cap.msg[0] + 8 + 40, "gui", 4));
	CHECK_EQ(le16(cap.msg[1] + 2), 4);
	CHECK_EQ(le16(cap.msg[1] + 4), 0);

	/* Nor once stopped */
	dfu_rx_stop();
	CHECK_EQ(dfu_log_poll(), 0);

	/* The page's own LogFollower, as record.mjs has it, against model.mjs's log */
	sink_reset();
	CHECK_EQ(PLAY(log), 0);
	dfu_log_set(NULL);
	CHECK_EQ(PLAY(log_none), 0);
}

/* ---------------------------------------------------------------- the command line */

/* As model.mjs shellResult(): "ran: LINE", and "nosuch" not found */
static int sh_run(const char *line, char *out, size_t size, size_t *len, bool *cut, void *user)
{
	bool nosuch = !strcmp(line, "nosuch");
	int n;

	(void)user;
	n = snprintf(out, size, nosuch ? "nosuch: command not found\n" : "ran: %s\n", line);
	*len = (size_t)n < size ? (size_t)n : size;
	*cut = (size_t)n > size;
	return nosuch ? -8 : 0;
}

static const struct dfu_shell t_shell = { .run = sh_run };

/* SHELL_RUN, as shell.c has it */
static void test_shell(void)
{
	printf("shell\n");
	memset(&cap, 0, sizeof(cap));
	CHECK_EQ(dfu_rx_start(&cap_link, &sink), 0);

	/* None: told so */
	dfu_shell_set(NULL);
	cap_input(0x95, (const uint8_t *)"help", 4);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(le16(cap.msg[0]), 0x96);
	CHECK_EQ(le16(cap.msg[0] + 2), 2);
	CHECK_EQ(le16(cap.msg[0] + 4), 4);

	/* Run: the return, not cut, the output */
	dfu_shell_set(&t_shell);
	cap.n = 0;
	cap_input(0x95, (const uint8_t *)"help", 4);
	cap_input(0x95, (const uint8_t *)"nosuch", 6);
	CHECK_EQ(cap.n, 2);
	CHECK_EQ(le16(cap.msg[0] + 2), 8 + 10);
	CHECK_EQ(le16(cap.msg[0] + 4), 0);
	CHECK_EQ(le16(cap.msg[0] + 6), 0);
	CHECK_EQ(cap.msg[0][10], 0);
	CHECK(!memcmp(cap.msg[0] + 12, "ran: help\n", 10));
	CHECK_EQ(le16(cap.msg[1] + 6), 0xfff8);
	CHECK_EQ(le16(cap.msg[1] + 8), 0xffff);

	/* Empty: refused, nothing run */
	cap.n = 0;
	cap_input(0x95, NULL, 0);
	CHECK_EQ(cap.n, 1);
	CHECK_EQ(le16(cap.msg[0] + 2), 2);
	CHECK_EQ(le16(cap.msg[0] + 4), 2);
	dfu_rx_stop();

	/* The page's own runCommand(), as record.mjs has it, against model.mjs's shell */
	dfu_shell_set(&t_shell);
	sink_reset();
	CHECK_EQ(PLAY(shell), 0);
	dfu_shell_set(NULL);
	CHECK_EQ(PLAY(shell_none), 0);
}

int main(void)
{
	test_crypto();
	test_good();
	test_restart();
	test_refused();
	test_held();
	test_read();
	test_packets();
	test_backup();
	test_device_info();
	test_remote();
	test_device_program();
	test_device_boot_manager();
	test_backup_range();
	test_reboot();
	test_log();
	test_shell();
	test_session();

	printf("%d failure(s)\n", test_failures);
	exit(test_failures ? 1 : 0);
	return 0;
}
