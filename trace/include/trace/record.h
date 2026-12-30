/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The recorder's intake: movement, touches and screen changes as they happen, packed into
 * pages (docs/architecture/motion-recording.md, "Recording").
 *
 * With CONFIG_JANUS_RECORD whoever sees one of them says so here. Nothing is kept until
 * record_begin(). The pages wait in RAM for the service that stores them (services/record).
 *
 * Telling never allocates, blocks, logs or waits for the flash. What finds no room is counted and
 * dropped. It may be called from any thread and from interrupts. Without the option the calls of
 * the layers above are empty.
 */
#ifndef TRACE_RECORD_H
#define TRACE_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Why the panel was switched. */
enum record_why {
	/** Not told, such as at the start. */
	RECORD_WHY_OTHER,
	/** The crown's key. */
	RECORD_WHY_CROWN,
	/** The lower key. */
	RECORD_WHY_LOWER,
	/** A finger on the dark panel. */
	RECORD_WHY_TOUCH,
	/** The wrist: raised for on, lowered for off. */
	RECORD_WHY_WRIST,
	/** On because something asked for it, such as a notification. */
	RECORD_WHY_ASKED,
	/** Off as nobody touched the watch for as long as the display settings say. */
	RECORD_WHY_TIMEOUT,
};

/** The physical keys. */
enum record_key {
	RECORD_KEY_CROWN = 1,
	RECORD_KEY_LOWER,
};

#ifdef CONFIG_JANUS_RECORD
/** The bytes of a page, a page of the NAND. */
#define RECORD_PAGE 2048U
/** A page's first word, "JREC" as bytes. */
#define RECORD_MAGIC 0x4345524aU
/** The format of a page. */
#define RECORD_VERSION 1U

/** @name What is special about a page: struct record_page's flags
 *  @{ */
/** The recording was started with this page: by a command, or by a start of the watch. */
#define RECORD_FIRST 1U
/** It was stopped by a command, and does not go on by itself. */
#define RECORD_ENDED 2U
/** There is no room behind this page. */
#define RECORD_FULL 4U
/** @} */

/** A page of a recording, readable without any other. Little-endian. */
struct record_page {
	uint32_t magic;
	uint8_t version, flags;
	/** Bytes of @c body in use; the rest are 0xff. */
	uint16_t used;
	/** Counts the starts of the watch and of the command, from 1. */
	uint32_t session;
	/** Counts the pages of all sessions, from 1. */
	uint32_t number;
	/** osal_time_ms() as the page was begun. */
	uint32_t ms;
	/** Blocks of samples and marks dropped so far in this session. */
	uint32_t lost;
	uint32_t reserved;
	/** The CRC-32 of the page without this word. */
	uint32_t crc;
	/**
	 * One record after another. A byte below 0x80 is a mark (enum record_mark), one byte with
	 * the length of its data, the time in ms and the data follow. From 0x80 on it is a block of
	 * samples: 0x80, how it follows the last block (enum record_join) times 32, and the number
	 * of samples less one. Unless it is #RECORD_NEXT, 4 bytes with the time of its first
	 * sample and that sample as x, y, z of 16 bits follow. Then 2 bytes with the widths of the
	 * differences, 5 bits for each axis from x on, and the differences of each other sample
	 * from the one before it, x, y, z, in two's complement modulo 2^16, the lowest bit first,
	 * filled up to a byte.
	 */
	uint8_t body[RECORD_PAGE - 32];
};

/** How a block of samples follows the one before it. */
enum record_join {
	/** One period after it, in the same page. */
	RECORD_NEXT,
	/** The collector's boundary: samples were lost, or are the first. */
	RECORD_RESET,
	/** The collector's boundary: the sensor was parked. */
	RECORD_RESUME,
	/** The same stream, its time told again: in a new page, or as the collector corrected. */
	RECORD_AGAIN,
};

/** The samples of a block at most. */
#define RECORD_BLOCK 32U

