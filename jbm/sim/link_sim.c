// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The link to the phone on QEMU, which has no radio: a thread of its own, the only
 * one that calls into dfu, which plays the web page's part on the debug commands of
 * sim_cmd_jbm.c.
 *  - "send_janus NAME [unplug]" replays a recording of the web page sending a package, one of
 *    those in tests/dfu/rec/, built in, to JBM's sink, as dfu_replay() does; with
 *    unplug, the charger is unplugged once the sink has written the first bytes. "stall" is
 *    held (dfu_replay_held()): the receiver is left running, as a web page gone quiet leaves it.
 *    "file" is no recording built in but the host's file package.rec in the directory QEMU runs
 *    in, read through semihosting as it is played: a package as it is given out, some 9 MB.
 *  - "backup_pull [drop PAGE]" reads the backup JBM offers, page by page, as the web
 *    page does, and keeps only their checksum; the link drops at PAGE if given. It reads
 *    through the offer's own callbacks, past the protocol, which tests/dfu checks.
 *  - "remote_view" and "remote_answer NAME [SCREEN]" are the web page's view of JBM's
 *    screen and its buttons, through link_remote()'s callbacks, past the protocol too.
 *  - "link_up" and "link_down" have the web page connect, which the watch knows, and go.
 *    "client new" has a client connect that nobody has allowed, and "client ask
 *    [NUMBER]" one that asks to be: the question is the program's (link/client.h), answered,
 *    given up or not answered in time, as with a radio. What dfu's session does before and after
 *    it is tested in tests/dfu and with a radio. JBM's restart leaves a client that nobody has
 *    allowed as it is, so that JBM starts without one it may count; else the web page is there from
 *    the start.
 *  - "link_log [FROM]" is the web page's log window: it subscribes to the log, takes what
 *    the log holds, and asks for the crash record, over the protocol itself, on a link of its
 *    own (link_sim_log()); "link_shell LINE" its command line (link_sim_shell()); "link_info"
 *    what it asks the watch first (link_sim_info()).
 */
#include "link/client.h"
#include "link/link.h"
#include "link_sim.h"

#include "jbm/jobs/backup.h"
#include "jbm/guard/battery.h"
#include "sim_vbat.h"
#include "shell/shell.h"

#include "osal/osal.h"

#include "janus/drivers/emul_eta4662.h"

#include <zephyr/arch/common/semihost.h>
#include <zephyr/drivers/adc/adc_emul.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* The recordings as arrays, made by jbm/CMakeLists.txt */
#include "recordings.h"

LOG_MODULE_REGISTER(link, CONFIG_JANUS_LINK_LOG_LEVEL);

#define THREAD_PRIO 18
#define THREAD_SIZE 4096
#define PAGE_MAX    4096
#define SPARE_MAX   256

/* held: the web page gone quiet at its end, the link up; what came in is left unended */
static const struct {
	const char *name;
	const uint8_t *rec;
	size_t len;
	bool held;
} s_recs[] = {
	{ "good", rec_good, sizeof(rec_good), false },
	{ "code-only", rec_code_only, sizeof(rec_code_only), false },
	{ "jbm", rec_jbm, sizeof(rec_jbm), false },
	{ "ram", rec_ram, sizeof(rec_ram), false },
	{ "restart", rec_restart, sizeof(rec_restart), false },
	{ "abort", rec_abort, sizeof(rec_abort), false },
	{ "refused", rec_refused, sizeof(rec_refused), false },
	{ "pick-promax-good", rec_pick_promax_good, sizeof(rec_pick_promax_good), false },
	{ "pick-promaxplus-refused", rec_pick_promaxplus_refused,
	  sizeof(rec_pick_promaxplus_refused), false },
	{ "sys-sparse", rec_sys_sparse, sizeof(rec_sys_sparse), false },
	{ "lost", rec_lost, sizeof(rec_lost), false },
	{ "jbm-lost", rec_jbm_lost, sizeof(rec_jbm_lost), false },
	{ "stall", rec_stall, sizeof(rec_stall), true },
	{ "stop-abort", rec_stop_abort, sizeof(rec_stop_abort), false },
};

/* s_rec's for the recording in the host's file */
#define REC_FILE ((int)ARRAY_SIZE(s_recs))

