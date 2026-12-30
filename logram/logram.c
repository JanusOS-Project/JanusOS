// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The log RAM, see logram/logram.h: its ring, its sessions, and the log backend that writes
 * every line into the ring as the console has it.
 */
#include "logram/logram.h"

#include "logram_internal.h"

#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_backend.h>
#include <zephyr/logging/log_backend_std.h>
#include <zephyr/logging/log_output.h>
#include <zephyr/sys/crc.h>

#include <string.h>

LOG_MODULE_REGISTER(logram, CONFIG_JANUS_LOGRAM_LOG_LEVEL);

#define NODE DT_NODELABEL(log_ram)

uint8_t *logram_base;
size_t logram_bytes;
const char *logram_program = "";
uint32_t logram_prev_session;
char logram_prev_program[24];

/* Lines go into the ring from the moment the header is set */
static bool s_ready;
static struct k_spinlock s_lock;

static uint32_t head_crc(const struct logram_head *h)
{
	return crc32_ieee((const uint8_t *)h, offsetof(struct logram_head, crc));
}

/* Under s_lock, or before anything runs: n bytes appended to the ring */
static void ring_put(const uint8_t *p, size_t n)
{
	struct logram_head *h = LOGRAM_HEAD;
	size_t size = LOGRAM_RING_SIZE;

	while (n > 0) {
		size_t off = (size_t)(h->seq % size);
		size_t k = MIN(n, size - off);

		memcpy(LOGRAM_RING + off, p, k);
		h->seq += k;
		p += k;
		n -= k;
	}
	h->crc = head_crc(h);
}

static int char_out(uint8_t *data, size_t length, void *ctx)
{
	k_spinlock_key_t key;

	ARG_UNUSED(ctx);
	if (!s_ready)
		return (int)length;
	key = k_spin_lock(&s_lock);
	ring_put(data, length);
	k_spin_unlock(&s_lock, key);
	return (int)length;
}

static uint8_t s_out_buf[128];
LOG_OUTPUT_DEFINE(s_output, char_out, s_out_buf, sizeof(s_out_buf));

static void process(const struct log_backend *const backend, union log_msg_generic *msg)
{
	/* As the console's lines, but never in colour */
	uint32_t flags = log_backend_std_get_flags() & ~LOG_OUTPUT_FLAG_COLORS;

	ARG_UNUSED(backend);
	log_format_func_t_get(LOG_OUTPUT_TEXT)(&s_output, &msg->log, flags);
}

static void panic(const struct log_backend *const backend)
{
	ARG_UNUSED(backend);
	log_output_flush(&s_output);
}

static const struct log_backend_api s_api = {
	.process = process,
	.panic = panic,
};

LOG_BACKEND_DEFINE(log_backend_logram, s_api, true);

/* What a header that did not check held, for logram_start() to say */
static uint32_t s_found_magic, s_found_size;
static bool s_found_crc;

/*
 * As Zephyr starts, before anything logs: the RAM found, and the session taken. A header that
 * checks goes on, its session the last one plus one; any other starts the ring anew.
 */
static int logram_init(void)
{
	struct logram_head *h;

	logram_base = (uint8_t *)DT_REG_ADDR(NODE);
	logram_bytes = DT_REG_SIZE(NODE);
	h = LOGRAM_HEAD;
	if (h->magic == LOGRAM_MAGIC && h->size == LOGRAM_RING_SIZE && h->crc == head_crc(h)) {
		logram_prev_session = h->session;
		memcpy(logram_prev_program, h->program, sizeof(logram_prev_program));
		logram_prev_program[sizeof(logram_prev_program) - 1] = '\0';
		h->session++;
	} else {
		s_found_magic = h->magic;
		s_found_size = h->size;
		s_found_crc = h->crc == head_crc(h);
		memset(h, 0, sizeof(*h));
		h->magic = LOGRAM_MAGIC;
		h->size = LOGRAM_RING_SIZE;
		h->session = 1;
		/* What a RAM that did not check had in the slot is no record, nor left */
		memset(LOGRAM_SLOT_REC, 0, LOGRAM_SLOT);
	}
	memset(h->program, 0, sizeof(h->program));
	h->crc = head_crc(h);
	s_ready = true;
	return 0;
}

SYS_INIT(logram_init, PRE_KERNEL_1, 0);

void logram_start(const char *program)
{
	struct logram_head *h = LOGRAM_HEAD;
	k_spinlock_key_t key;

	if (!s_ready)
		return;
	logram_program = program;
	key = k_spin_lock(&s_lock);
	strncpy(h->program, program, sizeof(h->program) - 1);
	h->crc = head_crc(h);
	k_spin_unlock(&s_lock, key);
	LOG_INF("session %u: %s, after session %u of %s", (unsigned int)h->session, program,
		(unsigned int)logram_prev_session,
		logram_prev_program[0] ? logram_prev_program : "nothing");
	if (logram_prev_session == 0 && s_found_magic != 0)
		LOG_WRN("the log RAM held no ring: magic %08x, size %u, crc %s", s_found_magic,
			s_found_size, s_found_crc ? "right" : "wrong");
	crash_reset_by_watchdog();
	crash_say();
}

bool logram_present(void)
{
	return s_ready;
}

uint32_t logram_session(void)
{
	return s_ready ? LOGRAM_HEAD->session : 0;
}

uint64_t logram_seq(void)
{
	return s_ready ? LOGRAM_HEAD->seq : 0;
}

/* volatile: nobody in this program reads what is written, and a wipe must not be left out */
static void put_last(const uint8_t *from)
{
	volatile uint8_t *p = LOGRAM_LAST;

	for (size_t i = 0; i < LOGRAM_LEFT; i++)
		p[i] = from != NULL ? from[i] : 0;
}

void logram_leave(const uint8_t left[LOGRAM_LEFT])
{
	if (s_ready)
		put_last(left);
}

bool logram_take(uint8_t left[LOGRAM_LEFT])
{
	if (!s_ready) {
		memset(left, 0, LOGRAM_LEFT);
		return false;
	}
	memcpy(left, LOGRAM_LAST, LOGRAM_LEFT);
	put_last(NULL);
	return true;
}

size_t logram_read(uint64_t seq, void *buf, size_t len, uint64_t *from)
{
	k_spinlock_key_t key;
	uint64_t end, oldest;
	size_t size, n = 0;

	*from = seq;
	if (!s_ready)
		return 0;
	size = LOGRAM_RING_SIZE;
	key = k_spin_lock(&s_lock);
	end = LOGRAM_HEAD->seq;
	oldest = end > size ? end - size : 0;
	if (seq < oldest)
		seq = oldest;
	*from = seq;
	while (n < len && seq < end) {
		size_t off = (size_t)(seq % size);
		size_t k = MIN(MIN(len - n, size - off), (size_t)(end - seq));

		memcpy((uint8_t *)buf + n, LOGRAM_RING + off, k);
		n += k;
		seq += k;
	}
	k_spin_unlock(&s_lock, key);
	return n;
}
