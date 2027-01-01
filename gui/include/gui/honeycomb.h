/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The honeycomb grid of the launcher: where its icons are, and how it pans and zooms.
 *
 * Arithmetic only: it draws nothing, allocates nothing and keeps no state of its own. The grid
 * (struct honeycomb) and its motion (struct honey_motion) are the caller's, and one grid's calls
 * must not overlap. Positions are in px on the screen, times in ms of one clock that may wrap. A
 * zoom is the spacing of the icons in 1/1024 of the screen's short side; towards the largest zoom
 * the spacing grows faster than that, to leave room for the preview.
 *
 * A place far from the middle of the screen is drawn smaller and closer in, as under a lens, so
 * that it stays inside the round corners. honey_cell_at() has the result, for painting and for
 * hit testing alike.
 *
 * Place 0 is in the middle of the screen, however many icons there are: x = y = 0 is the home place
 * of every grid. A group that is seen whole from there at the normal size, clear of that lens, is
 * not panned: up to seven icons on the watch's screen. It always comes back to the icon it rests
 * with in the middle, which is place 0 until honey_rest_with() names another. A larger group rests
 * wherever it is panned to.
 */
#ifndef GUI_HONEYCOMB_H
#define GUI_HONEYCOMB_H

#include "gui/follow.h"

#include <stdint.h>
#include <stdbool.h>

/** The largest zoom, where a crown turn opens the icon in the middle; no resting size. */
#define HONEY_MAX_ZOOM 400
/** The normal size of the grid, which it opens at and comes back to: the only one it rests at. */
#define HONEY_NORMAL_ZOOM 220
/** The smallest zoom, more of the grid at once, for as long as the crown holds it. */
#define HONEY_OVERVIEW_ZOOM 116

/** Lattice positions in 1/256 of the center spacing. */
struct honey_node {
	int16_t x, y;
};

/** An icon's circle as drawn: its center and radius, in px on the screen. */
struct honey_cell {
	int32_t x, y, r;
};

/** A grid, made by honey_init(). x and y may be set to another place. */
struct honeycomb {
	/** The screen's size, then where the lattice's middle is from the screen's, all in px. */
	int32_t width, height, x, y, zoom;
	/** The spacing at this zoom and the radius of the screen's corners, in px. */
	int32_t pitch, corner;
	/** All of it is seen at the normal size: it rests with the place below in the middle. */
	bool fits;
	/** That place, as honey_rest_with() sets it. */
	unsigned rest;
	/** The nodes, count of them, the caller's. */
	unsigned count;
	const struct honey_node *nodes;
	/** Limits on the horizontal, vertical and two diagonal projections. */
	int32_t lo[4], hi[4];
};

/**
 * @brief Make a grid at its home place: place 0 in the middle, and the others in rings around it.
 *
 * Each ring starts at the right and goes clockwise, so that two icons stand side by side.
 *
 * @param h      The grid, set to the new one.
 * @param width  The screen's width, 64 to 2048 px.
 * @param height The screen's height, 64 to 2048 px.
 * @param zoom   Its zoom, limited to #HONEY_OVERVIEW_ZOOM to #HONEY_MAX_ZOOM.
 * @param nodes  Room for one node per icon, filled in here and kept by the caller for as long as
 *               the grid is used; may be NULL if @p count is 0.
 * @param count  How many icons, at most 4096.
 * @return True if it was made; false, with nothing changed, if an argument is not as above.
 */
bool honey_init(struct honeycomb *h, int width, int height, int zoom, struct honey_node *nodes,
		unsigned count);

/**
 * @brief Tell where an icon is drawn.
 *
 * @param h     The grid.
 * @param index The icon's place.
 * @param out   Set to its circle, which is wholly on the screen; unchanged on false.
 * @return True if it is drawn; false if there is no such place or it is off the screen, or so near
 *         its edge that it is too small.
 */
bool honey_cell_at(const struct honeycomb *h, unsigned index, struct honey_cell *out);

/**
 * @brief Pan a grid so that a place is in the middle of the screen, at the zoom it has.
 *
 * @param h     The grid.
 * @param index The place; ignored if there is no such one.
 */
void honey_center(struct honeycomb *h, unsigned index);

/**
 * @brief Have a group that is seen whole come to rest with a place in the middle from now on.
 *
 * The grid stays where it is: honey_bound(), honey_restore() and the end of each motion take it
 * there. A larger group rests where it is panned to, whatever this says.
 *
 * @param h     The grid.
 * @param index The place; ignored if there is no such one.
 */