static osal_sem_t s_go;
/* The next replay unplugs the charger after the sink's first write */
static bool s_unplug, s_unplugged;
/* Held over every call into dfu, and over what the thread is to do next */
static osal_mutex_t s_lock;
static const struct dfu_sink *s_sink;
static int s_rec = -1;
static bool s_pull;
static uint32_t s_drop = UINT32_MAX;
/* The web page is there: the replays and the pulls are its. And whether the user has allowed it */
static volatile bool s_connected = true, s_trusted = true;
/* CLIENT_NEW while the client is one that nobody has allowed, kept over a restart: 0 at power-on */
#define CLIENT_NEW 0x6e657721u
static uint32_t s_client_kept __noinit;
/* The question whether a client may use the watch, under s_ask_lock. told: the program knows it */
static struct k_spinlock s_ask_lock;
static const struct link_client_ops *s_ask_ops;
static void *s_ask_user;
static struct {
	bool asked, told, answered, allow;
	uint32_t number;
	int64_t until;
} s_ask;
/* link_stop() called: as link_bt.c's, the web page cut off, none of its answers taken */
static bool s_stopped;
static uint8_t s_data[PAGE_MAX], s_spare[SPARE_MAX];
static const struct dfu_remote *s_remote;

/* The host's file, and where its next byte read is */
struct file {
	long fd;
	size_t at;
};

/* JBM's sink, its writes passed on: the first unplugs the charger if asked to */

static int u_prepare(const struct dfu_image *imgs, size_t n, void *user)
{
	return s_sink->prepare(imgs, n, user);
}

static int u_begin(uint8_t id, uint32_t size, void *user)
{
	return s_sink->begin(id, size, user);
}

static int u_write(uint8_t id, uint32_t off, const void *buf, size_t len, void *user)
{
	int rc = s_sink->write(id, off, buf, len, user);

	if (rc == 0 && !s_unplugged) {
		int pct = 0;
		bool plugged;

		s_unplugged = true;
		(void)power_battery(&pct, &plugged);
		LOG_INF("the charger unplugged, %u bytes in", (unsigned int)(off + len));
		(void)adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL,
						   sim_vbat_mv((uint8_t)pct, false));
		emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	}
	return rc;
}

static int u_read(uint8_t id, uint32_t off, void *buf, size_t len, void *user)
{
	return s_sink->read(id, off, buf, len, user);
}

static void u_progress(uint32_t done, uint32_t total, void *user)
{
	if (s_sink->progress)
		s_sink->progress(done, total, user);
}

static void u_end(int status, void *user)
{
	s_sink->end(status, user);
}

static struct dfu_sink s_unplug_sink = {
	.prepare = u_prepare,
	.begin = u_begin,
	.write = u_write,
	.read = u_read,
	.progress = u_progress,
	.end = u_end,
};

/* The file's bytes for dfu_replay_read() */
static int file_read(size_t off, void *buf, size_t len, void *user)
{
	struct file *f = user;

	/* The link's thread, with the watchdog's turn of its own: a package takes seconds */
	osal_wdog_feed();
	if (off != f->at && semihost_seek(f->fd, (long)off) != 0)
		return -EIO;
	f->at = off + len;
	return semihost_read(f->fd, buf, (long)len) == (long)len ? 0 : -EIO;
}

static int replay_file(char *why, size_t size)
{
	struct file f = { .fd = semihost_open("package.rec", SEMIHOST_OPEN_RB) };
	long len;
	int rc;

	if (f.fd < 0)
		return -ENOENT;
	len = semihost_flen(f.fd);
	rc = len < 0 ? -EIO :
		       dfu_replay_read(file_read, &f, (size_t)len, &s_unplug_sink, why, size);
	(void)semihost_close(f.fd);
	return rc;
}

static void replay(int i)
{
	const char *name = i == REC_FILE ? "file" : s_recs[i].name;
	const uint8_t *rec = i == REC_FILE ? NULL : s_recs[i].rec;
	size_t len = i == REC_FILE ? 0 : s_recs[i].len;
	char why[96] = "";
	bool held;
	int rc;

	LOG_INF("sending %s%s", name, s_unplug ? ", unplugging" : "");
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_unplugged = !s_unplug;
	s_unplug = false;
	if (s_sink != NULL)
		s_unplug_sink.user = s_sink->user;
	held = i != REC_FILE && s_recs[i].held;
	if (s_sink == NULL)
		rc = -ENODEV;
	else if (i == REC_FILE)
		rc = replay_file(why, sizeof(why));
	else if (held)
		rc = dfu_replay_held(rec, len, &s_unplug_sink, why, sizeof(why));
	else
		rc = dfu_replay(rec, len, &s_unplug_sink, why, sizeof(why));
	osal_mutex_unlock(s_lock);
	LOG_INF("sent %s (%d)%s%s", name, rc, why[0] ? ", " : "", why);
}

