// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Which pictures the player has (cover.h). What there should be follows from the track and from
 * phone/cover; one job at a time makes it. The pictures there are stay until the next ones are
 * complete, so nothing flickers from one track to the next. A track whose cover does not come has
 * the note after a while, and the cover as soon as it does come.
 *
 * The thread says that it is done by music/art, a topic like any other of the surface's. Until then
 * the set of pictures it was given is its own. Nobody gives a job up: its end comes also after the
 * surface has been left, and the pictures go then.
 */
#include "cover.h"

#include "art.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "gui/gui.h"
#include "gui/picture.h"
#include "osal/log.h"
#include "osal/osal.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* Below everything that anybody waits for, the reading of files among it */
#define WORKER_PRIO  23
#define WORKER_STACK 4096

/* The number of the job that has ended last, and how, a dc_status */
struct made {
	uint32_t job;
	int32_t status;
};

static const struct dc_field made_fields[] = {
	DC_FIELD(struct made, job, DC_U32),
	DC_FIELD(struct made, status, DC_S32),
};

DC_STATE_DEFINE(music_art, "music/art", struct made, made_fields);

static struct art s_sets[2];
/* The set on the page, NULL for none, and what it is of */
static struct art *s_shown;
static uint32_t s_shown_id;
/* What is being made, the thread's until it has said so: a set of a cover, or of the note for 0.
 * Without one art is NULL */
static struct {
	uint32_t number, id, size;
	struct art *art;
	int32_t w, h;
} s_job;
static osal_work_t s_work;
static bool s_entered, s_track, s_lit;
static uint32_t s_id;
/* A cover that is no picture, and the track's if it has had its time */
static uint32_t s_bad, s_missing;
static lv_timer_t *s_wait;
static dc_sub_t s_covers, s_ends;

/* ---------------------------------------------------------------- the thread */

static int read_cover(uint8_t *to, uint32_t id, uint32_t size)
{
	struct dc_phone_cover_at at = { .id = id };

	while (at.offset < size) {
		size_t len = 0;
		int rc = dc_query(&dc_phone_cover_read, &at, sizeof(at), to + at.offset,
				  size - at.offset, &len);

		if (rc != DC_OK || len == 0)
			return rc != DC_OK ? rc : DC_ENODATA;
		at.offset += (uint32_t)len;
	}
	return DC_OK;
}

/* DC_ENODATA if the phone has sent another cover by now, DC_EINVAL for one that is no picture */
static int make_cover(void)
{
	uint8_t *jpeg = osal_malloc(s_job.size);
	int rc = jpeg != NULL ? read_cover(jpeg, s_job.id, s_job.size) : DC_ENOMEM;

	if (rc == DC_OK && art_make(s_job.art, jpeg, s_job.size, s_job.w, s_job.h) != 0)
		rc = DC_EINVAL;
	osal_free(jpeg);
	return rc;
}

static void make(void *unused)
{
	struct made made = { .job = s_job.number };

	(void)unused;
	if (s_job.id != 0)
		made.status = make_cover();
	else
		made.status = art_note(s_job.art) == 0 ? DC_OK : DC_ENOMEM;
	dc_publish(&music_art, &made, sizeof(made));
}

/* ---------------------------------------------------------------- the page */

static void show(struct art *art, uint32_t id)
{
	struct art *before = s_shown;

	s_shown = art;
	s_shown_id = id;
	(void)gui_picture_set("music.cover", art != NULL ? &art->cover : NULL);
	(void)gui_picture_set("music.ground",
			      art != NULL && art->ground.data != NULL ? &art->ground : NULL);
	if (before != NULL)
		art_free(before);
}

static void stop_waiting(void)
{
	if (s_wait != NULL)
		lv_timer_delete(s_wait);
	s_wait = NULL;
}

/* The cover the watch has. DC_ENODATA for that one is not that there is another by now */
static uint32_t held(void)
{
	struct dc_phone_cover cover = { 0 };

	(void)dc_read(&dc_phone_cover, &cover, sizeof(cover));
	return cover.id;
}

static void update(void);