void honey_rest_with(struct honeycomb *h, unsigned index);

/**
 * @brief Tell how far the page behind the icon in the middle has grown out of it, by the zoom.
 *
 * The preview a crown turn shows, the circle it is clipped to and the point where letting go opens
 * the page all follow it.
 *
 * @param zoom The grid's zoom.
 * @return 0 up to a little over #HONEY_NORMAL_ZOOM, then evenly up to two thirds of #TR_ONE at
 *         #HONEY_MAX_ZOOM; the rest of the way is the opening's own animation.
 */
int honey_preview_progress(int zoom);

struct honey_motion;

/**
 * @brief Tell how fast that page grows as the grid zooms.
 *
 * @param m The grid's motion.
 * @return The change of honey_preview_progress() a second, 0 before the page shows.
 */
int honey_preview_speed(const struct honey_motion *m);

/**
 * @brief Tell the radius of the circle a page is clipped to as it grows out of an icon.
 *
 * @param h        The grid, for the screen's size.
 * @param initial  The icon's radius, in px.
 * @param progress How far it has grown, 0 to #TR_ONE.
 * @return The radius in px: @p initial at 0, half the screen's diagonal at #TR_ONE.
 */
int honey_radius(const struct honeycomb *h, int initial, int progress);

/**
 * @brief Tell which icon is drawn nearest to the middle of the screen.
 *
 * @param h The grid.
 * @return Its place, or -1 if none is drawn.
 */
int honey_nearest(const struct honeycomb *h);

/**
 * @brief Tell which icon a turn of the crown goes to: opened if it goes far enough.
 *
 * A turn chooses it as it takes the grid from its size and keeps it until the grid is back: place 0
 * at the home place, else the icon nearest to the middle.
 *
 * @param h The grid.
 * @param m Its motion.
 * @return The place the turn that is on has chosen, or that one starting now would; -1 without
 *         any icon.
 */
int honey_target(const struct honeycomb *h, const struct honey_motion *m);

/**
 * @brief Tell which icon a point is on.
 *
 * @param h The grid.
 * @param x The point, across.
 * @param y The point, down.
 * @return Its place, or -1 if the point is on none or off the screen.
 */
int honey_hit(const struct honeycomb *h, int x, int y);

/**
 * @brief Pan a grid back as far as needed for the screen's middle to be on it.
 *
 * One that is seen whole goes to where it rests; past the normal size that gives way to the icon a
 * zoom ends on.
 *
 * @param h     The grid.
 * @param extra How many px past its outermost places are allowed, up to one spacing. With 0, at
 *              least one icon stays on the screen however large the zoom is.
 */
void honey_bound(struct honeycomb *h, int extra);

/**
 * @brief Zoom a grid at once, a point of it staying where it is as far as honey_bound() lets it.
 *
 * @param h     The grid.
 * @param steps How much, each 12 of the zoom's units, 32 at most; negative zooms out.
 * @param x     The point, across.
 * @param y     The point, down.
 */
void honey_zoom_at(struct honeycomb *h, int steps, int x, int y);

/**
 * A grid's motion under a finger, coasting on after it, or under the crown. All 0 is at rest. The
 * functions below keep it; its owner may read what kind of motion there is.
 */
struct honey_motion {
	/**
	 * The pan, in 1/256 px, and its speed, in 1/256 px a ms. In a zoom, how far the grid still
	 * is past the border that a finger had pulled it over.
	 */
	int32_t px, py, vx, vy;
	/** The zoom and where the crown has got it to. */
	struct gui_follow zoom;
	/**
	 * Where the grid left its size from, its x, y and pitch, and the point that stays where it
	 * is, in px from the screen's middle. They hold until it is back at its size, which pitch
	 * says: 0 for a grid that has not left it.
	 */
	int32_t origin_x, origin_y, pitch, focus_x, focus_y;
	/** The time the motion has got to, and the time of the last input, in ms. */
	uint32_t last, moved;
	/** A finger has it; it zooms, rather than pans; honey_tick() has something to do. */
	bool dragging, zooming, running;
	/** The place the zoom ends on (honey_target()), and the zoom from which it goes there. */
	int anchor, anchor_zoom;
	/** The crown's phases from #HONEY_NORMAL_ZOOM; whether they open the icon in the middle. */
	int progress;
	bool opens;
	/** How long the crown must be still for the turn to be over, in ms. */
	uint32_t quiet_ms;
	/** The crown's turn is not over. */
	bool tracking;
};

