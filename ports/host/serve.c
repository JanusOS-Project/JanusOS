// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A small HTTP and WebSocket server, so that a browser can show and drive the simulator.
 *
 * The QEMU bridge calls serve_poll() from its main loop. Sockets are non-blocking
 * so a slow client cannot stall the screen.
 *
 * To a page go binary messages, whose first byte says what they are:
 *
 *   1  x y w h (uint16, little endian) and a PNG  part of the screen changed
 *   2  text                                       what the simulator printed
 *   3  JSON                                       status: serve_status()
 *
 * From a page come text messages: "a" says it has shown a frame, and the rest go to
 * serve_ops.line ("R" there asks for the program to start over, see serve_restart()). At most
 * FRAMES_AHEAD frames are out that a page has not said it has shown, which makes a slow link lower
 * the frame rate rather than build up a queue; with more than one, the time a frame spends on the
 * way and in the browser overlaps with the next one's. Each page has its own copy of what it was
 * last sent, and a frame is the box around what differs from it.
 *
 * There is no password: whoever can reach the address can drive the simulator, which is why it
 * listens on one address and not all of them unless told to. A page from another site cannot use
 * a visitor's browser to get in, as the WebSocket's Origin must match its Host.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* fopencookie() */
#endif

#include "serve.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <net/if.h>
#include <png.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/*
 * Pages at once, each of which costs a copy of the screen and the time to encode its frames; and
 * connections with them, enough for a browser that asks for all of the page's files side by side
 */
#define MAX_PAGES 4
/* What a request, or one message from a page, may take */
#define IN_MAX 4096
/* Log text stops going to a page this far behind; frames wait until it has caught up anyway */
#define LOG_BACKLOG_MAX (1024 * 1024)
/* What a new page gets of what was printed before it came */
#define LOG_KEEP 32768
/*
 * Frames at least this far apart. LVGL draws at most every CONFIG_LV_DEF_REFR_PERIOD (16 ms), and
 * the main loops call serve_poll() every few ms: with the gap at 16 too, a frame drawn a little
 * early waited for the next call, and frames went every 20 ms. Half the period lets each go.
 */
#define FRAME_MS 8
/*
 * Frames out to a page at once, sent and not yet shown. 60 frames a second last as long as a
 * frame's way to the page, its decoding and the way back of its "a" take under FRAMES_AHEAD
 * periods: about 50 ms with three, against a link of a few ms and decoding of 5 to 10 ms
 */
#define FRAMES_AHEAD 3
#define WS_GUID	     "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

#define MSG_FRAME  1
#define MSG_LOG	   2
#define MSG_STATUS 3

struct client {
	int fd;
	bool is_ws;
	/* Sent the first frame, which is the whole screen whatever it holds */
	bool had_frame;
	/* Frames out that the page has not said it has shown yet */
	unsigned int frames_out;
	/* Close once out is empty */
	bool closing;
	uint32_t last_frame;
	char in[IN_MAX];
	size_t nin;
	uint8_t *out;
	size_t nout, sent, cap;
	/* What the page has on its screen */
	uint16_t *seen;
};

struct png_buf {
	uint8_t *data;
	size_t len, cap;
	bool failed;
};

static struct client s_clients[SERVE_CLIENTS];
static int s_listen = -1;
static int s_w, s_h;
static const uint16_t *s_fb;
static const struct serve_ops *s_ops;
static uint8_t *s_row;
static struct png_buf s_png;
static char *s_status;
static char s_log[LOG_KEEP];
static size_t s_log_len;

static uint32_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* ---------------------------------------------------------------- the WebSocket key */

static uint32_t rol(uint32_t v, int n)
{
	return (v << n) | (v >> (32 - n));
}

static void sha1_block(uint32_t *h, const uint8_t *b)
{
	uint32_t w[80], a = h[0], x = h[1], c = h[2], d = h[3], e = h[4];

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)b[i * 4] << 24 | (uint32_t)b[i * 4 + 1] << 16 |
		       (uint32_t)b[i * 4 + 2] << 8 | b[i * 4 + 3];
	for (int i = 16; i < 80; i++)
		w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	for (int i = 0; i < 80; i++) {
		uint32_t f, k, t;

		if (i < 20) {
			f = (x & c) | (~x & d);
			k = 0x5A827999;
		} else if (i < 40) {
			f = x ^ c ^ d;
			k = 0x6ED9EBA1;
		} else if (i < 60) {
			f = (x & c) | (x & d) | (c & d);
			k = 0x8F1BBCDC;
		} else {
			f = x ^ c ^ d;
			k = 0xCA62C1D6;
		}
		t = rol(a, 5) + f + e + k + w[i];
		e = d;
		d = c;
		c = rol(x, 30);
		x = a;
		a = t;
	}
	h[0] += a;
	h[1] += x;
	h[2] += c;
	h[3] += d;
	h[4] += e;
}

