// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The development command line (shell), each line sent as the web page sends it,
 * SHELL_RUN into dfu, and the SHELL_RESULT it answers read: memory read and written,
 * an EEPROM on the emulated I2C bus written and read, a GPIO set and read, a module's log
 * level changed, the reset there, a command that is not; and, in the build without the
 * option, no shell at all.
 */
#include "dfu/dfu.h"
#include "shell/shell.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>

#ifdef CONFIG_GPIO_EMUL
#include <zephyr/drivers/gpio/gpio_emul.h>
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(shelltest, CONFIG_JANUS_SHELLTEST_LOG_LEVEL);

static int failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			failures++;                                              \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			failures++;                                                               \
		}                                                                                 \
	} while (0)

/* The last SHELL_RESULT: its code, the command's return, whether cut, and the output */
static struct {
	uint8_t msg[DFU_SHELL_OUTPUT + 64];
	size_t len, have;
	int code, ret;
	bool cut;
	char out[DFU_SHELL_OUTPUT + 1];
} r;

/* The receiver's notifications put back together, as the page does */
static int cap_send(const void *buf, size_t len, void *user)
{
	const uint8_t *p = buf;

	(void)user;
	if (len < 2)
		return 0;
	if (p[1] == 0 || p[1] == 1) {
		r.len = p[2] | p[3] << 8;
		r.have = 0;
		p += 4;
		len -= 4;
	} else {
		p += 2;
		len -= 2;
	}
	memcpy(&r.msg[r.have], p, len);
	r.have += len;
	if (r.have >= r.len && (r.msg[0] | r.msg[1] << 8) == 0x96) {
		size_t blen = r.msg[2] | r.msg[3] << 8;
		const uint8_t *b = &r.msg[4];

		r.code = b[0] | b[1] << 8;
		r.ret = blen >= 8 ?
				(int32_t)(b[2] | b[3] << 8 | b[4] << 16 | (uint32_t)b[5] << 24) :
				0;
		r.cut = blen >= 8 && b[6];
		r.out[0] = '\0';
		if (blen > 8) {
			memcpy(r.out, &b[8], blen - 8);
			r.out[blen - 8] = '\0';
		}
	}
	return 0;
}

static const struct dfu_link cap_link = { .send = cap_send, .mtu = 244, .local = true };

static int sk_prepare(const struct dfu_image *imgs, size_t n, void *user)
{
	(void)imgs;
	(void)n;
	(void)user;
	return DFU_ERR_NOT_READY;
}

static int sk_io(uint8_t id, uint32_t off, void *buf, size_t len, void *user)
{
	(void)id;
	(void)off;
	(void)buf;
	(void)len;
	(void)user;
	return -ENOTSUP;
}

static int sk_write(uint8_t id, uint32_t off, const void *buf, size_t len, void *user)
{
	return sk_io(id, off, (void *)buf, len, user);
}

static int sk_begin(uint8_t id, uint32_t size, void *user)
{
	(void)id;
	(void)size;
	(void)user;
	return -ENOTSUP;
}

static void sk_end(int status, void *user)
{
	(void)status;
	(void)user;
}

static const struct dfu_sink sink = {
	.prepare = sk_prepare,
	.begin = sk_begin,
	.write = sk_write,
	.read = sk_io,
	.end = sk_end,
};

/* One line, as the page sends it: SHELL_RUN, in fragments if it is long */
static void run(const char *line)
{
	static uint8_t m[4 + DFU_SHELL_LINE + 16];
	size_t len = strlen(line);
	uint8_t f[244];
	size_t off;

	m[0] = 0x95;
	m[1] = 0;
	m[2] = (uint8_t)len;
	m[3] = (uint8_t)(len >> 8);
	memcpy(&m[4], line, len);
	r.code = -1;
	if (len + 8 <= sizeof(f)) {
		f[0] = 1;
		f[1] = 0;
		f[2] = (uint8_t)(len + 4);
		f[3] = (uint8_t)((len + 4) >> 8);
		memcpy(&f[4], m, len + 4);
		dfu_rx_input(f, len + 8);
		printf("  > %.60s: code %d, returned %d\n%.300s", line, r.code, r.ret, r.out);
		return;
	}
	f[0] = 1;
	f[1] = 1;
	f[2] = (uint8_t)(len + 4);
	f[3] = (uint8_t)((len + 4) >> 8);
	memcpy(&f[4], m, sizeof(f) - 4);
	dfu_rx_input(f, sizeof(f));
	for (off = sizeof(f) - 4; off < len + 4;) {
		size_t n = MIN(len + 4 - off, sizeof(f) - 2);

		f[1] = off + n == len + 4 ? 3 : 2;
		memcpy(&f[2], &m[off], n);
		dfu_rx_input(f, n + 2);
		off += n;
	}
}