/**
 * @brief Set the zoom of a grid whose place the caller sets with it, as in a slide of its own.
 *
 * @param h    The grid; its x and y stay as they are, in px.
 * @param zoom The zoom, limited as in honey_init().
 */
void honey_set_zoom(struct honeycomb *h, int zoom);

/**
 * @brief A finger takes the grid: whatever moved it stops, where it is now.
 *
 * @param h   The grid.
 * @param m   Its motion.
 * @param now The time.
 */
void honey_grab(struct honeycomb *h, struct honey_motion *m, uint32_t now);

/**
 * @brief The finger that has the grid moved: pan along, less the further it is past the border.
 *
 * @param h   The grid.
 * @param m   Its motion; ignored if no finger has it.
 * @param dx  How far since the last call, across, in px.
 * @param dy  How far, down.
 * @param now The time.
 */
void honey_pan(struct honeycomb *h, struct honey_motion *m, int dx, int dy, uint32_t now);

/**
 * @brief The finger lets go: honey_tick() coasts on, and back inside the border.
 *
 * It coasts at the finger's speed if that moved in the last 64 ms, or else from rest.
 *
 * @param h   The grid.
 * @param m   Its motion; ignored if no finger has it.
 * @param now The time.
 */
void honey_release(const struct honeycomb *h, struct honey_motion *m, uint32_t now);

/**
 * @brief The crown turned: zoom towards where its phases have got to, by honey_tick().
 *
 * The zoom has no steps: it follows the crown at the pace of the turn (gui/follow.h). A while after
 * the crown has come to rest the grid goes back to #HONEY_NORMAL_ZOOM, later from an overview,
 * which is there to be looked at, than from a preview that is not wide enough. One that is wide
 * enough opens an icon, for honey_focus() to tell at once. That icon goes to the middle of the
 * screen as its page grows, and back the same way.
 *
 * @param h      The grid.
 * @param m      Its motion.
 * @param phases How far, relative, in quarter detents; positive zooms in.
 * @param x      The point that stays where it is, across; a turn that finds the grid away from its
 *               size goes on about the point it has.
 * @param y      The point, down.
 * @param now    The time.
 * @return The signed change of the zoom progress, in phases, as clamped to the stops: 0 for no
 *         motion, a drag in progress, or a turn into a stop already reached.
 */
int honey_rotate(struct honeycomb *h, struct honey_motion *m, int phases, int x, int y,
		 uint32_t now);

/**
 * @brief The crown turned by whole detents: honey_rotate() for a crown without phases.
 *
 * @param h     The grid.
 * @param m     Its motion.
 * @param steps How far, in detents, 20 at most; positive zooms in.
 * @param x     The point that stays where it is, across.
 * @param y     The point, down.
 * @param now   The time.
 */
void honey_crown(struct honeycomb *h, struct honey_motion *m, int steps, int x, int y,
		 uint32_t now);

/**
 * @brief The largest an icon of a grid gets: in the middle at HONEY_NORMAL_ZOOM.
 *
 * A closer zoom only moves the icons apart.
 * @param h The grid, at any zoom.
 * @return The radius in px.
 */
int honey_max_radius(const struct honeycomb *h);

/**
 * @brief Tell whether a grid is at the size it stays at, #HONEY_NORMAL_ZOOM, and at a place.
 *
 * A touch can interrupt a crown turn at any other size, and a slide of its owner's can leave one
 * that is seen whole away from where it rests: honey_restore() then takes it back.
 *
 * @param h The grid.
 * @return True if it is.
 */
bool honey_resting(const struct honeycomb *h);

/**
 * @brief Return to the normal size and place without opening an icon, by honey_tick().
 *
 * A turn is taken back the way it came, to where it started.
 *
 * @param h   The grid.
 * @param m   Its motion.
 * @param now The time.
 */
void honey_restore(struct honeycomb *h, struct honey_motion *m, uint32_t now);

/**
 * @brief Tell which icon a crown turn opens.
 *
 * @param m The motion after honey_rotate().
 * @return honey_target(), or -1 if the turn as it is opens none.
 */
int honey_focus(const struct honey_motion *m);

/**
 * @brief Move a grid on to a time, in steps of 4 ms, whatever the calls' own spacing.
 *
 * After a gap too long to follow, 512 ms, or 1400 ms for a zoom, it goes to its end at once.
 *
 * @param h   The grid.
 * @param m   Its motion.
 * @param now The time.
 * @return True while it still moves; false once it is at rest, or under a finger.
 */
bool honey_tick(struct honeycomb *h, struct honey_motion *m, uint32_t now);

#endif