/* SHA-1, which the WebSocket handshake asks for; it protects nothing here */
static void sha1(const char *data, size_t len, uint8_t *out)
{
	uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
	uint64_t bits = (uint64_t)len * 8;
	bool padded = false, finished = false;
	size_t done = 0;

	while (!finished) {
		size_t n = len - done > 64 ? 64 : len - done;
		uint8_t block[64] = { 0 };

		memcpy(block, data + done, n);
		done += n;
		if (n < 64 && !padded) {
			block[n] = 0x80;
			padded = true;
		}
		/* The length goes in the last 8 bytes, of this block if the padding left room */
		if (padded && n < 56) {
			for (int i = 0; i < 8; i++)
				block[63 - i] = (uint8_t)(bits >> (i * 8));
			finished = true;
		}
		sha1_block(h, block);
	}
	for (int i = 0; i < 20; i++)
		out[i] = (uint8_t)(h[i / 4] >> (24 - (i % 4) * 8));
}

/* out holds 4 characters for every 3 bytes, and the terminator */
static void base64(const uint8_t *in, size_t len, char *out)
{
	static const char abc[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = (uint32_t)in[i] << 16;

		if (i + 1 < len)
			v |= (uint32_t)in[i + 1] << 8;
		if (i + 2 < len)
			v |= in[i + 2];
		*out++ = abc[(v >> 18) & 63];
		*out++ = abc[(v >> 12) & 63];
		*out++ = i + 1 < len ? abc[(v >> 6) & 63] : '=';
		*out++ = i + 2 < len ? abc[v & 63] : '=';
	}
	*out = '\0';
}

/* ---------------------------------------------------------------- output */

static void client_close(struct client *c)
{
	bool was_page = c->is_ws;

	close(c->fd);
	free(c->out);
	free(c->seen);
	memset(c, 0, sizeof(*c));
	c->fd = -1;
	if (was_page && s_ops->closed)
		s_ops->closed();
}

static void out_add(struct client *c, const void *data, size_t len)
{
	if (c->nout + len > c->cap) {
		size_t cap = c->cap ? c->cap : 4096;
		uint8_t *p;

		while (cap < c->nout + len)
			cap *= 2;
		p = realloc(c->out, cap);
		if (p == NULL) {
			c->closing = true;
			return;
		}
		c->out = p;
		c->cap = cap;
	}
	memcpy(c->out + c->nout, data, len);
	c->nout += len;
}