static void trust(bool trusted)
{
	s_trusted = trusted;
	s_client_kept = trusted ? 0 : CLIENT_NEW;
}

static void pull(void)
{
	const struct dfu_backup *b = backup_offered();
	uint32_t total, crc = 0, page;
	int rc = 0;

	if (b == NULL || b->page_size > PAGE_MAX || b->spare_size > SPARE_MAX) {
		LOG_INF("no backup is offered");
		return;
	}
	total = b->pages_per_block * b->blocks;
	if (!s_connected)
		LOG_INF("connected again");
	s_connected = true;
	trust(true);
	LOG_INF("backup from page 0 of %u", (unsigned int)total);
	for (page = 0; page < total; page++) {
		uint32_t blk = page / b->pages_per_block, pg = page % b->pages_per_block;

		if (page == s_drop) {
			s_drop = UINT32_MAX;
			s_connected = false;
			LOG_WRN("dropped at page %u", (unsigned int)page);
			return;
		}
		if (pg == 0 && b->is_bad(blk, b->user) < 0) {
			rc = -EIO;
			break;
		}
		rc = b->read_page(blk, pg, s_data, s_spare, b->user);
		if (rc < 0 && rc != -EBADMSG)
			break;
		rc = 0;
		crc = crc32_ieee_update(crc, s_data, b->page_size);
		/* Every block, and a millisecond for it: the screen can show it go */
		if (pg + 1 == b->pages_per_block) {
			if (b->progress)
				b->progress(page + 1, total, b->user);
			osal_sleep_ms(1);
			osal_wdog_feed();
		}
	}
	if (rc == 0)
		LOG_INF("backup read, pages 0 to %u, crc 0x%08x", (unsigned int)total,
			(unsigned int)crc);
	b->end(rc, b->user);
}

/* The program is told what there is to tell of the question. Returns how long it has left */
static uint32_t ask_step(void)
{
	bool begins = false, over = false, allowed = false;
	uint32_t number = 0, left = OSAL_WAIT_FOREVER;

	K_SPINLOCK(&s_ask_lock) {
		int64_t now = k_uptime_get();

		if (s_ask.asked) {
			begins = !s_ask.told;
			s_ask.told = true;
			number = s_ask.number;
			over = s_ask.answered || !s_connected || now >= s_ask.until;
			allowed = s_ask.answered && s_ask.allow && s_connected;
			s_ask.asked = !over;
			if (!over)
				left = (uint32_t)(s_ask.until - now);
		}
	}
	if (begins && s_ask_ops != NULL)
		s_ask_ops->ask(number, DFU_SESSION_PAGE, s_ask_user);
	if (over) {
		LOG_INF("%s", allowed ? "the client is allowed" : "the client is not allowed");
		/* The link ends the connection of one that is not */
		trust(allowed);
		s_connected = allowed;
		if (s_ask_ops != NULL)
			s_ask_ops->over(allowed, s_ask_user);
	}
	return left;
}

static void run(void *arg)
{
	ARG_UNUSED(arg);
	(void)osal_wdog_watch();
	for (;;) {
		uint32_t left = ask_step();
		int rec;
		bool do_pull;

		osal_wdog_idle();
		osal_sem_wait(s_go, left);
		osal_wdog_feed();
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		rec = s_rec;
		do_pull = s_pull;
		s_rec = -1;
		s_pull = false;
		osal_mutex_unlock(s_lock);
		if (rec >= 0)
			replay(rec);
		if (do_pull)
			pull();
	}
}

/* ---- the web page's log window */

/* The page's link for the log: its notifications put back together into whole messages */
#define LOG_MTU 244

static struct {
	uint8_t msg[DFU_LOG_CRASH_MAX + 64];
	size_t len, have;
	link_sim_log_fn out;
} s_log;

