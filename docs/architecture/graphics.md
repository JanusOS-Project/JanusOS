# Graphics pipeline

Zephyr supplies LVGL 9.6 through its [managed module](../development/build-system.md).
The [page format](ui-format.md) and its parser are independent of LVGL.
The GUI thread advances input, window state, transitions and drawing.
Workers can stage bytes. Only the GUI owner turns them into LVGL objects.

A dark display suspends visual timers and drawing. Data callbacks still
run on the GUI thread, and an input producer signals that thread to resume.
Refresh the current second before presenting a new frame after a long blank.
See [display idle](power-management.md#display-idle).

## Renderer boundary

Window policy, applications and page construction depend on public widgets
and Janus APIs. The renderer has no public equivalent for every low-level
operation. Review these integration points when changing the LVGL revision.

| Source | Internal contract |
| --- | --- |
| `gui/text/text.c` | Decode code points as label layout does, measure lines with the renderer's glyph widths and letter spacing, and wrap only where a label would (`LV_TEXT_FLAG_FIT` for content width). |
| `gui/loader/fonts.c` | A view tags the answering face in `gid.index` bits 24 to 31 and hands TinyTTF's bitmap and release callbacks the face as `resolved_font` with the plain glyph id. |
| `gui/compositor/scene.c` | Use rounded-area coverage and intersect damage with the active layer clip. |
| `gui/compositor/surface.c` | Redirect the current draw layer for a capture band and drain its tasks before restoring the display. |
| `gui/compositor/snapshot.c` | Submit and dispatch clipped software snapshot tasks. |
| `gui/compositor/mosaic.c` | Submit all pictures of a scene as one task and write the layer's buffer for it. |
| `screen/draw/adapter.c` | Inspect and complete EPIC draw tasks with LVGL's renderer interface. |

## Fonts

The [font manager](../../gui/loader/fonts.h) owns every TrueType font
pages use, on the GUI thread. A face is one TinyTTF instance for one file,
resource revision and pixel size, shared by every page. It keeps its natural
metrics, its glyph and bitmap caches and the loader's cache of pair metrics,
which never records a glyph whose outline is still being staged. A face
never gets a `fallback` pointer. Its cache holds about
`CONFIG_JANUS_FONT_FACE_CACHE_KB` of bitmaps, counted as size squared bytes
a glyph, at least 16 and at most `LV_TINY_TTF_CACHE_GLYPH_CNT` entries.

A label uses a view: an ordered list of faces, shared by every page with
the same faces in the same order. Its `fallback` is NULL. Its lookup
asks each face in order and passes the next letter to the face that answers,
so kerning against a letter that face lacks is 0, as in LVGL's chain. The
face's index goes into bits 24 to 31 of `gid.index`. The view's bitmap and
release callbacks set `resolved_font` to that face and restore the glyph id
for the call, because LVGL sets `resolved_font` to the view and TinyTTF
reads `resolved_font->dsc` and `gid.index`. A view's line box is the
envelope of its faces, the largest ascent and the largest descent, so a
glyph of a later face keeps the line's height and baseline and is not
clipped; its underline, subpixel and kerning settings are the first
face's. A code point no face has is counted in
`gui_font_stats()` and each view logs its first eight once.

An emoji reaches a view as one private code point from U+F0000 (see
[text](#text)). When no face of the view has it, the view answers with its
own U+25A1 from the first face that has that, with no kerning, and counts a
placeholder instead of a missing glyph, in the same way. A view with no
U+25A1 counts the emoji as missing. Faces are asked first, so a later
image face for `Zsye` in a view's list draws emoji without other changes.
The resource worker stages U+25A1 for page text with a character beyond
the BMP or U+FE0F, so a page literal with an emoji draws without waiting.

A plan holds a view for each font list the resource worker resolved for it,
a text style's or a `<Font>`'s, and the view holds the list's faces. A plan
drops them with its last tree. A view is destroyed with its last reference.
An unused face stays idle for the next page, up to
`CONFIG_JANUS_FONT_IDLE_FACES`, least recently used destroyed first. An idle
face of an older resource revision is destroyed at the next GUI turn. A face
keeps an entry lease on its staged file, never a request; see
[resources](resources.md#shared-staging). Idle faces give that staging back
when a request does not fit the budget: the request is tried once more after
every idle face is destroyed.

A face opened before its file was staged reads it through a direct handle.
When text beyond ASCII needs the file staged, the face moves to a private
entry that no request pins. It then forgets the pair metrics it cached and
probes every glyph, ASCII too, before TinyTTF reads it again.

LVGL's uses of `resolved_font` and `gid` in the pinned revision are the
software label and letter paths, which get the bitmap and release through
the view, and `lv_font_glyph_dsc_compare()`, used only by the VG-Lite and
NanoVG glyph caches, which Janus does not build. `lv_draw_letter()` and
`lv_draw_character()` size a box from the resolved font's line height,
which for a view is its own; Janus calls neither.

Public subject creation owns the observer list and lifecycle. Each string
subject has two fixed buffers for current and previous values, released
together by its external-data destructor. A page plan deletes its subjects
after its last tree and included plans have released their references.
Global data bindings live with the GUI.

Live painters use `gui_paint_clip()` before deciding an icon is occluded.
The face picker uses ordinary scroll calls and suppresses only the nested
events from its own frame updates. A finger can still interrupt the motion.
The [boundary test](../../tests/scripts/lvgl_boundaries.py) limits internal
includes and layer access in production code. White-box tests separately
check the allocator split threshold, native blending and retry timers.

## Text

Every label the loader builds takes one text path
([`gui/text/text.c`](../../gui/text/text.c)): a page literal, a translation,
a template and a `bind` value alike, and so do `gui_text_set()` and
`gui_text_bind()` labels in WM and watch faces. An empty literal is set
directly, so C code may fill such a label in. Any other bound label belongs
to its binding: change its text with `gui_text_set()`.

1. The text is rendered: a template filled in, a value formatted as
   `lv_label_bind_text()` would.
2. The normalizer (`gui/text/emoji.c`) replaces each RGI emoji sequence,
   longest first, with one private code point, `U+F0000 + index`, from the
   generated `gui/text/emoji_table.c`. A sequence that is not RGI falls
   apart into its RGI components. Variation selectors, joiners and other
   default-ignorable code points are removed. Other bytes are unchanged.
3. The label waits until each face can draw the text, U+25A1 included
   when the text has an emoji.
4. A wrapping label whose text has CJK, Hangul or emoji gets its lines from
   `lb_layout()` (`gui/text/linebreak.c`): greedy, at the last break the
   CJK rules of UAX #14 with CSS `line-break: normal` allow, measured with
   the label's font and letter spacing as LVGL measures a line. A line feed
   goes in at each break, so LVGL never wraps those lines itself. Other text
   reaches LVGL unchanged and breaks exactly as before.

A label is broken again when its wrap width changes. At most
`LB_MAX_BREAKS` (48) soft breaks go in; LVGL wraps the rest of a longer
text. The template and the normalized text are cut at 640 bytes. A plain
text binding costs 144 bytes of LVGL's heap per label (`tests/gui`
`test_wrap.c` prints it); plain text and values do not observe the
language version.

The pure parts (`gui/text/unicode.h`) include no LVGL and are tested on
their own in `tests/text`.

## Motion and composition

A [motion](../../gui/include/gui/motion.h) carries the changing value for an
interaction. Keep its state with the interaction so reversing one gesture does
not reset unrelated animations. The [compositor](../../gui/include/gui/compositor.h)
places live drawing callbacks and captured images on scene planes. A transform
can move a plane without rebuilding the page.

A frame shows the animations where they are as it begins. LVGL steps them on a
timer of its own, which drifts against the refresh timer, so [the start of a
frame](../../gui/core/frame.c) steps them once more. An animation's callback can
therefore run twice for a frame, and its last call can come in the refresh that
draws it: `gui_after_frame` then runs in that same turn.

`gui_motion_to` takes a value to a target. A spring or a coast that its owner
works out step by step runs with `gui_motion_run` instead of a timer of its own,
so that a frame shows it where it is, too, and `gui_motion_busy` knows of it.
A motion that goes on for minutes would keep work that waits for rest from ever running. While it
moves so slowly that a late frame shows nowhere its owner says so with `gui_motion_calm`, and
`gui_motion_busy` leaves it out.
What is about to cover a page needs pictures of it, and would have to draw them again after each
frame of a motion on it. `gui_motion_hold` has all motions stand still for the tens of milliseconds
until then, and a line of text that runs with them; the clock goes on, so that each is where it
belongs once it is let go.

- Advance `gui_capture_step` in row bands. On interruption cancel the capture
  job and discard completions that no longer match the view. A page that has a
  [still](#pages-at-rest) gives that, at once if nothing has changed since.
- Retain a surface while a consumer needs its pixels. Pair each successful
  hold with `gui_surface_put`. Remove obsolete planes and clear the scene at
  teardown. Release expendable previews under pressure.
- Keep a live or simpler rendering path when the capture budget is exhausted.
  Check clipped edges and backdrop coverage at intermediate scales.
- Slide pages on pictures of them, drawn in [one pass](#one-pass-over-a-scene).
  They are [ready before a finger comes](#pages-at-rest), so that the first frame
  waits for no whole page; `tr_start` draws the one that is not. The root strip
  and the page stack slide the same way, and no caller chooses another: drawing
  both pages again in every frame takes longer than a scan, for a watch face as
  for a page of settings. The hosts themselves move only where the pictures do not
  fit.
- End a motion on its picture, then have the plane paint itself again with
  `gui_scene_thaw`, which draws nothing. Painting a full screen of widgets for
  the last frame takes longer than a scan.
- Draw a scene on a plain ground with `gui_scene_compose`. Without one draw
  it with `gui_scene_draw`. Do not fade a ground in or out over the whole
  screen. A picture may fade to black where the pass has a device that
  [darkens as it copies](#one-pass-over-a-scene), as the screen under a sheet does.

### Drags and presses

A [gesture](../../gui/include/gui/gesture.h) moves a transition with the finger, one to
one from the third pixel on. Three pixels are no drag yet, as any tap wobbles by as many
(`JANUS_GESTURE_FOLLOW_PX`, `JANUS_GESTURE_SLOP_PX`). Between the two the page moves on trial:

- The receiver is asked for a transition as soon as the finger has gone the shorter way, clearly
  along one axis (`gesture.trial`). What it has ready follows the finger from there. Where it
  has nothing to move yet it is asked again at the longer one, as for any drag.
- The press is the widget's until then. If the finger lets go, the page springs back,
  is in its place at once for whoever asks, and the tap goes to what is under the finger.
- At the longer distance the drag is decided. In the direction of the trial it is the
  gesture's, and nothing changes on the screen. In another one the page springs back, and
  the drag is what it would have been without the trial.

What is not under the finger as the drag begins catches up with it. That is so for a page that was
not there yet (`GESTURE_LATER`), by the way the finger has made without it, and for a
[sheet](#a-sheet) that comes up, whose edge starts at the bottom of the screen and the finger some
way above. How far it is behind goes to nothing within `JANUS_GESTURE_CATCH_MS`, 120 ms, fast at
first, with each frame and also while the finger rests. So nothing jumps, and from then on finger and
page are one to one. A page that is there at once has nothing to catch up with and moves by as much as
the finger from the first pixel on. On trial nothing does, as the press may still be a tap.

A finger that goes down where a drag from the edge may begin is likely to be one. The
widget under it hears of it as soon as it is known what the finger does, and at the
latest after `JANUS_GESTURE_EDGE_WAIT_MS`: as it lets go, moves another way or stays.
While the page follows the finger on trial already, the widget waits on: nothing of it
is seen. A drag that is taken it never hears of. So nothing on the page changes its look
under a swipe back, nor has the swipe to wait until a `Picker` that was touched has been
drawn. The receiver says whether a drag from that edge could be its, `GESTURE_PRESS`;
everywhere else a press shows in the next frame. What the drag would move can be made
ready from then on: the receiver hears once that none comes any more, `GESTURE_GONE`, as
the finger lets go or stays until it is a hold.

An edge is `JANUS_GESTURE_EDGE_PX` wide, 28 px. The glass sees a finger that comes over its rim
late, and the quicker that is, the farther in. So the receiver is told how far from the edge the
finger went down (`gesture.in`) and may take one from farther in, if nothing there wants a drag that
way. For such a one it answers `GESTURE_SLANTED`: the finger does not go straight either, and a drag
is away from the edge as long as it goes more than half as far that way as aside. A layer has both
with its `reach` ([swiping along the strip](window-management.md#swiping-along-the-strip)).

A page that slides by itself, after a tap or once the finger has let go, starts with speed, at
least half as fast again as its average. After a tap it does so as if it had started a frame
ago: its first frame shows where it is as that reaches the panel, not where it was when it was
asked for.

As the finger lets go, a flick goes all the way, or back, the way it went last. A
flick is at least `JANUS_GESTURE_FLICK_PX_S` fast on average over the drag's last
100 ms and still as fast over the last 48 ms, so the few pixels a resting
finger moves by as it rolls off the glass are none. Any other drag goes by how far
it got (`JANUS_GESTURE_COMMIT_PCT`). Both are the finger's, also while the page still catches up.

A press during a slide has to find the page the slide leads to. `tr_settle` ends the
slide for its caller at once: the page is in its place, shown, and takes the press. On
the screen nothing jumps, as the pictures go the rest of the way in front of it. So that
the press is seen, what has changed of the page is drawn into its picture in the next
frame, the widget under the finger first of all. If the press becomes the next slide,
that one takes the pictures over from where they are, and the pages stay side by side as
one strip. Up to three of them are in sight then, which is what `JANUS_COMPOSITOR_KB`
holds. The pictures have to cover the screen in every frame: a strip that would get more
than a page behind, or has no picture for a page in sight, goes on from nearer its
place.

### A sheet

`tr_sheet` has one screen of LVGL's come up over another and go down again, on a spring that ends
as it arrives. It moves pictures as a slide does: the stills of both screens, of which the
one below stays where it is and gets dark. That goes by the sheet's place alone, so it is the same up
and down, on the spring and under a finger: black while 24 px or less of it are free, all its light
with half of the screen free, and in between by the pixel. All of the screen is drawn again when
that takes one of its 32 steps, else only the rows the sheet has moved over, in the same pass. Its
upper corners are round on the way, as the panel's are, and square once they
are behind those. The screen it leads to is loaded at once and takes the input from then on; under a
finger, as that lets go. A sheet that is asked for while it is on its way turns
round from where it is, with the speed it has. Without memory for the pictures the screen changes
without a motion.

The sheet's own picture need not be there as it begins to come up. It is drawn from the top down,
always as far as the sheet is in sight, and 32 rows more with each frame while the sheet is low. Once
the screen below gets darker a frame has no time left for that, and by then the rows are there. So a
finger that draws a sheet up waits for no picture of it. On its way down nothing of it is drawn.

A drag nobody takes stays LVGL's, for whatever uses the movement itself: a list scrolls, a
`Picker` turns and a widget that follows the finger goes on getting `LV_EVENT_PRESSING` and
`LV_EVENT_RELEASED`. A widget that goes along with the finger one way, as a `Slider` does, says so with
`gui_target_follows()`. A drag that way which begins on it is its own, and no receiver is asked, neither
on trial nor for the drag. From an edge the receiver comes first all the same, as the widget has not
heard of the press yet.

An element under a finger can be [smaller](ui-format.md#values-and-interactions)
(`gui/loader/press.c`). Its size is a spring, 0.16 s down without going past it and 0.4 s back with
a little of that. Scaling what it shows needs a layer of its size in ARGB8888 in each frame, which LVGL
draws and then samples. On QEMU a card of 176 x 96 px with a symbol and two lines takes 5 times as
long to draw that way as without, with 68 KB for the layer. With its box alone drawn smaller it takes 4
percent longer and no memory. A symbol of 72 x 72 px takes 21 KB, and 0.6 ms in the place of 0.1. So a box is what
gets smaller where there is one, and only a symbol that has none is scaled.

What moves must follow a finger at once, but a finger that taps moves, too: the tip rolls by up
to 1.5 mm as it presses and lifts. One distance cannot tell the two apart. So there are two, and
between them a press may be both. Everything follows from the drag distance on
(`JANUS_GESTURE_SLOP_PX`, 0.8 mm), and a press still taps if it never was farther than the tap
distance (`JANUS_GESTURE_TAP_PX`, 1.5 mm), wherever that happens and whoever has the drag:

- It has to be short, `JANUS_GESTURE_HOLD_MS` at most, once it has become a drag. Who moves
  something on by a few pixels takes the time to see it. The speed says nothing: a finger that
  taps rolls off as fast as one that flicks. A flick is longer than the tap distance, by the
  speed it needs over its 100 ms.
- A page that has followed goes back to its place. A list stays by the few pixels it has moved.
- The tap is for the widget the finger went down on, wherever the list has it by now, if it
  still shows there. [The gesture](../../gui/gesture/gesture.c) lets the drag end and then
  gives LVGL a press and a release on it in the same turn. So every widget is tapped as ever, with
  the events, the pressed page and the check of any tap, and none of them knows of the wobble.
- A widget that moves with the finger itself asks `gesture_taps()`, as the launcher's grid does.
  A `Picker` has its own rules: its options are smaller than the tap distance.

A press that has gone farther taps nothing any more. LVGL would click what the finger
pressed, however far away it lets go. The gesture keeps back what makes a tap of it:

- The pressed look goes as the finger passes the tap distance, or as a list begins to
  scroll. A widget that holds a value under the finger, one `lv_obj_is_editable()` tells, keeps
  the state: it means that the finger has the value.
- A press that has become a drag is no hold: `LV_EVENT_LONG_PRESSED` and its repeats do not
  come, but to a widget that holds a value.
- The click events, and the change of a widget that a tap checks (`lv_obj_is_checkable()`),
  such as a `Switch`, do not come. The widget gets `LV_EVENT_INDEV_RESET` instead, by which a
  page prepared on the press is given back.

It counts once: a finger that comes back to where it pressed taps nothing either.

A receiver with nothing to slide in can answer for the drag, too, so that LVGL gets none of it:

- `GESTURE_TAKEN` takes a drag that is to move nothing.
- `GESTURE_LATER` takes one whose page is still being built. The receiver is
  asked again at each point, and by `gesture_retry` once it has the page, which
  then catches up with the finger. A drag let go of before that, to go all the
  way, still slides if the page comes within half a second and before the next
  press. It stays with the layer it was asked of; one opened meanwhile never gets it.

### Targets

A fingertip covers about 8 mm of the glass, and its owner sees neither the point the panel
makes of it nor what is under it. A press that misses what it was for by a millimeter should get
it all the same. [Targets](../../gui/include/gui/target.h) are what takes a tap, whatever page or
panel they are on:

- The page loader marks each element of a page as a target or as ground
  ([which take taps](ui-format.md#values-and-interactions)). Code that builds a small widget of its own marks
  it with `gui_target_set()`.
- A press on the ground is told to LVGL as one on the nearest target, if that is within
  `JANUS_TARGET_REACH_PX` (2 mm) straight across and straight down, shows there and is not
  covered. It then shows the press at once. With several in reach the nearest gets it, so between
  two of them the border is halfway.
- A press on a target is always that target's. A press on anything else, a widget in C
  that is no target or a watch face, stays where it is.
- What the finger is on or nearest to decides, also where that takes no taps. A thing to see that is
  no target keeps a press on it, and one nearer to it than to the nearest target: a page's title,
  the clock in the title bar, an entry that only tells something. The press then goes to the ground.
  Of a text what is written counts, without the room beside it.
- Two things to see keep no press from a target. One is what the target lies on, such as the box
  around a group of rows. The other is what stands so close beside or below it that its middle is in
  the target's reach: a bolt beside the battery's level, the colon between two wheels, a name under
  a symbol. A text above a target is a heading and keeps its presses, however close.
- All points of the press are moved by the same few pixels, so what follows the finger follows it
  as ever. The gesture goes by the finger's own points.
- An element that takes no taps, inside one that does, leaves them to that one.

LVGL has an extended click area for each widget (`lv_obj_set_ext_click_area()`). It is not used:
two such areas overlap, the widget drawn last gets the overlap even where the finger is
right on the other, and none reaches out of its parent.

The simulator's command `targets` lists the targets that show, with their size and their reach. The CTest
`qemu_targets` goes through every system page with it
([touch targets](../development/testing.md#touch-targets)).

### Contacts at rest

Not every contact is a finger that wants something. On a sleeper's arm it is the other
hand, a cheek or damp bedding, for minutes on end. Three rules keep those from using
the watch, in [the gesture](../../gui/gesture/gesture.c) for every widget and layer:

- A contact is in use (`gesture_busy()`) as it goes down, as it moves by the drag
  distance from where it last did, and for `JANUS_GESTURE_REST_MS` after either. One that
  lies still for longer does not hold off the
  [dark](power-management.md#what-counts-as-use), nor does one that has been there for a
  minute, however it moves: no finger stays on the glass that long for one thing. The press
  itself goes on. A finger that rests on a slider and moves on still has it.
- The press ends as the screen goes dark (`gesture_screen()`), whoever had it. A drag goes back.
- A contact from before the screen was lit is nobody's until it lifts: no tap, no hold, no
  drag, no use. A touch controller that slept cannot tell since when a contact is there. Its driver
  leaves out [the ones it finds as it wakes](drivers.md#dedicated-touch-bus).

### Pages at rest

A slide needs a picture of the page in front and of the one that comes in. Drawn as the
slide starts they cost 40 to 65 ms on the watch, during which the finger moves on: the page
then jumps after it. So they are drawn before, while nothing happens. A page has its
[still](../../gui/compositor/still.c) whatever kind of page it is, and whoever slides it.

1. The owner of the pages says which of them the next slide can show, the one in front
   first (`gui_still_pages`): the page manager its top page and the one below, the root its
   middle cell and the neighbours. It says so again when they change.
2. Once nothing has moved or been touched for 0.3 s, the stills are drawn in deferred steps
   of 96 rows, each still once. Then the timer that waited for that goes, and nothing runs until
   the next input. A page that goes on changing in sight is not drawn again and again.
3. What changes of a page from then on is noted, up to four areas of it, and not drawn: a
   clock that ticks on a page at rest costs a comparison of areas. A finger that goes down has
   what is noted drawn into the stills in visible steps, while it has not moved yet. What is still
   missing then the slide draws as it starts.
4. The slide takes the stills and gives them back as it ends, as current as they were but for
   what has been noted meanwhile. After a finger, a slide or a scroll the page settles anew.

An owner that shows no page itself names the one it shows next with `gui_still_next()`, as the
launcher does for [what the crown would open](window-management.md#back-and-interruption). Its still
is drawn at rest, or between the frames of a motion if it is needed soon, and before those of
`gui_still_pages`. `gui_capture_step()` then hands out the still itself, held once more, instead of
a copy. While anyone else holds it nothing is drawn into it: a change after that goes into a copy
of it, and the old one stays as it was seen.

A screen that shows nothing but one page which covers it has that page's still for its own, as the
pages' screen has with an open page or the watch face in front. Who wants a picture of the screen,
as the control center does, draws none.

A page in sight tells its changes by the areas LVGL is to draw again. Those a slide causes by
moving, showing and hiding whole pages say nothing about their content and do not count. LVGL
does not tell of a page that is hidden, as the one below is. There, whoever changes a widget says
so with `gui_still_changed()`: the data bridge for every widget bound to a subject it sets, the
text path for every label it writes, the font manager when outlines arrive, the face engine
for a face's options and for another face. If the widget has another place or size by the time
its area is drawn, both places are drawn again. Where its parent lays its widgets out or is as
large as they are, others may have moved with it, and it is all of the page. An animation
on a page that gets hidden tells nobody either: its still is drawn again whole once that is
over. So a slide never shows an old text, and at its end the page itself is shown.

Something that is drawn over the pages, as the launcher's menu is, says so with
`gui_still_cover()`. The page under it then counts as hidden, and what LVGL is to draw again there
is not its content. `gui_still_quiet()` goes around the objects that come and go for it.

The stills are the first to go when a picture that is needed now has no room within
`JANUS_COMPOSITOR_KB`: those of the pages least likely to be shown first, then the
launcher's standby picture, then that of a list. Drawn ahead, one displaces only those
of pages needed less. The one of a page being opened is needed now and displaces any
other. Those a slide moves are the slide's until it ends. A still is drawn ahead only
where three times its size stays free in the heap, as much as the launcher's standby
asks for, and is given up when that is no longer so (`gui_still_trim`), as after an app
has started. One that is made ready for a motion, step by step, stays for a second all the same:
given up, it would be drawn again before the motion, and the two of a sheet or a slide in turns.

At 410 by 494 px a still takes 396 KiB. A nested page at rest holds two of them, 791 KiB, the
strip up to three. LVGL has no such facility: its snapshots are one of a kind, drawn whole.

The RGB565 snapshot renderer maps output pixel centers to source samples
before clipping. It uses the draw buffer stride for each destination row.
Opacity rounds to one of 33 weights. A zero weight preserves the background,
a full weight bypasses mixing, and equal widths permit a contiguous span
copy. That copy goes by whole words wherever the row starts: a picture that slides
is at an odd pixel in every other place, and byte by byte a frame takes longer than
a scan. Other scales share a bounded column map. Odd clipping offsets and the
last pixel of a partial row have the same semantics as full rows.

### One pass over a scene

Drawn one after another, the ground and the pictures of a scene write most
pixels of a frame buffer two or three times, and the CPU's cache reads each
line of it from PSRAM before it writes it back. `gui_scene_compose` draws a
scene that consists of pictures only in [one pass](../../gui/compositor/mosaic.c)
instead. A captured plane is a picture. A live plane is a list of them while
its `gui_tiles_fn` says so. The pass is a single task to LVGL, which orders it
among the others, and leaves the same pixels as `gui_scene_backdrop` and
`gui_scene_draw`. Those two draw any other scene: one with a plane that is
turned, that paints anything else or that has more than `GUI_SCENE_TILES`
pictures, and one that is a plain fill or copy.

With `gui_scene_bands` the pass is composed a band of rows at a time in fast
memory. A device copies each band to the layer while the CPU composes the
next, so the layer is written once. The CPU copies a band whose transfer
failed, which is still whole. Without such memory the pass is composed in the
layer.

In each band, and in 32 rows at a time without them, the pass begins with the last picture that is on all of
it: what that hides is not read. A picture that fades over a black ground may be such a
one, too. If it is alone in the band the CPU copies it as it is, and the device darkens it
on the way to the layer (`gui_bands.dim`), with nothing more to read or to write. With another picture on
it, as at the sheet's edge, without such a device or after a failed copy the CPU does.
Both leave as many 32nds of the light; the device may round the last bit of a channel
another way.

A picture that is worked out pixel by pixel, such as the [flower](breathing.md#drawn-in-one-pass)
of `Breath`, goes the same way with `gui_rows_draw`: its painter is asked for a band of rows at a
time and writes each pixel once. It hides what is below it, and it is a task among the others
too.

The firmware composes in the EPIC scratch memory and has EPIC copy
(`epic_bands_open`): two bands of 39 rows on a 410 pixel wide screen. The draw
unit's own transfer is finished first. EPIC darkens a band (`epic_band_dim`) by mixing it
with the color of its canvas, as it fills with a translucent color, and reads nothing
of the frame buffer for it.

### Lists on a picture

To scroll a list LVGL moves its children and draws all of it again, texts and
all, which takes about a scan for a screen of settings. A list given to
[`gui_scroll_picture`](../../gui/include/gui/scroll.h) shows
[a picture of its rows](../../gui/compositor/scroll.c) while it scrolls, and a
frame draws only the rows that come into sight. The loader does so for every
`List` and `Scroll` that runs down. Nothing changes for the owner of the list:
LVGL still scrolls it, and it still takes the finger and the crown.

- The picture is as large as the list, and a row of the content stays where it is
  in the picture for as long as it is in sight. A new one takes the place of the
  one that left. It is shown as two tiles in [one pass](#one-pass-over-a-scene).
- The picture lies in a child that covers the list, so LVGL draws nothing behind
  it. Where a row in the picture is not up to date the child says that it covers
  nothing, and LVGL draws the list there as it does without a picture.
- Whatever LVGL is told to draw again in the list is drawn into the picture as the
  next frame starts: the highlight of a press, a value, a switch that moves. A
  list of which half or more changes in three frames in a row does without a
  picture until it rests.
- A finger on a list that can scroll has the picture drawn in steps of 96 rows
  before the list moves: from the touch on where there is room to spare, else, in the
  room of others, once the finger has begun to go up or down. It goes 120 ms after the
  last movement. A turn of the crown keeps it for longer (`gui_scroll_keep`): the
  content may rest between two detents of a slow turn, and without the picture the
  second of them would draw all of the list.
- [Past an end](input.md#how-content-moves) the picture has rows, too, on which there
  is only the ground. They cost a fill.
- Only one list at a time has a picture. It takes its memory from
  `JANUS_COMPOSITOR_KB`, 336 KB for a full screen of 410 by 410 pixels, and gives it
  up as soon as a slide needs it.

The list needs one plain color behind it, its own or that of what it lies on, and
has to lie on the display whole. A widget before it in the page that it covers by a
single row is behind it, too, such as a title whose line is higher than its letters:
write that one after the list. Any other list, one with a floating child, a
layer of its own or partial opacity among them, is drawn as LVGL does it. LVGL
9.6 has no such mode itself. Its layers and snapshots hold an object as it is
at one moment and are drawn anew, whole, after each change.

## Choosing a draw unit

[The EPIC draw unit](../../screen/draw/adapter.c) evaluates individual LVGL tasks.
A supported fill or image may use the accelerator. Source format, stride,
opacity, clipping, transform and destination constraints still apply. RGB565,
ARGB8888 and A8 have different source paths. A format alone cannot establish
eligibility. Software drawing remains available for unsupported tasks.

[The policy setting](../../screen/Kconfig) controls which eligible tasks
the adapter offers to EPIC. Mode `0` keeps work in software. Mode `1` applies
a cost test. Mode `2` skips the cost test but still requires compatible input.

```mermaid
flowchart TD
    A[LVGL draw task] --> B{Supported operation and RGB565 target?}
    B -->|No| S[Software draw]
    B -->|Yes| C{Policy}
    C -->|Software| S
    C -->|Automatic| D{Worth the transfer cost?}
    C -->|Force supported| E[Prepare clip and buffers]
    D -->|No| S
    D -->|Yes| E
    E --> F[Submit EPIC band]
    F --> G{Completed successfully?}
    G -->|No| H[Recover and draw remaining area in software]
    G -->|Yes| I{More bands?}
    I -->|Yes| F
    I -->|No| J[Finish draw task]
    H --> J
    S --> J
```

The [selection rules](../../screen/draw/selection.h) use end-to-end
measurements. Compare the same image and destination against software
before changing a threshold. Automatic mode uses these gates.

| Input | Minimum pixels | Additional conditions |
| --- | ---: | --- |
| Opaque solid fill | 4096 | Whole destination pitch and cache-line ownership |
| Opaque RGB565 copy | 9216 | Same direct-write conditions as fill |
| Image with opacity or coverage | 1024 | Destination pitch at most eight times the width |
| Scaled image | 256 | Destination pitch at most twelve times the width |
| Quarter turn | 9216 | Source pitch at most 224 pixels |
| Other rotations except half turns | 2048 | Same source limit and clip inside the inscribed disc |

Rounded fills, gradients, translucent fills and half turns stay in
software in automatic mode. A forced diagnostic may still measure
representable operations. The adapter rechecks the actual buffer at
dispatch because it can be absent during evaluation.

Each draw unit retains its own active LVGL task. The
[band transfer](../../screen/draw/transfer.c) works with plain pixel buffers
and the chosen `janus,blitter` device and `janus,blit-scratch` memory region.
Only an aligned, idempotent write can bypass the private staging buffer.
Otherwise a completed band is copied to its destination before advancing.
An interrupt never holds a pointer to an LVGL task.

The [driver](drivers.md) owns hardware submission, cache maintenance and
completion. Its 40 ms deadline bounds an individual job. It is longer than
a frame budget. Some scaled images need software edges to match LVGL
rounding. After a failed band, retry only the remaining area to avoid blending
already committed pixels twice. The display transport has a separate completion
boundary in [screen](../../screen/).

The launcher keeps one tile per icon, an image to draw it from while the
grid moves: shrinking a tile takes the watch less time than painting the
icon. A tile is as large as an icon gets at any zoom, so it serves wherever
the grid goes. Those nearest to the middle are made first, up to
`CONFIG_JANUS_LAUNCHER_ICON_KB`, and take memory only while the launcher is
open: 25 KiB for two icons on a screen of 410x494. At rest an icon is drawn from its tile only
at that very size, and is painted at any other. The two differ by a few
pixels, so the whole grid is drawn again when a motion begins and when it ends.

The launcher warms one tile at a time on a detached canvas. Adding a
temporary child to the visible tree can invalidate the display before
the child is hidden. Cache replacement alone must not request a refresh.

## Reading a slow frame

At 60 frames per second the interval is about 16.7 ms; the watch's panel scans
every 17.5 ms. The frame buffers are in PSRAM, whose bandwidth bounds whatever
touches all of the screen: a fill takes about 3 ms, a blend by the CPU 7 ms and
a copy by EPIC 11 ms, or 8 ms from SRAM. The launcher's grid takes 10 ms in
bands, 13 ms while the panel is written at the same time, and more than a scan
one icon after another. A blend of all of it on top of that would not fit, which is why EPIC
[darkens a band](#one-pass-over-a-scene) that it copies anyway. Compare input dispatch,
resource readiness, layout, capture, drawing and the previous display transfer.
Separate cold opens from warm returns. Record missed intervals and peak memory
alongside average throughput. Accelerating an image cannot remove time spent
waiting for a file or the panel. Use the [debugging guide](../development/debugging.md)
to choose a target for each measurement.