/* Send what the socket will take, keeping the rest for the next poll */
static void out_flush(struct client *c)
{
	while (c->sent < c->nout) {
		ssize_t n = send(c->fd, c->out + c->sent, c->nout - c->sent, MSG_NOSIGNAL);

		if (n > 0) {
			c->sent += (size_t)n;
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		c->nout = c->sent = 0;
		client_close(c);
		return;
	}
	c->nout = c->sent = 0;
	if (c->closing)
		client_close(c);
}

/* A WebSocket frame's header: server frames are not masked */
static void ws_header(struct client *c, uint8_t opcode, size_t len)
{
	uint8_t h[4] = { (uint8_t)(0x80 | opcode) };

	if (len < 126) {
		h[1] = (uint8_t)len;
		out_add(c, h, 2);
	} else if (len < 65536) {
		h[1] = 126;
		h[2] = (uint8_t)(len >> 8);
		h[3] = (uint8_t)len;
		out_add(c, h, 4);
	} else {
		uint8_t l[8];

		h[1] = 127;
		out_add(c, h, 2);
		for (int i = 0; i < 8; i++)
			l[i] = (uint8_t)((uint64_t)len >> (56 - i * 8));
		out_add(c, l, 8);
	}
}

static void ws_send(struct client *c, uint8_t type, const void *data, size_t len)
{
	ws_header(c, 2, len + 1);
	out_add(c, &type, 1);
	out_add(c, data, len);
}

/* ---------------------------------------------------------------- the log */

/*
 * Keep it for pages to come and hand it to those there now. This runs inside printf(), anywhere
 * in the simulator, so it only touches buffers; the sockets wait for serve_poll().
 */
static void log_add(const char *text, size_t len)
{
	if (len >= LOG_KEEP) {
		text += len - LOG_KEEP;
		len = LOG_KEEP;
	}
	if (s_log_len + len > LOG_KEEP) {
		size_t drop = s_log_len + len - LOG_KEEP;

		memmove(s_log, s_log + drop, s_log_len - drop);
		s_log_len -= drop;
	}
	memcpy(s_log + s_log_len, text, len);
	s_log_len += len;

	for (int i = 0; i < SERVE_CLIENTS; i++) {
		struct client *c = &s_clients[i];

		if (c->fd >= 0 && c->is_ws && c->nout < LOG_BACKLOG_MAX)
			ws_send(c, MSG_LOG, text, len);
	}
}

static ssize_t log_write(void *cookie, const char *text, size_t len)
{
	int fd = *(int *)cookie;
	size_t done = 0;

	/* Still to where it was going: whoever started the simulator may be reading it */
	while (done < len) {
		ssize_t n = write(fd, text + done, len - done);

		if (n <= 0)
			break;
		done += (size_t)n;
	}
	log_add(text, len);
	return (ssize_t)len;
}

/* stdout and stderr through log_write(): every printf() in the simulator comes along */
static void log_capture(void)
{
	static int out_fd = STDOUT_FILENO, err_fd = STDERR_FILENO;
	static const cookie_io_functions_t io = { .write = log_write };
	FILE *out = fopencookie(&out_fd, "w", io);
	FILE *err = fopencookie(&err_fd, "w", io);

	if (out == NULL || err == NULL)
		return;
	fflush(stdout);
	fflush(stderr);
	setvbuf(out, NULL, _IOLBF, 0);
	setvbuf(err, NULL, _IOLBF, 0);
	stdout = out;
	stderr = err;
}

/* ---------------------------------------------------------------- frames */

static void png_data(png_structp png, png_bytep data, png_size_t len)
{
	struct png_buf *b = png_get_io_ptr(png);

	if (b->len + len > b->cap) {
		size_t cap = b->cap ? b->cap * 2 : 65536;
		uint8_t *p;

		while (cap < b->len + len)
			cap *= 2;
		p = realloc(b->data, cap);
		if (p == NULL) {
			b->failed = true;
			return;
		}
		b->data = p;
		b->cap = cap;
	}
	memcpy(b->data + b->len, data, len);
	b->len += len;
}

static void png_nothing(png_structp png)
{
	(void)png;
}

/*
 * The box at x, y of the frame buffer as a PNG in s_png. Compressed lightly: this holds up the
 * whole simulator, and the screen is mostly flat colour anyway. With no filter the PNGs of a
 * 410x494 screen come out a fifth smaller and a fifth quicker than with the Sub filter (about
 * 2.4 ms against 3 ms on a whole screen of watch face). libpng reports errors by longjmp().
 */
static bool png_encode(int x, int y, int w, int h)
{
	png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	png_infop info = png ? png_create_info_struct(png) : NULL;

	if (info == NULL) {
		png_destroy_write_struct(&png, NULL);
		return false;
	}
	if (setjmp(png_jmpbuf(png))) {
		png_destroy_write_struct(&png, &info);
		return false;
	}
	s_png.len = 0;
	s_png.failed = false;
	png_set_write_fn(png, &s_png, png_data, png_nothing);
	png_set_compression_level(png, 1);
	png_set_filter(png, 0, PNG_FILTER_NONE);
	png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGB,
		     PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	for (int j = 0; j < h; j++) {
		const uint16_t *line = s_fb + (size_t)(y + j) * (size_t)s_w + x;

		for (int i = 0; i < w; i++) {
			uint16_t c = line[i];
			uint8_t r5 = c >> 11, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;

			/* Widen to 8 bits, repeating the top bits so that full scale is 255 */
			s_row[i * 3] = (uint8_t)((r5 << 3) | (r5 >> 2));
			s_row[i * 3 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
			s_row[i * 3 + 2] = (uint8_t)((b5 << 3) | (b5 >> 2));
		}
		png_write_row(png, s_row);
	}
	png_write_end(png, NULL);
	png_destroy_write_struct(&png, &info);
	return !s_png.failed;
}

/* The box around what differs from what the page has; false if nothing does */
static bool frame_box(const struct client *c, int *x, int *y, int *w, int *h)
{
	size_t row = (size_t)s_w * sizeof(uint16_t);
	int y0 = 0, y1 = s_h - 1, x0 = s_w, x1 = -1;

	if (!c->had_frame) {
		*x = *y = 0;
		*w = s_w;
		*h = s_h;
		return true;
	}
	while (y0 < s_h && memcmp(s_fb + (size_t)y0 * s_w, c->seen + (size_t)y0 * s_w, row) == 0)
		y0++;
	if (y0 == s_h)
		return false;
	while (memcmp(s_fb + (size_t)y1 * s_w, c->seen + (size_t)y1 * s_w, row) == 0)
		y1--;
	for (int j = y0; j <= y1; j++) {
		const uint16_t *a = s_fb + (size_t)j * s_w, *b = c->seen + (size_t)j * s_w;

		for (int i = 0; i < x0; i++) {
			if (a[i] != b[i]) {
				x0 = i;
				break;
			}
		}
		for (int i = s_w - 1; i > x1; i--) {
			if (a[i] != b[i]) {
				x1 = i;
				break;
			}
		}
	}
	*x = x0;
	*y = y0;
	*w = x1 - x0 + 1;
	*h = y1 - y0 + 1;
	return true;
}

static void frame_send(struct client *c)
{
	uint32_t now = now_ms();
	int x, y, w, h;
	uint8_t head[8];

	if (c->frames_out >= FRAMES_AHEAD || c->nout || now - c->last_frame < FRAME_MS ||
	    !frame_box(c, &x, &y, &w, &h))
		return;
	if (!png_encode(x, y, w, h))
		return;
	head[0] = (uint8_t)x;
	head[1] = (uint8_t)(x >> 8);
	head[2] = (uint8_t)y;
	head[3] = (uint8_t)(y >> 8);
	head[4] = (uint8_t)w;
	head[5] = (uint8_t)(w >> 8);
	head[6] = (uint8_t)h;
	head[7] = (uint8_t)(h >> 8);
	ws_header(c, 2, 1 + sizeof(head) + s_png.len);
	out_add(c, (uint8_t[]){ MSG_FRAME }, 1);
	out_add(c, head, sizeof(head));
	out_add(c, s_png.data, s_png.len);
	for (int j = 0; j < h; j++)
		memcpy(c->seen + (size_t)(y + j) * s_w + x, s_fb + (size_t)(y + j) * s_w + x,
		       (size_t)w * sizeof(uint16_t));
	c->had_frame = true;
	c->frames_out++;
	c->last_frame = now;
}

/* ---------------------------------------------------------------- requests */

/* The value of a request's header, trimmed; false if it has none or it does not fit */
static bool header_get(const char *req, const char *name, char *out, size_t size)
{
	size_t n = strlen(name);
	const char *p = strstr(req, "\r\n");

	while (p && p[2] != '\r' && p[2] != '\0') {
		const char *line = p + 2, *end = strstr(line, "\r\n");

		p = end;
		if (end == NULL || strncasecmp(line, name, n) != 0 || line[n] != ':')
			continue;
		line += n + 1;
		while (line < end && (*line == ' ' || *line == '\t'))
			line++;
		while (end > line && (end[-1] == ' ' || end[-1] == '\t'))
			end--;
		if ((size_t)(end - line) >= size)
			return false;
		memcpy(out, line, (size_t)(end - line));
		out[end - line] = '\0';
		return true;
	}
	return false;
}

static void http_reply(struct client *c, const char *status, const char *type, const void *body,
		       size_t len)
{
	char head[384];
	int n = snprintf(head, sizeof(head),
			 "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
			 "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
			 "Content-Security-Policy: default-src 'self'; img-src 'self' data:\r\n"
			 "Connection: close\r\n\r\n",
			 status, type, len);

	out_add(c, head, (size_t)n);
	out_add(c, body, len);
	c->closing = true;
}

/* A page from elsewhere must not get to drive the simulator through its visitor's browser */
static bool origin_ok(const char *req)
{
	char origin[256], host[256];
	const char *o;

	/* Browsers always send it; a client without one is not a page */
	if (!header_get(req, "Origin", origin, sizeof(origin)))
		return true;
	if (!header_get(req, "Host", host, sizeof(host)))
		return false;
	o = strstr(origin, "://");
	return o && strcasecmp(o + 3, host) == 0;
}

static void ws_upgrade(struct client *c, const char *key)
{
	char joined[128], accept[32], head[256];
	uint8_t digest[20];
	int n;

	c->seen = calloc((size_t)s_w * s_h, sizeof(uint16_t));
	if (c->seen == NULL) {
		c->closing = true;
		return;
	}
	n = snprintf(joined, sizeof(joined), "%s%s", key, WS_GUID);
	sha1(joined, (size_t)n, digest);
	base64(digest, sizeof(digest), accept);
	n = snprintf(head, sizeof(head),
		     "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
		     "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
		     accept);
	out_add(c, head, (size_t)n);
	c->is_ws = true;
	if (s_status)
		ws_send(c, MSG_STATUS, s_status, strlen(s_status));
	if (s_log_len)
		ws_send(c, MSG_LOG, s_log, s_log_len);
}

/* The page's file a GET asks for, "/" being index.html; NULL if it has none of that name */
static const struct serve_file *file_find(const char *req)
{
	const char *path = req + strlen("GET ");
	size_t n;

	if (strncmp(req, "GET ", 4) != 0)
		return NULL;
	n = strcspn(path, " ?\r\n");
	if (n == 1 && path[0] == '/') {
		path = "/index.html";
		n = strlen(path);
	}
	for (const struct serve_file *f = serve_files; f->path; f++) {
		if (strlen(f->path) == n && memcmp(f->path, path, n) == 0)
			return f;
	}
	return NULL;
}

static int pages(void)
{
	int n = 0;

	for (int i = 0; i < SERVE_CLIENTS; i++)
		n += s_clients[i].fd >= 0 && s_clients[i].is_ws;
	return n;
}

/* A whole request is in c->in */
static void http_request(struct client *c)
{
	static const char full[] = "As many pages as can be are open already.\n";
	static const char not_found[] = "Nothing here.\n";
	static const char other_site[] = "This address only takes its own page.\n";
	static const char bad[] = "That is not a request this server takes.\n";
	char key[64], upgrade[32];
	char *req = c->in;
	const struct serve_file *file = file_find(req);
	bool is_ws_path = strncmp(req, "GET /ws ", 8) == 0;

	if (strncmp(req, "GET ", 4) != 0) {
		http_reply(c, "405 Method Not Allowed", "text/plain", bad, sizeof(bad) - 1);
	} else if (file != NULL) {
		http_reply(c, "200 OK", file->type, file->data, (size_t)file->len);
	} else if (!is_ws_path) {
		http_reply(c, "404 Not Found", "text/plain", not_found, sizeof(not_found) - 1);
	} else if (!origin_ok(req)) {
		http_reply(c, "403 Forbidden", "text/plain", other_site, sizeof(other_site) - 1);
	} else if (!header_get(req, "Upgrade", upgrade, sizeof(upgrade)) ||
		   strcasecmp(upgrade, "websocket") != 0 ||
		   !header_get(req, "Sec-WebSocket-Key", key, sizeof(key))) {
		http_reply(c, "400 Bad Request", "text/plain", bad, sizeof(bad) - 1);
	} else if (pages() >= MAX_PAGES) {
		http_reply(c, "503 Service Unavailable", "text/plain", full, sizeof(full) - 1);
	} else {
		ws_upgrade(c, key);
	}
	c->nin = 0;
}

/*
 * The whole messages in c->in. Pages send short, masked, single-frame text, so anything else is
 * not a page, and goes. Returns false if the client went.
 */
static bool ws_messages(struct client *c)
{
	size_t at = 0;

	while (c->nin - at >= 2) {
		uint8_t *p = (uint8_t *)c->in + at;
		uint8_t opcode = p[0] & 0x0F;
		size_t len = p[1] & 0x7F, head = 2 + 4;
		uint8_t *mask, *data;

		if (!(p[0] & 0x80) || !(p[1] & 0x80) || len == 127) {
			c->nout = c->sent = 0;
			client_close(c);
			return false;
		}
		if (len == 126) {
			if (c->nin - at < 4)
				break;
			len = (size_t)p[2] << 8 | p[3];
			head += 2;
		}
		/* Bigger than the buffer would never come in whole */
		if (head + len >= IN_MAX) {
			c->nout = c->sent = 0;
			client_close(c);
			return false;
		}
		if (c->nin - at < head + len)
			break;
		mask = p + head - 4;
		data = p + head;
		for (size_t i = 0; i < len; i++)
			data[i] ^= mask[i & 3];
		at += head + len;

		if (opcode == 1) {
			char saved = (char)data[len];

			/* Room for the terminator: head + len < IN_MAX */
			data[len] = '\0';
			if (strcmp((char *)data, "a") != 0)
				s_ops->line((char *)data);
			else if (c->frames_out > 0)
				c->frames_out--;
			data[len] = (uint8_t)saved;
		} else if (opcode == 8) {
			ws_header(c, 8, 0);
			c->closing = true;
		} else if (opcode == 9) {
			ws_header(c, 10, len);
			out_add(c, data, len);
		} else if (opcode != 10) {
			c->nout = c->sent = 0;
			client_close(c);
			return false;
		}
	}
	memmove(c->in, c->in + at, c->nin - at);
	c->nin -= at;
	return true;
}

static void client_read(struct client *c)
{
	for (;;) {
		ssize_t n = recv(c->fd, c->in + c->nin, sizeof(c->in) - 1 - c->nin, 0);

		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
			c->nout = c->sent = 0;
			client_close(c);
			return;
		}
		if (n < 0)
			return;
		c->nin += (size_t)n;
		c->in[c->nin] = '\0';
		if (c->is_ws) {
			if (!ws_messages(c))
				return;
		} else if (strstr(c->in, "\r\n\r\n")) {
			http_request(c);
		} else if (c->nin == sizeof(c->in) - 1) {
			c->nout = c->sent = 0;
			client_close(c);
			return;
		}
		if (c->closing)
			return;
	}
}

static void client_accept(void)
{
	int fd = accept(s_listen, NULL, NULL);
	int one = 1;

	if (fd < 0)
		return;
	for (int i = 0; i < SERVE_CLIENTS; i++) {
		struct client *c = &s_clients[i];

		if (c->fd >= 0)
			continue;
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
		/* A finger's moves should not wait to fill a packet */
		setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		c->fd = fd;
		return;
	}
	close(fd);
}

/* ---------------------------------------------------------------- the server */

void serve_poll(void)
{
	struct pollfd p[SERVE_CLIENTS + 1];

	if (s_listen < 0)
		return;
	p[0].fd = s_listen;
	p[0].events = POLLIN;
	for (int i = 0; i < SERVE_CLIENTS; i++) {
		const struct client *c = &s_clients[i];

		p[i + 1].fd = c->fd;
		p[i + 1].events = (short)(POLLIN | (c->nout ? POLLOUT : 0));
	}
	if (poll(p, SERVE_CLIENTS + 1, 0) < 0)
		return;
	for (int i = 0; i < SERVE_CLIENTS; i++) {
		struct client *c = &s_clients[i];

		if (c->fd < 0)
			continue;
		if (p[i + 1].revents & (POLLIN | POLLHUP | POLLERR))
			client_read(c);
		if (c->fd >= 0 && c->is_ws && !c->closing)
			frame_send(c);
		if (c->fd >= 0)
			out_flush(c);
	}
	if (p[0].revents & POLLIN)
		client_accept();
}

void serve_status(const char *json)
{
	char *copy = strdup(json);

	if (copy == NULL)
		return;
	free(s_status);
	s_status = copy;
	for (int i = 0; i < SERVE_CLIENTS; i++) {
		struct client *c = &s_clients[i];

		if (c->fd >= 0 && c->is_ws)
			ws_send(c, MSG_STATUS, s_status, strlen(s_status));
	}
}

/*
 * The arguments this program was started with, from the kernel, into args, and argv pointing into
 * them; false if they do not fit
 */
static bool own_args(char *args, size_t size, char **argv, int max)
{
	int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
	size_t len = 0;
	int argc = 0;
	ssize_t n;

	if (fd < 0)
		return false;
	while (len < size && (n = read(fd, args + len, size - len)) > 0)
		len += (size_t)n;
	close(fd);
	/* Each ends in a NUL, and a full buffer may have cut the last one off */
	if (len == 0 || len == size || args[len - 1] != '\0')
		return false;
	for (size_t at = 0; at < len; at += strlen(args + at) + 1) {
		if (argc == max - 1)
			return false;
		argv[argc++] = args + at;
	}
	argv[argc] = NULL;
	return true;
}

void serve_restart(void)
{
	static char args[8192];
	static char *argv[64];
	sigset_t none;

	if (!own_args(args, sizeof(args), argv, (int)(sizeof(argv) / sizeof(argv[0])))) {
		fprintf(stderr, "serve: cannot start over: cannot read my arguments\n");
		return;
	}
	printf("serve: starting over\n");
	fflush(stdout);
	fflush(stderr);
	/* What is still to go to the pages, as far as the sockets take it */
	for (int i = 0; i < SERVE_CLIENTS; i++) {
		if (s_clients[i].fd >= 0)
			out_flush(&s_clients[i]);
	}
	/*
	 * Nothing but stdin, stdout and stderr goes on to the new program: the sockets close, so
	 * the pages see the connection go and the port is free to listen on again (SO_REUSEADDR
	 * lets it, though the connections linger). The new program gets the signal mask of the
	 * thread that calls execvp(), and a simulator's threads may block some; ignored signals
	 * stay ignored.
	 */
	close_range(3, ~0U, CLOSE_RANGE_CLOEXEC);
	sigemptyset(&none);
	pthread_sigmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	/*
	 * The program's file as it was started, so that one rebuilt since runs: argv[0] from the
	 * same working directory, or looked up on PATH as a shell would have
	 */
	execvp(argv[0], argv);
	signal(SIGPIPE, SIG_IGN);
	fprintf(stderr, "serve: cannot start over: %s\n", strerror(errno));
}

int serve_start(const char *where, int32_t w, int32_t h, const uint16_t *fb,
		const struct serve_ops *ops)
{
	struct sockaddr_in sa = { .sin_family = AF_INET };
	char addr[INET_ADDRSTRLEN] = "127.0.0.1";
	const char *colon = strrchr(where, ':');
	const char *port_text = colon ? colon + 1 : where;
	long port = strtol(port_text, NULL, 10);
	int one = 1;

	if (port < 0 || port > 65535 || port_text[0] == '\0') {
		fprintf(stderr, "--serve %s: expected [ADDR:]PORT\n", where);
		return -1;
	}
	if (colon)
		snprintf(addr, sizeof(addr), "%.*s", (int)(colon - where), where);
	if (inet_pton(AF_INET, addr, &sa.sin_addr) != 1) {
		fprintf(stderr, "--serve %s: '%s' is not an IPv4 address\n", where, addr);
		return -1;
	}
	sa.sin_port = htons((uint16_t)port);

	s_listen = socket(AF_INET, SOCK_STREAM, 0);
	if (s_listen < 0) {
		fprintf(stderr, "--serve: socket: %s\n", strerror(errno));
		return -1;
	}
	setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(s_listen, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(s_listen, 8) != 0) {
		fprintf(stderr, "--serve: cannot listen on %s:%ld: %s\n", addr, port,
			strerror(errno));
		close(s_listen);
		s_listen = -1;
		return -1;
	}
	fcntl(s_listen, F_SETFL, fcntl(s_listen, F_GETFL) | O_NONBLOCK);
	/* A page that goes in the middle of a send must not end the simulator */
	signal(SIGPIPE, SIG_IGN);

	s_w = w;
	s_h = h;
	s_fb = fb;
	s_ops = ops;
	s_row = malloc((size_t)w * 3);
	if (s_row == NULL)
		return -1;
	for (int i = 0; i < SERVE_CLIENTS; i++)
		s_clients[i].fd = -1;

	log_capture();
	printf("serve: open http://%s:%ld\n", addr, port);
	return 0;
}

int serve_fds(struct pollfd *p, int n)
{
	int k = 0;

	if (s_listen < 0)
		return 0;
	if (k < n) {
		p[k].fd = s_listen;
		p[k++].events = POLLIN;
	}
	for (int i = 0; i < SERVE_CLIENTS && k < n; i++) {
		const struct client *c = &s_clients[i];

		if (c->fd < 0)
			continue;
		p[k].fd = c->fd;
		p[k++].events = (short)(POLLIN | (c->nout ? POLLOUT : 0));
	}
	return k;
}