static int log_notify(const void *buf, size_t len, void *user)
{
	const uint8_t *p = buf;
	size_t n;

	ARG_UNUSED(user);
	if (len < 2 || p[0] != 1)
		return 0;
	if (p[1] == 0 || p[1] == 1) {
		if (len < 4)
			return 0;
		s_log.len = sys_get_le16(&p[2]);
		s_log.have = 0;
		p += 4;
		len -= 4;
	} else {
		p += 2;
		len -= 2;
	}
	n = MIN(len, sizeof(s_log.msg) - s_log.have);
	memcpy(&s_log.msg[s_log.have], p, n);
	s_log.have += n;
	if (s_log.have >= s_log.len && s_log.len >= 4) {
		s_log.out(sys_get_le16(s_log.msg), &s_log.msg[4],
			  MIN((size_t)sys_get_le16(&s_log.msg[2]), s_log.len - 4));
		s_log.len = 0;
	}
	return 0;
}

static const struct dfu_link s_log_link = { .send = log_notify, .mtu = LOG_MTU, .local = true };

/* A message of the page's, whole, in one write */
static void log_input(uint16_t id, const uint8_t *body, size_t len)
{
	uint8_t w[8 + DFU_SHELL_LINE] = { 1, 0 };

	sys_put_le16((uint16_t)(len + 4), &w[2]);
	sys_put_le16(id, &w[4]);
	sys_put_le16((uint16_t)len, &w[6]);
	memcpy(&w[8], body, len);
	dfu_rx_input(w, len + 8);
}

int link_sim_log(uint64_t from, link_sim_log_fn out)
{
	uint8_t sub[9] = { 1 };
	int rc;

	if (s_lock == NULL)
		return -ENODEV;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_log.out = out;
	s_log.len = 0;
	dfu_log_set(link_log());
	rc = s_sink ? dfu_rx_start(&s_log_link, s_sink) : -ENODEV;
	if (rc == 0) {
		sys_put_le64(from, &sub[1]);
		/* LOG_SUBSCRIBE, then what the log holds, till it has all gone */
		log_input(0x90, sub, sizeof(sub));
		while (dfu_log_poll() > 0)
			osal_wdog_feed();
		/* CRASH_GET */
		log_input(0x93, NULL, 0);
		dfu_rx_stop();
	}
	osal_mutex_unlock(s_lock);
	return rc;
}

int link_sim_shell(const char *line, link_sim_log_fn out)
{
	int rc;

	if (s_lock == NULL)
		return -ENODEV;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_log.out = out;
	s_log.len = 0;
	dfu_shell_set(janus_shell());
	rc = s_sink ? dfu_rx_start(&s_log_link, s_sink) : -ENODEV;
	if (rc == 0) {
		/* SHELL_RUN */
		log_input(0x95, (const uint8_t *)line, MIN(strlen(line), (size_t)DFU_SHELL_LINE));
		dfu_rx_stop();
	}
	osal_mutex_unlock(s_lock);
	return rc;
}

int link_sim_info(link_sim_log_fn out)
{
	int rc;

	if (s_lock == NULL)
		return -ENODEV;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_log.out = out;
	s_log.len = 0;
	rc = s_sink ? dfu_rx_start(&s_log_link, s_sink) : -ENODEV;
	if (rc == 0) {
		/* DEVICE_INFO, no model picked */
		log_input(0x88, NULL, 0);
		dfu_rx_stop();
	}
	osal_mutex_unlock(s_lock);
	return rc;
}

int link_start(const struct dfu_sink *sink)
{
	s_go = osal_sem_create(0, 1);
	s_lock = osal_mutex_create();
	if (s_go == NULL || s_lock == NULL ||
	    osal_thread_create("link", run, NULL, THREAD_SIZE, THREAD_PRIO) == NULL)
		return -ENOMEM;
	s_sink = sink;
	s_trusted = s_client_kept != CLIENT_NEW;
	LOG_INF("advertising");
	return 0;
}

void link_stop(enum link_next next)
{
	ARG_UNUSED(next);
	if (s_lock == NULL)
		return;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_sink = NULL;
	s_stopped = true;
	osal_mutex_unlock(s_lock);
}

int link_backup_offer(const struct dfu_backup *b)
{
	int rc;

	if (s_lock == NULL)
		return -ENOTCONN;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	rc = dfu_backup_offer(b);
	osal_mutex_unlock(s_lock);
	return rc;
}

void link_backup_decline(void)
{
	if (s_lock == NULL)
		return;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	dfu_backup_decline();
	osal_mutex_unlock(s_lock);
}

