/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Where the time of the user interface goes: durations by stage, from the file read to the
 *        panel.
 *
 * With CONFIG_JANUS_GUI_PROFILE the instrumented sites record here, into fixed memory: totals by
 * stage since the last reset, and the last 256 samples. Without it the calls those sites make are
 * empty, and the ones that read are not there. Recording is safe from any thread and from
 * interrupts; the input functions say whose they are.
 *
 * Durations are inclusive: a stage may contain others, so never add nested spans.
 */
#ifndef TRACE_UI_H
#define TRACE_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The stages, each with what a sample's duration spans and what its value counts. */
enum ui_stage {
	/** A read of S: on the calling thread; bytes read. */
	UI_IO,
	/** An XML file parsed on the file worker; 1 if it is valid. */
	UI_XML,
	/** Objects built from a parsed file, whole or one step of it; 1 if that completed them. */
	UI_CREATE,
	/** A layout: asked for with gui_layout(), 1, or LVGL's own before it renders a frame, 0. */
	UI_LAYOUT,
	/** An object captured in one go; the image's bytes, 0 on failure. */
	UI_SNAPSHOT,
	/** An image scaled or blended by the CPU, or a band of a scene composed; pixels drawn. */
	UI_CPU_SCALE,
	/** A frame rendered, from its start until LVGL is done with it; 1. */
	UI_RENDER,
	/** LVGL's flush callback; 1. */
	UI_FLUSH,
	/** LVGL waiting for the flush before to end; 1. */
	UI_WAIT,
	/** A write to the display; its bytes, 0 on failure. */
	UI_LCD,
	/** The last write of a frame, with the brightness set after it; 1. */
	UI_PRESENT,
	/** From the report of the first input a frame shows until the frame is rendered; 1. */
	UI_INPUT,
	/** The lookup of a page of a font file that the cache has; 1. */
	UI_CACHE_HIT,
	/** The lookup of one it has not, without the read that follows; 1. */
	UI_CACHE_MISS,
	/** The EPIC blitter: a band of a job given to it, its setup included; pixels. */
	UI_EPIC_SUBMIT,
	/** The CPU waiting for that band; pixels. */
	UI_EPIC_WAIT,
	/** The band copied from the blitter's memory to the image; pixels. */
	UI_EPIC_COPY,
	/** The whole band, from the start of its setup; pixels. */
	UI_EPIC_DONE,
	/** What a failed job had left, drawn by the CPU; pixels. */
	UI_EPIC_RETRY,
	/** No duration: a job left to the CPU as it would not gain; pixels. */
	UI_EPIC_SKIP,
	/** A scene's planes drawn into a layer; pixels, those drawn twice counted twice. */
	UI_COMPOSE,
	/** From one tearing effect (TE) edge of the panel to the next; 1. */
	UI_TE,
	/** A frame waiting for the TE edge it starts at; 1. */
	UI_TE_WAIT,
	/** Pixels on the panel's bus; bytes, 0 on failure. */
	UI_BUS,
	/** The start of a gui turn, input and the data center's callbacks; 1 if some wait yet. */
	UI_DISPATCH,
	/** A step of work queued with gui_schedule(); 1 if it is for visible content. */
	UI_DEFER,
	/** A gui turn that took longer than the refresh period; its ms. */
	UI_SLIP,
	/** A read by the file worker, at most 4096 bytes; bytes read. */
	UI_WORKER_IO,
	/** As UI_INPUT, until the frame has been written to the display; 1. */
	UI_INPUT_PRESENT,
	/** A band of an object captured in steps; its bytes at full size, 0 on failure. */
	UI_CAPTURE_BAND,
	/**
	 * From an input that asked for something, a finger lifted or a button pressed, until the
	 * first frame of the motion it started has been written to the display; 1.
	 */
	UI_RESPONSE,
	/** Work queued with gui_schedule(), from the request until its step runs; as #UI_DEFER. */
	UI_JOB_WAIT,
	/** The files of a page, from the request until the file worker begins with them; 1. */
	UI_PREPARE_WAIT,
	/** All the file worker does for a page; 1 if it is ready. */
	UI_PREPARE,
	/** The part of it that reads the font catalog and resolves the fonts; 1 if it did. */
	UI_RESOLVE,
	/** How many there are. */
	UI_STAGES
};