#ifdef CONFIG_JANUS_SHELL

static volatile uint32_t word = 0x12345678;

static void test_on(void)
{
	char line[96];

	printf("on\n");
	/* Memory: a word read, then written */
	snprintf(line, sizeof(line), "devmem 0x%lx 32", (unsigned long)(uintptr_t)&word);
	run(line);
	CHECK_EQ(r.code, 0);
	CHECK_EQ(r.ret, 0);
	CHECK(strstr(r.out, "0x12345678") != NULL);
	snprintf(line, sizeof(line), "devmem 0x%lx 32 0xcafe0001", (unsigned long)(uintptr_t)&word);
	run(line);
	CHECK_EQ(r.ret, 0);
	CHECK_EQ(word, 0xcafe0001);

	/* I2C: the EEPROM's bytes written, then read back */
	run("i2c write " DEVICE_DT_NAME(DT_NODELABEL(sim_i2c)) " 0x50 0x10 0xab 0xcd");
	CHECK_EQ(r.ret, 0);
	run("i2c read " DEVICE_DT_NAME(DT_NODELABEL(sim_i2c)) " 0x50 0x10 2");
	CHECK_EQ(r.ret, 0);
	CHECK(strstr(r.out, "ab cd") != NULL);

	/* GPIO: a pin set as an output, seen on the emulator's side */
	run("gpio conf " DEVICE_DT_NAME(DT_NODELABEL(sim_gpio)) " 5 o");
	CHECK_EQ(r.ret, 0);
	run("gpio set " DEVICE_DT_NAME(DT_NODELABEL(sim_gpio)) " 5 1");
	CHECK_EQ(r.ret, 0);
	CHECK_EQ(gpio_emul_output_get(DEVICE_DT_GET(DT_NODELABEL(sim_gpio)), 5), 1);

	/* A module's level, set and said; one not there */
	run("level shelltest 1");
	CHECK_EQ(r.ret, 0);
	CHECK(strstr(r.out, "shelltest at 1") != NULL);
	run("level shelltest");
	CHECK(strstr(r.out, "shelltest at 1") != NULL);
	run("level shelltest 4");
	CHECK(strstr(r.out, "shelltest at 4") != NULL);
	run("level nobody 1");
	CHECK(r.ret != 0);

	/* The reset is there, and the panel's commands only on a board with the panels */
	run("help");
	CHECK_EQ(r.ret, 0);
	CHECK(strstr(r.out, "reset") != NULL);
	CHECK(strstr(r.out, "devmem") != NULL);
	CHECK(strstr(r.out, "lcd") == NULL);

	/* A command there is not: its error, and the return; output cut at the most sent */
	run("nosuch");
	CHECK_EQ(r.code, 0);
	CHECK(r.ret != 0);
	CHECK(strstr(r.out, "nosuch") != NULL);
	run("device list");
	CHECK_EQ(r.ret, 0);
	CHECK(strstr(r.out, DEVICE_DT_NAME(DT_NODELABEL(sim_gpio))) != NULL);
}

static void test_lines(void)
{
	char line[DFU_SHELL_LINE + 2];

	printf("lines\n");
	/* Too long, and empty: refused */
	memset(line, 'x', sizeof(line) - 1);
	line[sizeof(line) - 1] = '\0';
	run(line);
	CHECK_EQ(r.code, 2);
}

#endif

static void test_none(void)
{
	printf("none\n");
	dfu_shell_set(NULL);
	run("help");
	CHECK_EQ(r.code, 4);
}

int main(void)
{
	/* The shell's thread starts it, at its own priority */
	k_msleep(100);
	CHECK_EQ(dfu_rx_start(&cap_link, &sink), 0);
	dfu_shell_set(janus_shell());
#ifdef CONFIG_JANUS_SHELL
	CHECK(janus_shell() != NULL);
	test_on();
	test_lines();
#else
	/* Off: no shell to give, and the page told there is none */
	CHECK(janus_shell() == NULL);
	run("help");
	CHECK_EQ(r.code, 4);
#endif
	test_none();
	dfu_rx_stop();
	printf("%d failure(s)\n", failures);
	exit(failures ? 1 : 0);
	return 0;
}