static void on_made(const struct dc_topic *topic, const void *data, void *user)
{
	const struct made *made = data;
	struct art *art = s_job.art;
	uint32_t id = s_job.id;
	/* Of the track there is now, whose cover may have come while the note was drawn */
	bool fits = id == s_id || (id == 0 && (s_id == s_bad || s_id == s_missing));

	(void)topic;
	(void)user;
	if (art == NULL || made->job != s_job.number)
		return;
	s_job.art = NULL;
	if (made->status == DC_OK && s_entered && s_track && fits) {
		show(art, id);
	} else if (made->status == DC_OK) {
		art_free(art);
	} else if (made->status != DC_ENODATA || held() == id) {
		LOG_WRN("music: no picture of cover %u: %d", (unsigned int)id, (int)made->status);
		s_bad = id;
		/* Without the memory for a note there is nothing in its place */
		if (id == 0)
			return;
	}
	update();
}

/* The thread and its end of a job, both kept for good once there has been a visit */
static bool start_thread(void)
{
	static osal_workq_t queue;

	if (queue == NULL)
		queue = osal_workq_create("music", WORKER_STACK, WORKER_PRIO);
	if (queue != NULL && s_work == NULL)
		s_work = osal_work_create(queue, make, NULL);
	if (s_work != NULL && s_ends == NULL)
		s_ends = dc_subscribe(&music_art, gui_dc_exec(), on_made, NULL);
	return s_work != NULL && s_ends != NULL;
}

static void start(uint32_t id, uint32_t size)
{
	lv_display_t *display = lv_display_get_default();

	s_job.number++;
	s_job.id = id;
	s_job.size = size;
	s_job.art = &s_sets[s_shown == &s_sets[0]];
	s_job.w = lv_display_get_horizontal_resolution(display);
	s_job.h = lv_display_get_vertical_resolution(display);
	if (osal_work_submit(s_work) != OSAL_OK)
		s_job.art = NULL;
}

static void waited(lv_timer_t *timer)
{
	(void)timer;
	s_wait = NULL;
	s_missing = s_id;
	update();
}

/* Have what there should be made, if it is not there and nothing is being made */
static void update(void)
{
	struct dc_phone_cover cover = { 0 };
	bool note;

	if (!s_entered || !s_track) {
		stop_waiting();
		show(NULL, 0);
		return;
	}
	if (s_job.art != NULL)
		return;
	(void)dc_read(&dc_phone_cover, &cover, sizeof(cover));
	if (s_id != 0 && s_id != s_bad && cover.id == s_id) {
		stop_waiting();
		if (s_shown == NULL || s_shown_id != s_id)
			start(s_id, cover.size);
		return;
	}
	note = s_id == 0 || s_id == s_bad || s_id == s_missing;
	if (note) {
		stop_waiting();
		if (s_shown == NULL || s_shown_id != 0)
			start(0, 0);
	} else if (s_wait == NULL && s_lit) {
		s_wait = lv_timer_create(waited, COVER_WAIT_MS, NULL);
		if (s_wait != NULL)
			lv_timer_set_repeat_count(s_wait, 1);
	}
}

static void on_cover(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	update();
}

void cover_track(bool track, uint32_t id)
{
	if (track == s_track && id == s_id)
		return;
	/* Another one has its own time to come, and so has one that comes again */
	stop_waiting();
	s_missing = 0;
	s_track = track;
	s_id = id;
	update();
}

void cover_lit(bool lit)
{
	s_lit = lit;
	if (!lit)
		stop_waiting();
	update();
}

int cover_enter(void)
{
	if (!start_thread())
		return -1;
	s_covers = dc_subscribe(&dc_phone_cover, gui_dc_exec(), on_cover, NULL);
	if (s_covers == NULL)
		return -1;
	s_entered = true;
	s_track = false;
	s_lit = false;
	s_id = 0;
	s_bad = 0;
	s_missing = 0;
	return 0;
}

void cover_leave(void)
{
	dc_unsubscribe(s_covers);
	s_covers = NULL;
	s_entered = false;
	update();
}
