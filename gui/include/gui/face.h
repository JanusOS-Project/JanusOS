/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The watch face engine: the face in use, built where the window management wants it.
 *
 * A face is a package in /sys/faces/<name>/: face.txt (options, data slots, how the things in
 * them look), face.xml (the face itself) and lang/ (its own words). The face in use is the one
 * last put on, or CONFIG_JANUS_FACE_DEFAULT when there is none or it does not load. Its options
 * reach face.xml as the subjects face.opt0 to face.opt3; its data slots are shown by the
 * elements Complication, Ring and Bar. Other faces may be built live beside it, for the
 * picker, each with its own options and slots.
 *
 * The engine keeps which face is in use, and each face's options and slots once they are
 * changed, itself, in the storage subsystem: what a face was set to stays with it while other
 * faces are in use, and over a restart. It publishes the face in use as face/watchface and
 * handles face/watchface_set (datacenter/topics/face.h).
 *
 * When to build a face, and what to do when it changes, is the window management's: the gui
 * does not know it. Only the initial settings load runs before the gui thread.
 */
#ifndef GUI_FACE_H
#define GUI_FACE_H

#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Load settings once on the boot thread before starting the GUI.
 * Wait up to CONFIG_JANUS_FACE_LOAD_WAIT_MS for storage. No LVGL calls.
 * @return 0 on success, -1 if the engine will start with defaults.
 */
int gui_face_prepare_settings(void);

/** @brief Recompute the current second before the first frame after a blank. GUI thread only. */
void gui_face_refresh_clock(void);

/**
 * @brief Start the engine, register Complication, Ring and Bar, and handle
 * face/watchface_set. Once, after gui_init(), before the first face is built.
 *
 * What is not read back in time is not used: the default face is, at its defaults.
 *
 * @retval 0 Started.
 * @retval -1 Memory ran out, or face/watchface_set has another handler.
 */
int gui_face_init(void);

/**
 * @brief Stage the selected face and its fallback before creating the root.
 * @return True when both requests have finished, including load errors.
 */
bool gui_face_boot_ready(void);

/** @brief Release both boot requests after root creation or cancellation. */
void gui_face_boot_release(void);

/**
 * @brief Build the face in use under parent.
 *
 * The first call reads its face.txt and registers its face.xml; later ones only build it. If
 * the face in use does not load or build, the default face is built instead.
 * A face builds whole or not at all, as gui_page_create() does.
 *
 * @param parent Where to build it.
 * @return The face; NULL if not even the default face builds.
 */
lv_obj_t *gui_face_create(lv_obj_t *parent);

/** A private full-size view of the current face for a transition. Start with
 * a NULL request. Repeat until the host is ready (1) or unavailable (-1).
 * Release the request after capture, on error or when interrupted. */
struct gui_face_sample;
/**
 * @brief Prepare an offscreen view of the current face for capture.
 * @param request Start with NULL and repeat with the same request.
 * @param host Receives the completed host.
 * @return Zero to continue, 1 on completion or -1 on failure.
 */
int gui_face_sample_step(struct gui_face_sample **request, lv_obj_t **host);
/**
 * @brief Release a completed, interrupted or failed face sample.
 * @param request Sample request, cleared on return.
 */
void gui_face_sample_release(struct gui_face_sample **request);

/**
 * @brief Delete a face gui_face_create() built.
 *
 * @param face The face.
 */
void gui_face_delete(lv_obj_t *face);

/**
 * @brief Be told when the face in use changes.
 *
 * Another face was put on, by gui_face_put_on() or face/watchface_set: cb deletes the faces built
 * so far and builds the new one. The old face's package is let go once the last face built from it
 * is deleted. One cb; a later call replaces it, NULL removes it.
 *
 * @param cb Called on the gui thread, outside any LVGL event.
 * @param user Passed to cb.
 */
void gui_face_on_change(void (*cb)(void *user), void *user);

/**
 * @brief Put another face on now, and keep it as the face in use.
 *
 * For the picker: the face is registered, or used as it is if it is registered already, ahead
 * by gui_face_prepare() or for a face built live, and the callback of gui_face_on_change()
 * builds it before this returns. face/watchface is published with it. It may be called from an
 * LVGL event of anything but the faces built.
 *
 * @param name The face's package name.
 * @retval 0  It is the face in use, now or already.
 * @retval -1 It does not load, no component is free for it, or no face has been built yet; the
 *            face in use stays.
 */
int gui_face_put_on(const char *name);

/**
 * @brief Register a face ahead, for gui_face_put_on() and gui_face_preview() to find ready.
 *
 * Registering a face, reading its face.xml and opening its fonts, is the slow part of putting it
 * on; the picker does it while the face is in its middle, so that a tap puts it on at once, and
 * its picture warms the fonts the face will use. One face at a time: another call replaces it.
 *
 * @param name The face's package name, or NULL to let go of the one registered ahead.
 * @retval 0  Registered, or nothing to do: it is the face in use, or registered already.
 * @retval -1 It does not load, no component is free for it, or no face has been built yet.
 */
int gui_face_prepare(const char *name);

/**
 * @brief The name of the face in use, its package's: "modular".
 *
 * @return The name; "" before the first gui_face_create().
 */
const char *gui_face_current(void);

/** A face that can be put on: one of /sys/faces/ whose face.txt reads. */
struct gui_face_info {
	/** Its package's name, which face/watchface.name holds: "modular". */
	char name[24];
	/** Its name in the language in use: face.txt's name.<language>, else its name. */
	char title[48];
};