/** What a mark says; its data is given with each, little-endian. */
enum record_mark {
	/** A session begins: the version of the firmware, as text. */
	RECORD_START = 1,
	/** The wall clock: u32 seconds since 1970, i16 local time minus UTC in minutes. */
	RECORD_CLOCK,
	/** The panel: u8 1 for on, u8 enum record_why. */
	RECORD_PANEL,
	/** The finger: u8 1 while it touches, i16 x, i16 y. Told when any of them changes. */
	RECORD_TOUCH,
	/** The crown turned: i16 steps, i16 phases. */
	RECORD_CROWN,
	/** A key: u8 enum record_key, u8 1 for down. */
	RECORD_KEY,
	/** The battery: u8 percent, u8 enum dc_charge, u16 mV. */
	RECORD_BATTERY,
	/** What the movement gave: u8 enum outcome_kind, u8 0, u16 value, u32 extra. */
	RECORD_OUTCOME,
	/** A session ends by a command. */
	RECORD_STOP,
};

/** The data of a mark at most. */
#define RECORD_MARK_MAX 32U

/**
 * @brief Forget everything and keep what is told from now on.
 *
 * @param ring True to keep the newest pages, over the oldest; false to drop what finds no room.
 * @param ready Called after a page was finished, and as the finger leaves the glass with pages
 *              waiting, on the thread that told it: record_oldest() may have a page. NULL for none.
 */
void record_begin(bool ring, void (*ready)(void));

/** @brief Keep nothing more. The page begun is finished. */
void record_end(void);

/** @brief Finish the page begun, if it holds anything, though it is not full. */
void record_flush(void);

/**
 * @brief Whether anything is kept.
 *
 * @return true from record_begin() to record_end().
 */
bool record_on(void);

/**
 * @brief Tell samples of the wrist's movement, a period of 20 ms apart.
 *
 * @param mg    x, y, z of each, in mg.
 * @param count How many.
 * @param first The time of the first.
 * @param join  How they follow the last ones, #RECORD_NEXT for one period after them.
 */
void record_motion(const int16_t *mg, unsigned count, uint32_t first, enum record_join join);

/**
 * @brief Tell anything else.
 *
 * @param mark What.
 * @param ms   When.
 * @param data Its data, little-endian.
 * @param size At most #RECORD_MARK_MAX.
 */
void record_mark(enum record_mark mark, uint32_t ms, const void *data, size_t size);

/**
 * @brief A point of the finger, on the thread that reads the panel.
 *
 * @param x       Where, in pixels.
 * @param y       Where, in pixels.
 * @param pressed Whether it touches; if not, x and y are where it left.
 */
void record_touch(int32_t x, int32_t y, bool pressed);

/**
 * @brief The crown turned, as its encoder says, also while the panel is dark; all 0 is nothing.
 *
 * @param steps  Detents.
 * @param phases The encoder's, finer than detents.
 */
void record_crown(int steps, int phases);

/**
 * @brief A physical key went down or up.
 *
 * @param key  Which.
 * @param down Whether it is pressed.
 */
void record_key(enum record_key key, bool down);

/**
 * @brief Why the panel is about to be switched; the first reason until it is counts.
 *
 * @param why The reason.
 */
void record_why(enum record_why why);

/**
 * @brief The panel is on or off from now on.
 *
 * @param on Which.
 */
void record_panel(bool on);

/** How many pages there are. */
struct record_counts {
	/** Pages finished since record_begin(), and how many of them are gone. */
	uint32_t end, first;
	uint32_t lost;
};

/**
 * @brief How the pages stand.
 *
 * @param c Set to it.
 */
void record_counts(struct record_counts *c);

/**
 * @brief The oldest page waiting, for the one thread that stores them.
 *
 * It stays until record_stored(), and that thread may fill in what the header lacks: session,
 * number, flags and crc. Only without @c ring.
 *
 * @param all False to have none while the finger is on the glass, unless half of the room is used.
 * @return NULL if none waits.
 */
struct record_page *record_oldest(bool all);

/** @brief The page record_oldest() gave is stored. */
void record_stored(void);

/**
 * @brief Copy a finished page that is still there.
 *
 * @param n    Its number, counted from 0 at record_begin().
 * @param page Where to.
 * @return false if it is not there.
 */
bool record_copy(uint32_t n, struct record_page *page);
#else
static inline void record_touch(int32_t x, int32_t y, bool pressed)
{
	(void)x;
	(void)y;
	(void)pressed;
}
static inline void record_crown(int steps, int phases)
{
	(void)steps;
	(void)phases;
}
static inline void record_key(enum record_key key, bool down)
{
	(void)key;
	(void)down;
}
static inline void record_why(enum record_why why)
{
	(void)why;
}
static inline void record_panel(bool on)
{
	(void)on;
}
#endif
#endif