/** One recording. */
struct ui_sample {
	/** Its number, by which ui_trace_read() finds it. */
	uint32_t sequence;
	/** When it ended, on the clock given to ui_trace_init(), and how long it took, in us. */
	uint32_t tick, us;
	/** What the stage counts. */
	uint32_t value;
	enum ui_stage stage;
};

/** All recordings of a stage since the last reset. */
struct ui_total {
	/** The sums of their durations, in us, and of their values. */
	uint64_t us, value;
	/** How many, and the longest duration, in us. */
	uint32_t count, worst;
};

#ifdef CONFIG_JANUS_GUI_PROFILE
/**
 * @brief Set the clock and start over. Nothing is recorded before.
 *
 * Called before any producer starts. Both functions are called from any thread and from
 * interrupts.
 *
 * @param cycles The clock: a count that goes up and may wrap at 32 bits.
 * @param to_us  Turns a difference of two counts into us. NULL for either stops recording.
 */
void ui_trace_init(uint32_t (*cycles)(void), uint32_t (*to_us)(uint32_t));

/**
 * @brief Begin a span.
 *
 * @return The time, for ui_trace_end(); 0 while nothing is recorded.
 */
uint32_t ui_trace_begin(void);

/**
 * @brief Record a span that ends now.
 *
 * @param stage Its stage.
 * @param start When it began, from ui_trace_begin().
 * @param value What the stage counts.
 */
void ui_trace_end(enum ui_stage stage, uint32_t start, uint32_t value);

/**
 * @brief Record a span measured elsewhere, as one that ends now.
 *
 * @param stage Its stage.
 * @param us    How long it took, in us.
 * @param value What the stage counts.
 */
void ui_trace_record(enum ui_stage stage, uint32_t us, uint32_t value);

/**
 * @brief Tell a stage's name, for a report.
 *
 * @param stage The stage.
 * @return Its name in lower case, a constant, or NULL if it is none.
 */
const char *ui_trace_name(enum ui_stage stage);

/**
 * @brief Read a stage's totals.
 *
 * @param stage The stage.
 * @return A copy, all 0 if it is none.
 */
struct ui_total ui_trace_total(enum ui_stage stage);

/**
 * @brief Drop the samples, the totals, and an input that awaits its frame; samples count on.
 *
 * From any thread; an input the gui thread notes meanwhile may go too.
 */
void ui_trace_reset(void);

/**
 * @brief Read the times between frames written to the display, #UI_PRESENT to #UI_PRESENT.
 *
 * Read only after the measured interval has settled.
 *
 * @param samples  Set to the last of them, the oldest first, in us.
 * @param capacity How many fit.
 * @return How many were set, at most 128.
 */
unsigned ui_trace_present_gaps(uint32_t *samples, unsigned capacity);

/**
 * @brief Read the times between frames starting on the panel, each after its #UI_TE_WAIT.
 *
 * Unlike those of ui_trace_present_gaps() they do not depend on how much a frame redraws. Read only
 * after the measured interval has settled.
 *
 * @param samples  Set to the last of them, the oldest first, in us.
 * @param capacity How many fit.
 * @return How many were set, at most 128.
 */
unsigned ui_trace_scan_gaps(uint32_t *samples, unsigned capacity);

/**
 * @brief Tell the number the next sample will have.
 *
 * @return Its number; the 256 before it can be read, as far as they are since the last reset.
 */
uint32_t ui_trace_next(void);

/**
 * @brief Read a sample.
 *
 * @param sequence Its number.
 * @param sample   Set to it.
 * @return True if it was; false if it is overwritten, dropped or yet to come, or @p sample is
 *         NULL.
 */
