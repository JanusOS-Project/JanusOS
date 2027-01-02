# Window management

| Owner | Decision | Lifetime |
| --- | --- | --- |
| [App manager](../../wm/app_manager/) | Which instance runs and which can be reclaimed | Catalog row and runtime handle |
| [Page manager](../../wm/page_manager/) | How to build, retain and unwind views | Page references and nested stack |
| [Root](../../wm/root/) | Which strip index is focused and how adjacent views move | Attached strip and its provider |
| [Navigation](../../wm/navigation/) | Which requested destination may commit | Transaction token and generation |
| [Launcher](../../wm/launcher/) | Grid position, focused icon and open or return gesture | System view and disposable caches |
| [Layers](../../wm/layer/) | Which surface or overlay is on top | Ordered layer entries |
| [Control center](../../wm/control/) | Whether the [control center](control-center.md) is over everything else, and what its buttons do | A screen of its own, built ahead and kept; the ground while it is open |
| [Settings](../../wm/settings/) | What the Settings [system surface](system-surfaces.md) does while it is in front | Static descriptor; controller state from `enter` to `leave` |
| [Steps](../../wm/steps/) | What the [steps](steps.md) of the hours and the days are, while it is in front | The same |
| [Breathe](../../wm/breathe/) | Where a [session](breathing.md) is, until it is left | The same, and the minutes chosen last |
| [Heart Rate](../../wm/heart/) | When the sensor [measures for the page](heart-rate.md#the-page) and for how long the screen waits; what the day and the week are | The same as Steps, only on a watch with the sensor |
| [Now Playing](../../wm/music/) | What the [player](now-playing.md) shows and asks of the phone, while it is in front | The same; two pictures until `leave` |

The strip that [main](../../main/main.c) makes of the catalog places a system face alongside app
entries. Root asks a provider for views. The honeycomb is a system view, so
it can represent the face and every destination of the catalog without
allocating an app thread for the grid.

## First frame

Call `wm_start` on successive GUI turns while it returns `WM_STARTING`.
The file worker prepares the selected face and its default fallback.
Navigation builds the center first. The first frame confirms startup
and schedules adjacent pages through the same cancellable request path
used after a slide. A failed root shows recovery and stays unconfirmed.
The picker checks any untried faces a page at a time as it prepares, builds
still thumbnails and live previews incrementally across GUI turns, and
`face/watchface_set` validates an untried target face incrementally one build
step per GUI turn before switching.

The face picker makes the cards live one by one: those that have nothing to show
first, and from the middle outwards. The files of the first card beside the face in
use are read from the press on that may become a hold. While the strip scrolls,
reading goes on and building waits; what has been begun is kept as long as its card
ends in the middle or beside it. A card shows the last picture of its face until
the live one is there, from the first time it has been drawn since the watch
started. These pictures are copies in the heap, 176 KB each and 8 at most. They are
made only where room for four pictures of the screen stays free, and are given back
from `wm_poll()`, the oldest first, when it no longer does. That is before the
[stills of pages at rest](graphics.md#pages-at-rest) have to go.

## Swiping along the strip

A drag across is the strip's whenever the root is on top. The neighbour slides
in with the finger, on pictures, by the same `tr_start` that opens and closes a
nested page. The pictures of the middle cell and its neighbours are
[drawn while the strip rests](graphics.md#pages-at-rest), as far as there is room. Past the strip's ends, and while a launch is under way, the drag
moves nothing and clicks nothing. A neighbour is built after the frame a slide
ends on, so a quick second swipe can come before the page it is for. The root
then answers `GESTURE_LATER` and calls `gesture_retry` when the page is in its
cell: the swipe counts, late by the rest of the build
([drags and presses](graphics.md#drags-and-presses)).

A drag up from the lower edge is the provider's (`near` and `rise` of `struct root_ops`), which
says for the place in the middle whether it has a use for it. Navigation has one on the
watch face, for the [control center](control-center.md#a-finger-from-below). On any other
page the press is LVGL's, without the wait for a drag from an edge. A layer hears of a finger near
an edge that one of its rules is for (`struct layer`'s `near`), and that it is over. How near is
`JANUS_GESTURE_EDGE_PX`, or the layer's `reach`: the root has one of 120 px, as on the face
nothing else is for a drag up, and a finger that comes over the rim is seen late. With a reach of its
own a layer's drag may also go up to twice as far aside as away from the edge.

## The strip in another language

The pages in the root's three cells stay built while the strip stands
still. Their texts follow a language change by themselves, their
[fonts and line metrics](text-fonts.md#resolution) only when they are
built again. The provider tells the root that a page is stale
(`root_ops::stale`), and the root builds its successor beside it, the
middle cell's first, through the same request a missing neighbour takes.
The old page stays until the new one is complete and all its texts have
their outlines; then the new one takes its cell, its place among the
pages and its visibility in one turn.

The steps are background work (`gui_defer()`), so none runs during a
slide, a launcher motion or pending input, and a page is not replaced
under a finger. Nothing is replaced while another layer covers the root:
a page may be under others opened from it, or lent to a launch. The layer
below learns that it is on top again through `layer::uncovered`, and the
root then looks for stale pages. A launch of an app whose page in the
strip is stale builds a page of its own. If a successor cannot be built,
one line says so and the old page stays until the next change, slide or
uncovering.

A page built again is as new: scrolled to its start, its crown target the
one it declares, its controls at rest. What the app keeps in its topics
is there from the first frame, and its thread notices nothing. A system
page sees to its own content, so the root never replaces the face.

## Opening an icon

```mermaid
sequenceDiagram
    participant L as Launcher
    participant N as Navigation
    participant P as Page manager
    participant A as App manager
    L->>N: Predict or prepare destination
    N-->>L: Transaction token
    loop While pending
        L->>N: Continue with token
        N->>P: Request or advance view
        N->>A: Check admission
    end
    alt Selection committed
        L->>N: Commit token
        N->>A: Activate foreground
        L->>N: Leave on return
    else Gesture reversed
        L->>N: Cancel token
        N->>P: Release pending view
    end
```

This diagram groups work by owner. A destination is an application or a
[system surface](system-surfaces.md), and the sequence is the same for both:
a surface's admission is ready at once, and activating it calls its
controller. One that has to say what is in its page does so before the page is
requested ([`prepare`](system-surfaces.md#app-manager)). A refused activation
fails the commit, and the launcher cancels the token as for a reversed gesture.
Prediction can stop at resource preparation.
A token of zero is invalid. A completion for an older generation cannot commit
a new launch. Check the token again after callbacks that can change navigation.

A destination that [needs a feature of the phone](phone-features.md#a-destination) and has to
wait for it goes the same way with a line of the system's in its box: its admission is ready
at once, and the commit holds the row in front instead of activating it.
[`wm/need/`](../../wm/need/need.c) has the reason, and `nav_follow()` changes what is in the box
once the phone is there or gone.

## Opening a page over another

A control with `page="…"` slides the page it names in over the one it is on. The
time from the finger's release to the first motion is what the user feels, so
[page management](../../wm/page_manager/pm.c) does the work before it:

1. The press asks for the page (`gui_on_page_press`). Its files are read by the
   worker and its widgets built in queued steps, as for any other page, while
   the finger rests on the control. They are built on a screen that is never shown,
   as LVGL lays out all of the shown one, hidden objects too, before each frame.
   The page moves to the stage complete and is laid out there once. Nothing of
   this is visible or published.
2. A page that is ready has its [still](graphics.md#pages-at-rest) drawn in bands, a
   step at a time. That of the page under it follows, unless a slide still moves it. The
   slide then has no page to draw in its first frame.
3. The click makes it the opening: what the control publishes is published and
   the slide starts, now or as soon as the page is ready.

A press that becomes a scroll or a swipe, or is lost, gives the prepared page
back. No one is told, since for the rest of the system it was never opened. A page
that cannot be prepared on the press is asked for again by the click, which also
reports the failure.

A page that was asked for and cannot be opened is logged as an error, once for each
time it is asked for: `pm: <app>: cannot open page <page>: <reason>`. The reason is the
loader's own, such as "staging budget exceeded", or for instance that no staging slot
was free. A page of the launcher's or the root's that is built in steps is logged the
same way. If something else has come in front of the page it was to go over, that is no
failure and is logged as information.

Once the page is in place, the page manager asks for the stills of the page and of the one
under it, so that the way back is ready before a finger asks for it.

A press during the slide back to the page the control is on works the same way.
That page takes it at once ([drags and presses](graphics.md#drags-and-presses)),
shows it, and the next page is prepared under what is left of the slide.

## A visit

A system page that is no launcher destination, as the watch face, has no pages of its own.
There `page="…"` names a destination, which slides in from the right over the root's page and is
left to it: a [visit](../../wm/navigation/visit.c). The page manager knows nothing of destinations; it
passes the name on (`pm_set_destinations()`), as it does a crown press.

A visit is one of navigation's transactions, without the menu:

1. The press has the destination's page built (`nav_visit_expect()`). The strip is not held by
   that: the same finger may swipe it, which gives the page back.
2. The tap (`nav_visit()`) starts the destination, before anything is seen of it. What it shows at
   first, such as what is on now, is in the picture that slides in.
3. The stills of both pages are drawn in bands, and the slide starts.

From the tap to the slide all motions [stand still](graphics.md#motion-and-composition), as the
spring by which what was tapped goes back to its size. With one on its way there is a single step
for each frame.

It has a layer of its own, `visited`. A crown press goes back, from a page opened over the
destination's own too, and so does a finger from the left edge. What else takes the screen, as the
menu, ends a visit at once (`visit_end()`), however far it is.

## Signs on the face

The system shows over every watch face what goes on and has an answer elsewhere: the note while
the phone plays, whose tap visits [Now Playing](now-playing.md). They are one page,
[signs.xml](../../assets/system/signs.xml), side by side at the top of the panel, where no face has
anything, and [signs.c](../../wm/face/signs.c) lays it over whatever face is in the view. No face
says anything for it.

A sign is a control with a `When` that hides it, a symbol, and the `page="…"` it opens. Another one is
more lines in that page and no code. Each binds to a state the data center has anyway. So it costs
an observer, and nothing is drawn before that state changes: the position of the track, its title and
the volume are in the same topic and leave the face alone. A sign is at least 72 px each way, its
symbol in the upper part.

## System overlays

WM gives each crown event to the top layer's `input` handler alone
([crown input](input.md)), after it has taken out
[what a press turns the crown by](input.md#a-turn-that-belongs-to-a-press). A
layer gives a turn to the page it shows through `pm_page_turn()`; the root gives
it to its middle cell's page. An overlay closes itself on a press and gives a
turn to its own view. The layer owner releases its views and pending work.
Navigation stays independent of overlay names and commands.

The [battery panel](../../wm/overlay/battery.c) consumes the current
battery level even if the first threshold event preceded GUI startup.
A queued alert waits for an interactive, unoccupied display. Charging,
blanking or a change of warning level can invalidate it. A hold for
shutdown takes priority over the battery panel. Switching Low Power Mode
sends a data center command with a bounded, cancellable reply. The
service rechecks eligibility before applying the change.

The [phone panels](../../wm/overlay/phone.c) follow the data center in the
same way and have the slot before the battery panel. They may light a dark
screen ([system surfaces](system-surfaces.md#phone-panels)).

[Alerts](../../wm/overlay/alert.c) come last. They wait for all of these for a
minute at most, and give the slot to a phone's panel and the power menu
([alerts](alerts.md#while-an-alert-waits)).

The [system notice](../../wm/overlay/notice.c) is not a layer: one line
on LVGL's top layer for 1.2 s that nothing in it can take, so a tap and
the crown reach whatever is under it. Only window management shows it
([system surfaces](system-surfaces.md#system-notice)).

## Over everything

The [control center](control-center.md) covers the pages with a screen of its own. They have one, the
root's, the menu's and the applications' together: `layer_screen()`. Whoever builds something
among the pages asks for that and not for the screen that is loaded, which may be the one over it.

What comes over the pages needs them at rest: a picture of them is taken, and they must not
move on behind it. `launcher_settle()`, `pm_settle()` and `tr_finish_all()` bring what moves to
where it was going, at once. As the pages are seen again the layer on top is told
(`layer::uncovered`), and says anew which pictures it needs.

A page that has a use for a bright screen, as the flashlight, asks with `wm_display_override()`.
The setting stays as it is. The port asks for the result in each turn (`wm_display_brightness()`),
and whoever has asked takes it back, also in its `layer::dark`.

## When the screen goes dark

The screen that lights again shows what the user left, but for what was there for
the moment only. A layer says which it is: `layer::dark` takes the layer off the
stack at once, without a motion. The layer stack calls it, from the top down, when
`system/screen` says that the screen is off. So no layer follows the screen for that
itself, and the port knows none of them.

| Goes with the light (`dark`) | Stays |
| --- | --- |
| The face picker, the power menu, the battery panel, the phone panels, an alert, the control center | The root, the launcher, an app and its pages, a system surface |

A picker or a menu asks something of a user who looks. A screen that lights on a
sleeper's arm must not leave one open for the rest of the night, for the next touch
to answer. A panel that is still wanted comes again by its own topic once the
screen is lit.

The finger's press ends with the light too, and what lies on the glass as the screen
lights does nothing until it lifts ([contacts at rest](graphics.md#contacts-at-rest)).

## The grid of the launcher

The launcher has one icon for the watch face, the first, and one for each
destination of the catalog, in its order, and nothing else. The
[grid](../../gui/include/gui/honeycomb.h) places them by one rule for any
number of icons:

- The first icon is in the middle of the screen, however many there are, and the
  others in rings around it. A ring starts at the right and goes clockwise, so
  that two icons stand side by side, three as a triangle and seven as a full
  ring. No icon moves to another place as others come after it.
- A group that is seen whole at the normal size, clear of the lens at the
  screen's edge, is not panned: a finger pulls it and it springs back. On a
  screen of 410x494, and on one of 412x496, that is up to seven icons.
- A larger group is panned.

Where the grid rests does not depend on how many icons there are:

- The home place is the one with the first icon, the watch face, in the middle. The
  launcher opens there every time.
- An application that was opened from the grid has its icon in the middle from
  then on, where its page has grown out of it and goes back into it. So has one
  that is opened behind what covers the screen, as Settings from the
  [control center](control-center.md): it is [launched](../../wm/include/wm/navigation.h)
  as if from its icon.
- That holds until another application is opened, a larger group is panned, or the
  launcher closes to the watch face.

| Input | A group seen whole | A larger one |
| --- | --- | --- |
| Finger drags | Follows less than the finger and springs back to where it rested | Pans, and coasts on |
| Tap on an icon | The icon slides to the middle at once, while its page is prepared, and opens from there. The page returns into it there, and the grid stays | The same |
| Crown turns out | An overview about the middle | The same |
| Crown turns in | The page of the icon in the middle grows out of it and opens: at the home place the watch face's | The same, with the icon nearest to the middle |
| Crown press | Opens the watch face, whatever a finger or a turn is doing: at the home place at once, elsewhere as by a tap on its icon, which slides to the middle first | The same, from out of sight too |

A launch that is given up as its icon still slides takes the grid back to where it
was. One that is taken back as its page grows leaves its icon in the middle, as an
application that is left does. One whose page cannot be built takes a group that is
seen whole back to where it rested, and a larger one stays where it is. A second press
of the crown takes the way to the watch face back in the same manner.

A turn chooses its icon as it takes the grid from its size
(`honey_target()`) and keeps it until the grid is back. From the zoom at which
the page starts to show, the icon goes to the middle as the zoom goes on. Where
the grid is depends on the zoom alone: a turn taken back, or picked up again on
the way, ends exactly where it started.

An icon is a tile with the symbol its descriptor names, or the first letter
of its title. An unavailable destination has the same drawing on a dim tile,
and does nothing.

## Back and interruption

Inspect the top overlay and nested page before diagnosing a launch return.
An app's child page can unwind while its parent remains active. The edge
swipe, a control's `close="true"`, `pm_back()` and `pm_close()` take the top
nested page off by the same slide, as [close a page](system-surfaces.md#close-a-page)
describes. However a page opened over another ends, a system surface that asks
is [told once](system-surfaces.md#know-that-a-page-closed). Leaving a
launcher destination reveals the grid with its icon in the middle. The face shortcut
uses the system face path. A press on the root opens the menu, and a press
on a launched app or a nested page returns to it, through the
`nav_menu_ops` the launcher registers with navigation. During [a visit](#a-visit) it returns to the
root's page instead. While the menu is on
top, its layer takes both press and rotation, including phase-level input
for continuous motion. An app's layer stays on top until its shrink ends,
so a press during the leave reaches the menu and reverses it.

For an off-center tap, the launcher starts a grid slide on release while
navigation prepares the first page. The aperture opens only after the
grid arrives and the page is ready. A crown press during the slide
returns to the starting viewport. A press during expansion closes the
aperture over the icon, which goes along if the grid goes back to its size
meanwhile. [The grid of the launcher](#the-grid-of-the-launcher) says where it rests.

A tap during a crown turn takes over at the current scale. Slide to the
selected tile at that same scale. On cancellation, finish reversing the
slide before restoring the resting scale. Running both position writers
at once would move the target underneath the gesture. A crown press is such a
tap on the clock's icon.

The crown opens the icon it zooms to as soon as its preview is large enough,
without waiting for the crown to rest. The grid stays as it is seen at that
moment, under the page that grows out of it, and goes back to its resting
scale once it is covered or the opening is taken back.

The page shows in its icon well before that, so its picture has to be there
by then. The launcher names the page of the destination a turn would open as the
menu opens, and whenever the grid comes to rest, and has its
[still](graphics.md#pages-at-rest) made ready (`gui_still_next`). It does so
only for a page that exists already: it starts no app and builds nothing for
it. A page that has to be built first gets its picture in steps under the
zoom. One that comes late starts as large as the icon and catches up with the
zoom, so that no page appears large at once. A launch that begins without its
picture says so in the log, with the slot, for how long the picture has been
asked for, and how many strips of it are drawn.

The top layer can request `keep_visible` for an operation that requires
a continuously visible screen. Removing or covering that layer releases
the protection automatically. A destination that is looked at for minutes
without a touch says so with `wm_display_watch()` instead, which
[leaves the wrist its say](power-management.md#what-counts-as-use).
Modal input also takes priority over
wrist dismissal. The GUI thread [resolves the display action](../../wm/display/)
and leaves device changes to the port.

Exercise tap, partial crown rotation, reverse, rapid press during opening,
app exit and repeated return. Check the visible page, foreground identity,
viewport and remaining references. See [graphics](graphics.md) for the
lifetime of captured pixels during these operations.