void link_remote(const struct dfu_remote *r)
{
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	dfu_remote_set(r);
	s_remote = r;
	osal_mutex_unlock(s_lock);
}

void link_sim_view(void)
{
	struct dfu_view v;

	if (s_lock == NULL) {
		LOG_INF("no view yet");
		return;
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (s_stopped) {
		osal_mutex_unlock(s_lock);
		LOG_INF("no view: the link is stopped");
		return;
	}
	if (s_remote == NULL) {
		osal_mutex_unlock(s_lock);
		LOG_INF("no view yet");
		return;
	}
	s_remote->view(&v, s_remote->user);
	osal_mutex_unlock(s_lock);
	LOG_INF("view %u screen %u battery %u flags 0x%02x percent %u blocks %u of %u why '%s'",
		(unsigned int)v.seq, v.screen, v.battery, v.flags, v.percent, v.done, v.total,
		v.why);
}

int link_sim_answer(unsigned int a, int screen)
{
	struct dfu_view v;
	int rc;

	if (s_lock == NULL) {
		LOG_INF("answer %u: %d", a, DFU_ERR_NOT_READY);
		return DFU_ERR_NOT_READY;
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	if (s_stopped) {
		osal_mutex_unlock(s_lock);
		LOG_INF("answer %u: the link is stopped", a);
		return DFU_ERR_NOT_READY;
	}
	if (s_remote != NULL && screen < 0) {
		s_remote->view(&v, s_remote->user);
		screen = v.screen;
	}
	rc = s_remote ? s_remote->answer((uint8_t)a, (uint8_t)screen, s_remote->user) :
			DFU_ERR_NOT_READY;
	osal_mutex_unlock(s_lock);
	LOG_INF("answer %u: %d", a, rc);
	return rc;
}

int link_sim_send(const char *name)
{
	const char *sp = strchr(name, ' ');
	size_t len = sp ? (size_t)(sp - name) : strlen(name);

	if (s_lock == NULL) {
		LOG_INF("no link to send %s over", name);
		return -1;
	}
	for (size_t i = 0; i <= ARRAY_SIZE(s_recs); i++) {
		const char *rec = i == REC_FILE ? "file" : s_recs[i].name;

		if (strlen(rec) != len || strncmp(rec, name, len) != 0)
			continue;
		osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
		s_rec = (int)i;
		s_unplug = sp != NULL && !strcmp(sp + 1, "unplug");
		osal_mutex_unlock(s_lock);
		osal_sem_post(s_go);
		return 0;
	}
	LOG_INF("no recording %s", name);
	return -1;
}

void link_sim_connect(bool connected)
{
	s_connected = connected;
	if (connected)
		trust(true);
	LOG_INF("the web page %s", connected ? "connected" : "gone");
	if (s_go != NULL)
		osal_sem_post(s_go);
}

void link_client_set(const struct link_client_ops *ops, void *user)
{
	s_ask_ops = ops;
	s_ask_user = user;
}

bool link_client_trusted(void)
{
	return s_connected && s_trusted;
}

bool link_client_reply(uint32_t number, bool allow)
{
	bool taken = false;

	K_SPINLOCK(&s_ask_lock) {
		taken = s_ask.asked && !s_ask.answered && s_ask.number == number;
		if (taken) {
			s_ask.answered = true;
			s_ask.allow = allow;
		}
	}
	if (taken)
		osal_sem_post(s_go);
	return taken;
}

void link_sim_client(void)
{
	trust(false);
	s_connected = true;
	LOG_INF("a client connected that nobody has allowed");
}

int link_sim_ask(uint32_t number)
{
	if (s_go == NULL)
		return -ENODEV;
	link_sim_client();
	K_SPINLOCK(&s_ask_lock) {
		s_ask.asked = true;
		s_ask.told = false;
		s_ask.answered = false;
		s_ask.number = number;
		s_ask.until = k_uptime_get() + LINK_CLIENT_MS;
	}
	LOG_INF("a client asks to be let in");
	osal_sem_post(s_go);
	return 0;
}

void link_sim_pull(uint32_t drop)
{
	if (s_lock == NULL) {
		LOG_INF("no link to pull the backup over");
		return;
	}
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_pull = true;
	s_drop = drop;
	osal_mutex_unlock(s_lock);
	osal_sem_post(s_go);
}