bool ui_trace_read(uint32_t sequence, struct ui_sample *sample);

/**
 * @brief Note an input that a frame is to show.
 *
 * On the gui thread, as a pointer's point is taken from its queue or a button's event is handled.
 * Only the first since the last ui_trace_consume() counts.
 *
 * @param age_ms How long ago it was reported, in ms.
 */
void ui_trace_input(uint32_t age_ms);

/**
 * @brief Take the input noted, as the frame that shows it is rendered.
 *
 * On the gui thread.
 *
 * @param age_us Set to the time since it was reported, in us.
 * @return True if there was one; false, with nothing set, otherwise.
 */
bool ui_trace_consume(uint32_t *age_us);

/**
 * @brief Note an input that asks for something: a finger lifted, or a button pressed.
 *
 * On the gui thread. It takes the place of one noted before that led to no motion.
 *
 * @param age_ms How long ago it was reported, in ms.
 */
void ui_trace_ask(uint32_t age_ms);

/**
 * @brief Say that a motion starts, the answer to an input of the last 2 s.
 *
 * On the gui thread. The next frame that is whole shows it.
 */
void ui_trace_motion(void);

/** The inputs noted, copied for another thread, which must not access the gui's own. */
struct ui_input_stamp {
	/** When it was noted, on the clock, and how old it was then, in ms. */
	uint32_t tick, queued;
	/** The same of the input whose motion the frame is the first of. */
	uint32_t asked, asked_age;
	/** Whether there was one, and whether the frame is the first of a motion asked for. */
	bool valid, answers;
};

/**
 * @brief Copy the inputs noted into a display submission.
 *
 * On the gui thread, before the frame is done and ui_trace_consume() takes the input.
 *
 * @param last Whether the submission completes its frame, which then takes the answer.
 * @return The copy.
 */
struct ui_input_stamp ui_trace_stamp(bool last);

/**
 * @brief Record #UI_INPUT_PRESENT and #UI_RESPONSE, as the frame has been written to the display.
 *
 * @param stamp The copy the frame came with; ignored if there was no input.
 */
void ui_trace_presented(struct ui_input_stamp stamp);

/** How evenly frames followed one another, and how long the answers took. */
struct ui_pace {
	/** The times between frames looked at, the last 128 at most, without pauses over 100 ms. */
	unsigned gaps;
	/** Their median, 95th percentile and longest, in us. */
	uint32_t median, p95, longest;
	/** The panel's scan, in us, and the scans among those times that got no new frame. */
	uint32_t scan;
	unsigned skipped;
	/** The answers since the last reset, and the median and p95 of the last 32, in us. */
	unsigned answers;
	uint32_t answer_median, answer_p95, answer_longest;
};

/**
 * @brief Work out the pace of the frames written since the last reset, from any thread.
 *
 * @param out Set to it.
 */
void ui_trace_pace(struct ui_pace *out);

/**
 * @brief Answer a read-only request, from thread context (docs/architecture/performance.md).
 *
 * @param line A command, "perf" and what follows it, NUL-terminated.
 * @param out  The answer, NUL-terminated.
 * @param size Its size, the NUL included.
 * @return Bytes without the NUL, or -EINVAL for no such command, -ERANGE for a sample that is
 *         gone or yet to come, -ENOSPC when not even one line fits.
 */
int ui_trace_report(const char *line, char *out, size_t size);
#else
static inline uint32_t ui_trace_begin(void)
{
	return 0;
}
static inline void ui_trace_end(enum ui_stage stage, uint32_t start, uint32_t value)
{
	(void)stage;
	(void)start;
	(void)value;
}
static inline void ui_trace_input(uint32_t age_ms)
{
	(void)age_ms;
}
static inline void ui_trace_ask(uint32_t age_ms)
{
	(void)age_ms;
}
static inline void ui_trace_motion(void)
{
}
#endif
#endif
