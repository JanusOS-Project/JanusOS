/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The system page "face": the watch face on the root layer.
 *
 * A system page, no app's: the gui's watch face engine builds the face in use into it. On the
 * gui thread.
 */
#ifndef WM_FACE_H
#define WM_FACE_H

#include "wm/page_manager.h"

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The watch face, for a cell of the root: ROOT_SYS(&face_page). */
extern const struct pm_sys_page face_page;

/**
 * @brief Start the watch face engine, and build a new face in the face page whenever another
 *        is put on. Once, after gui_init() and before the root starts.
 *
 * The caller stages the initial face before navigation builds the root.
 *
 * @retval 0 Started.
 * @retval -1 Memory ran out.
 */
int face_init(void);

/**
 * @brief Validate unused faces on idle GUI turns after the first frame.
 * @param enable Start idle validation or cancel it for a visible picker.
 */
void face_check_background(bool enable);

/**
 * @brief Tell the face page's box, while the root has it built.
 *
 * @return The box, or NULL if the face page is not built.
 */
lv_obj_t *face_host(void);

/**
 * @brief Open the face picker: build it beside the face page, put its layer, "picker", on top,
 *        and zoom a picture of the face page down onto the card of the face in use.
 *
 * Its layer has no gestures: a drag, from an edge or not, scrolls the strip. Tapping the card in
 * the middle puts that face on (gui_face_put_on(), which keeps it) and zooms a picture of it up
 * to the whole screen, where the face page shows it; tapping the face in use zooms it back the
 * same way.
 *
 * @retval 0  Opening.
 * @retval -1 It is open already, the face page is not built, or the picker does not build.
 */
int picker_open(void);
/**
 * @brief Predict a picker opening from the hold gesture.
 * @param active Begin preparing the picker or discard the uncommitted work.
 */
void picker_hint(bool active);

/**
 * @brief Close the face picker at once, without a zoom: delete it and take its layer off.
 *        Nothing if it is not open.
 */
void picker_close(void);

/**
 * @brief Give up pictures of faces kept for the next time the picker opens, the oldest first,
 *        while memory is short. For the GUI's loop.
 */
void picker_trim(void);

#ifdef __cplusplus
}
#endif

#endif /* WM_FACE_H */