/**
 * @brief Advance asynchronous loading of the watch face catalog from S:faces.
 *
 * Stages the merged /user and /sys directory listing and each package's face.txt
 * on the resource worker, publishing the sorted list atomically once complete.
 * Reloads when the active language or resource revision changes. On allocation
 * failure, keeps the previously published list and retries on a later call.
 *
 * @return -1 while waiting for staged results, a worker slot, or another GUI turn.
 *         Otherwise the number of usable faces currently in memory.
 */
int gui_faces_load(void);

/** @brief Cancel an in-flight catalog load and release its preload leases. */
void gui_faces_load_cancel(void);

/**
 * @brief Advance incremental validation of previously unseen faces without displaying them.
 *
 * Advances gui_faces_load() first when the catalog is not yet loaded, then stages
 * each untried face's face.xml and advances one loader step per call on a detached
 * off-screen parent. Never alters the visible face's language context, clock or subjects.
 * @return -1 while waiting for the catalog, a staged document, or another build step.
 *         Otherwise the number judged in this pass.
 */
int gui_face_check(void);

/**
 * @brief Abort any in-progress validation build and release its component,
 *        catalog and stage leases.
 */
void gui_face_check_cancel(void);

/**
 * @brief List the cached faces in S:faces, by face.txt's order, lowest first, then by name.
 *
 * Non-blocking: reads only from the in-memory catalog populated by gui_faces_load().
 * Returns 0 if the catalog has not been loaded yet.
 * Faces whose face.txt is missing or wrong are left out, and those found by gui_face_check(), or
 * by being put on, not to build; one whose face.xml does not build but was not tried is not.
 *
 * @param out Where to write them; NULL to count them only.
 * @param max How many fit in @p out; ignored if @p out is NULL.
 * @return How many were written, or with @p out NULL how many there are (0 if not loaded).
 */
size_t gui_faces(struct gui_face_info *out, size_t max);

/**
 * @brief Shrink an RGB565 face snapshot.
 * @param src Source snapshot.
 * @param w Thumbnail width in pixels.
 * @param h Thumbnail height in pixels.
 * @return New buffer owned by the caller or NULL on failure.
 */
lv_draw_buf_t *gui_face_thumbnail(const lv_draw_buf_t *src, int32_t w, int32_t h);

/**
 * @brief A still picture of a face, w by h.
 *
 * The face is built incrementally across GUI turns at the size of the screen with the data as it
 * is now and its own options and slots, then drawn once and shrunk: only one picture of the
 * screen's size is held at a time, and only while it is made. Deleting the returned image cancels
 * any pending render. Another face is left registered ahead once drawn, as by gui_face_prepare().
 *
 * @param parent Where to put the picture.
 * @param name   The face's package name.
 * @param w      Its width.
 * @param h      Its height.
 * @return An image of w by h, populated when ready and its picture freed with it; left with no
 *         picture if the face did not build or no component is free for it. NULL if there is no
 *         such face, its face.txt is wrong, or memory ran out.
 */
lv_obj_t *gui_face_preview(lv_obj_t *parent, const char *name, int32_t w, int32_t h);

/**
 * @brief A face, live and small: an image filling the content of @p box, showing the face
 *        built at the size of the screen and scaled to it.
 *
 * Its time goes on, and its data follow. The face is drawn into the image's picture, off any
 * screen, and only what changes in it is drawn again, as LVGL draws a screen: moving @p box or what
 * holds it moves the picture and draws no face. The face is built now and drawn whole later,
 * when that display refreshes, as the screen's does, on a later turn of the gui: the image is
 * hidden till then. Each time the picture is drawn, the first time too, the image gets
 * LV_EVENT_REFRESH. Nothing in it takes a finger: a press is @p box's. Its corners are rounded
 * as @p box's content is, round the same centres as @p box's corners, its border and padding
 * further in, black beyond them, drawn into the picture: @p box need not clip its corners, which
 * would draw them through a layer of their own on every frame it moves. Being opaque there, the
 * image covers what @p box draws under its children at its corners, such as an outline; a frame
 * round it is a border drawn after them (border_post).
 *
 * The face in use is as gui_face_create() builds it; another face is registered if it is not
 * yet, and shows its own options and slots. It goes with the image, deleted
 * with @p box or by lv_obj_delete(); its package is let go of once nothing else holds it.
 *
 * @param box  Where to put it.
 * @param name The face's package name; NULL for the face in use.
 * @return The image; NULL if the face does not load or build, no component is free for it, or
 *         memory ran out.
 */
lv_obj_t *gui_face_live(lv_obj_t *box, const char *name);

/**
 * @brief Build a live preview on successive GUI turns.
 * @param box Parent of the live image.
 * @param name Staged package name or NULL for the current face.
 * @param image Initially NULL. Delete the image on cancellation or error.
 * @return Zero to continue, 1 on success or -1 on failure.
 */
int gui_face_live_step(lv_obj_t *box, const char *name, lv_obj_t **image);

/**
 * @brief Stop a face gui_face_live() shows: the face is let go of, and the image keeps its last
 *        picture, as still as one of gui_face_preview(), until it is deleted.
 *
 * @param live The image gui_face_live() returned; anything else is left as it is.
 */
void gui_face_still(lv_obj_t *live);

#ifdef __cplusplus
}
#endif

#endif /* GUI_FACE_H */
