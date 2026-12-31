# Crown input and haptics

WM routes each crown event to the top layer. Pages use the loader's
`gui_crown_turn()` to scroll and adjust a `Picker`. The loader and the
honeycomb launcher both request feedback from the haptics service.

## Problem

Before layer input routing, `ports/port_default.c` handed every crown turn
to the launcher's rotation and every crown press to `launcher_press()`. The
launcher was therefore the only consumer of crown input:

- `launcher_press()` (`wm/launcher/launcher.c`) concentrated overlay
  dismissal, launcher motion reversal, returning from an app, returning to
  the face and opening the launcher into one function.
- Turning the crown inside an app shrank it back into the honeycomb, and
  turning it on a face could trigger launcher behavior.
- Pages could not scroll a list (such as Settings' About page) or adjust
  numeric fields (such as Settings' Date & Time page) with the crown.
- Nothing provided haptic feedback, although the board's vibration motor
  already had a Zephyr haptics driver
  ([haptics_gpio_erm.c](../../drivers/haptics/haptics_gpio_erm.c)).

## Ownership

| Layer | Responsibility |
| --- | --- |
| `drivers/`, `screen/` | Zephyr input events: wheel steps, quarter phases and keys. Unchanged. |
| `ports/` | Forward crown and key input to one WM entry, and say when either key goes down and comes up. No launcher calls. |
| `wm/` | Tell a turn from what a press turns the crown by. Route each event to the top layer's handler alone. |
| `gui/loader/` | Choose the active crown target of an XML page (`crown.c`), move what scrolls (`scroller.c`) and what a `Picker` offers (`wheel.c`), and have both felt. |
| `services/haptics/` | Sole owner of the motor; handles `haptics/play` and `haptics/score`, enforces rate limits and suppression rules. |

## Layer input routing

`struct layer` ([layer.h](../../wm/include/wm/layer.h)) has one optional
input handler for the events declared in
[input.h](../../wm/include/wm/input.h):

```c
enum wm_input_kind {
	WM_INPUT_CROWN_TURN,
	WM_INPUT_CROWN_PRESS,
	WM_INPUT_SIDE_PRESS,
};

struct wm_input {
	enum wm_input_kind kind;
	int steps;   /* wheel detents, for WM_INPUT_CROWN_TURN */
	int phases;  /* quarter detents, for WM_INPUT_CROWN_TURN */
};

struct layer {
	const char *name;
	const struct layer_rule *rules;
	size_t nrules;
	bool keep_visible;
	/* Returns true if the event was consumed. */
	bool (*input)(const struct layer *layer, const struct wm_input *ev);
	/* The layer is on top again: the one above it went. */
	void (*uncovered)(void);
};
```

Further physical keys are added later as new `enum wm_input_kind` values.
Ports call `wm_input()` for crown and key events. WM delivers the event only
to `layer_top()->input`. If the top layer has no handler or
returns `false`, the event has no effect: WM never falls through to a lower
layer, never forwards unhandled input to a fallback owner and never uses a
central `if`/`else` that inspects which surface is on top. The one exception is
the [side key's press](#side-key).

### Side key

The side key's press goes the same way, as the key comes up before the hold that is the power
menu's. It is the one event that has an effect if the top layer leaves it, a rule of the key and
not of a layer: unless a modal layer is there,
[the control center opens](control-center.md#the-side-key), which says what each layer does with
it. What it opens registers itself with `wm_side_register()`, and hears by `wm_side_key()` that
the key is down, to have what the press takes ready by then.

`wm_input_press()` is true for a press of either key, for what both close: an alert, which waits for
no answer, and what the user has opened. A panel that waits for an answer leaves the side press, and
as such a panel is modal, the press then has no effect.

### Crown press

Crown press keeps the earlier user-visible behavior, but splits what
`launcher_press()` used to do across the owning layers:

| Top layer | `WM_INPUT_CROWN_PRESS` behavior |
| --- | --- |
| System overlay (`power`, `battery`, `picker`) | Closes itself. |
| [Control center](control-center.md#the-control-center) and its pages | The center closes, a page goes back to the buttons. |
| App (`launched`, nested `app`) | Calls `nav_menu_back()`: the app shrinks into the honeycomb. |
| Launcher menu (`launcher`) | Goes to the watch face from the grid's [home place](window-management.md#the-grid-of-the-launcher), and from any other brings the grid back there, whatever the crown or a finger is doing to the grid. A grid of few icons has the home place alone. While it opens or closes something, reverses that. |
| Root strip / watch face (`root`) | Calls `nav_menu_open()`: the launcher opens. |

Navigation owns `struct nav_menu_ops`
([navigation.h](../../wm/include/wm/navigation.h)), and the launcher
registers its `open` and `back` at start. `nav_start()` hands
`nav_menu_open()` to the root as its `press` operation and `nav_menu_back()`
to the page manager through `pm_set_press()`, so neither the root nor the
page manager names the launcher. Both operations are the menu's own press,
whose meaning follows the menu's state rather than the layer that asked.
A third, `launch`, opens an application from the menu without a motion, for what covers
the screen (`nav_menu_launch()`).
`wm_poll()` also returns an exited launch through `nav_menu_back()`.

An owner that animates across layers must keep one of its own layers on top
for the duration of the animation, so input continues to reach the owner
able to reverse or cancel it. The menu layer stays on top while an app
opens. The app's layer stays on top until its shrink into the honeycomb
ends, so a press during the leave reaches the menu through
`nav_menu_back()` and reverses it.

### A turn that belongs to a press

A finger that presses the crown turns it a little: before the press is seen,
while it holds the key down, and as it lets go. A contact of the encoder is a
quarter of a detent, so many presses come with one to three of them. None may
scroll a list, turn a wheel or zoom the grid, and none is felt: what the guard
holds back or drops reaches no layer, and only a layer asks for a pulse.

One guard behind `wm_input()` decides that for every layer and app
([`crown_guard.c`](../../wm/layer/crown_guard.c), the rules alone;
[`input.c`](../../wm/layer/input.c) gives it the time and the layer on top). A
port tells it the crown's key with `wm_crown_key()`, also for a press that only
wakes the screen. No page, overlay, launcher or port has a rule of its own.

| State | Begins | A contact of the crown | Ends |
| --- | --- | --- | --- |
| At rest | With the start, and as the others end | Waits: held | |
| Held | With the first contact from rest | Waits with those before it. All go on as one turn, turning, at four one way, a detent, and with one more the same way 70 ms (`CROWN_ON_MS`) or later after the first. If they cancel out: at rest | 350 ms after the first (`CROWN_HOLD_MS`). They go on as one turn: turning. A press drops them |
| Turning | With the first turn that went on | Goes on at once, as it came | 300 ms after the last contact, or after those that waited went on (`CROWN_REST_MS`): at rest. With a press |
| Down | With the key | Is dropped, however many come | As the key comes up: released |
| Released | With a press and again as the key comes up | Is dropped, as long as they are less than a detent. At four one way all go on as one turn: turning | After 200 ms (`CROWN_RELEASE_MS`): at rest |

- A press is never late and never dropped. It goes to the layer on top as it
  comes, whatever the guard holds.
- A turn from rest is whole, and begins with its fourth contact, or with the
  first one 70 ms or more after it began. Only less than a detent with nothing
  after it is 350 ms late. A turn of a detent or more at once, and one that goes
  on, is not late at all.
- The detents that the wheel counts say nothing here: it can stand so close to
  one that a single contact of a finger brings it over.
- What waits is for the layer on top as it began. If another one is on top when
  it is due, it is dropped, and a contact with another one on top begins a new
  wait. What waits is dropped as the screen goes dark.
- `wm_input()` returns false for a turn that waits or is dropped, as for one that
  the layer leaves. What waited goes to the layer from a timer of LVGL's, which
  exists only while something waits: an idle watch is never woken for it.
- The diary of use counts what goes on, once, and not what is dropped.

The times were measured on a watch as it is worn, by presses alone and by
presses among slow and quick turns:

| Measured | ms | Time |
| --- | --- | --- |
| From a finger's first contact to the key | 49 to 314, half of them more than 140 | `CROWN_HOLD_MS` 350 |
| From its first contact to its last the same way, before the key | 0 to 39 | `CROWN_ON_MS` 70 |
| Longest pause between two contacts of a turn | 182 | `CROWN_REST_MS` 300 |
| From the last contact of a turn to a finger's that came to press | 323 and more | `CROWN_REST_MS` 300 |
| From the key coming up to a finger's last contact | 0 to 121 | `CROWN_RELEASE_MS` 200 |
| From the key coming up to the first contact of a turn | 240 and more | `CROWN_RELEASE_MS` 200 |

A hold of 350 ms alone would delay every slow turn by as much. What tells the
two apart sooner is that a finger's contacts come at once and stop, and those of
a turn keep coming. With these rules no contact of those fingers turned
anything, and none of the turns' was lost. Half of the turns moved something
within 72 ms of their first contact, and all within 146. A hold of 100 ms alone
had 74 and 110, but let most of the fingers' turns through. A turn with an
even 100 ms from contact to contact, 0.4 s for a detent, begins with the second
one, and so does a slower one, later. With more than 350 ms between them the
first goes on by itself.

A press may also come while the crown really turns. A layer then never lets the
motion eat the press: the press does its work, and what is left of the turn
ends.

### Crown rotation

| Top layer | `WM_INPUT_CROWN_TURN` behavior |
| --- | --- |
| Launcher menu (`launcher`) | Zooms the honeycomb, contact by contact, and opens the watch face at the grid's home place, elsewhere the icon in the middle. |
| App, nested app page | Drives the page's active declared crown target, or ignores rotation. |
| Root strip with a face | Drives the face page's active declared crown target, or ignores rotation. |
| Root strip with an app cell | Drives that cell's active declared crown target, or ignores rotation. |
| System overlays | Drives the overlay's active declared crown target, or ignores rotation. |

Rotation never leaves an app and never opens the launcher from a watch face
(a crown press does both). A page or an overlay without a declared crown
target leaves a turn, and rotation never passes through to the layers below
it. A face that wants rotation declares a crown target like any other page.

Each layer gives a turn to the page it shows, and the page's loader state
decides what it moves:

| Top layer | Page that receives the turn |
| --- | --- |
| `root` | The middle cell's page, through a `turn` operation of `struct root_ops` that navigation implements. |
| `launched` | The launched app's page. |
| `app` | The page on top of the page manager's stack. |
| `power`, `battery` | The overlay's own view. |
| `picker` | None: the face picker is drawn in C and leaves turns. |

The page manager gives a turn to a page with `pm_page_turn()`. An
application page passes it to `gui_crown_turn()` with its view. A system
page passes it to its optional `turn` operation of `struct pm_sys_page`. The
face page implements that operation with the face tree it built. A system
page without the operation leaves turns.

The layer on top decides even while its page moves: a turn during a page
slide or an app's leave goes to the page of the layer on top, which scrolls
during the transition. While an app opens, the launcher menu stays on top
and takes the turn itself.

`gui_crown_turn(page, steps, phases)` takes the root object of a tree the
loader built. It returns `false` when the page declares no crown target, or
when neither its active nor its default target is visible
(`lv_obj_is_visible()`). Otherwise the page takes the turn even when the
target is already at its end. `steps` and `phases` describe the same turn at
two resolutions, as in `struct wm_input`: a crown without a phase axis sends
four phases per detent. `gui_crown_active(page)` reports the target a turn
would move now, without changing which one is active.

## Following the crown

The crown's encoder gives four contacts to a detent. They come close together
as it snaps from one detent to the next, and then none until the next one: at
four detents a second the contacts take about 30 ms and the pause after them
220 ms. Whatever moves by a fixed animation a contact, or by an ease towards the
newest target, shows that as a jump and a rest at each detent.

[`gui/follow.h`](../../gui/include/gui/follow.h) moves a position after the crown
at the pace of the turn. It measures the time from one detent to the next and
takes about that long to arrive, so that a slow turn is still on its way when the
next detent comes, and a fast one is followed closely. When the next detent is
overdue the turn is over and it arrives in the shortest time. It never passes
where the crown has got to, and a change of target keeps its speed. How closely a
position follows is a choice of what it moves: a grid without marks may lag more
to be even, a wheel of numbers less.

| Turn | An ease to the newest target, 44 ms | `gui/follow.h` for the grid |
| --- | --- | --- |
| 2.5 detents a second | 52 percent of the frames nearly still | none, the slowest at half of the mean speed |
| 4 detents a second | 30 percent nearly still | none |

LVGL's animations run for a fixed time to a fixed end. Restarted at each contact
they begin at rest again, which is the jump this is to avoid.

## Page declaration

`Scroll`, `Picker` (Janus XML's roller control, backed by LVGL's
`lv_roller`; see [Janus XML](ui-format.md)) and `Slider` accept these crown
attributes:

| Attribute | Values | Default | Meaning |
| --- | --- | --- | --- |
| `crown` | `true`, `false` | `false` | This object can receive crown rotation while its page is on top. |
| `crownDefault` | `true`, `false` | `false` | Initial active target when a page declares more than one crown target. |
| `crownStep` | pixels, `Scroll` only | `56` | Distance per detent; a contact moves a quarter of it. |
| `crownSnap` | `none`, `item` (`Scroll` only) | `none` | `item` makes a detent the way to the next child, and settles on one. |
| `crownHaptic` | `detent`, `none` | `detent` | Haptic feedback while turning (`none` disables both `detent` and `edge`). |
| `crownHapticEvery` | `1` to `16` | `1` | Detents of the content, children of an item snap, options of a `Picker` or steps of a `Slider` per `detent` pulse. |

Setting `crownStep` together with `crownSnap="item"`, or `crownHapticEvery`
together with `crownHaptic="none"`, is rejected by the page reader as
conflicting.

The reader applies these rules and reports the line of the element named:

| Case | Diagnostic |
| --- | --- |
| A crown attribute on any element other than `Scroll`, `Picker` or `Slider`, or `crownStep` or `crownSnap` on a `Picker` or a `Slider`, whose way for a detent is `step`. A root whose `as` is one of the three counts as that element. | `invalid attribute`, at the element. |
| `crownDefault`, `crownStep`, `crownSnap`, `crownHaptic` or `crownHapticEvery` on an element without `crown="true"`. | `conflicting properties`, at the element. |
| `crownStep` outside 1 to 4,096 pixels, or `crownHapticEvery` outside 1 to 16; both also accept a `#` Number. `crownSnap` other than `none` or `item`, or `crownHaptic` other than `detent` or `none`. | `invalid value`, at the element. |
| `crownStep` with `crownSnap="item"`, or `crownHapticEvery` with `crownHaptic="none"`. | `conflicting properties`, at the element. |
| More than `UI_CROWN_TARGETS` (8) crown targets in one document. | `page limit exceeded`, at the ninth target. |
| Several crown targets and no `crownDefault="true"`. | `invalid attribute`, at the second target. |
| A second `crownDefault="true"`. | `duplicate identifier`, at the second default. |

A component included with `Use` declares no crown target: crown targets
belong to the page, and a component used twice would declare two defaults.
The reader validates each document alone, so the view builder fails the
`Use` of a component whose document declares a crown target.

### Turning a target

- A `Scroll` moves along its `direction`, horizontally for `row`, otherwise
  vertically, by the `phases`: `phases × crownStep / 4` pixels, a positive turn
  toward the end of the content. `steps` plays no part. With
  `crownSnap="item"` four phases are the way to the next child.
  [How content moves](#how-content-moves) says what the content does with that.
- A `Picker` moves its options by the `phases`, as a [wheel](#wheels), to the
  first and last option, or round with `wrap="true"`. `steps` plays no part.
  Each option that comes to the middle sends one `LV_EVENT_VALUE_CHANGED`, so
  `onChange` carries every value the user sees go by, by crown or finger; of
  several in one frame the last. A turn at the end changes nothing and sends
  nothing.
- A `Slider` moves its value by the `phases`, four to a `step`, a positive turn to
  greater values ([sliders](#sliders)).

A `Picker` and a `Slider` emit the same `onChange` for the crown as for a finger, so
applications write no crown code. The runtime gains no crown call or event: an app reacts to an
`onChange` or to a `Scroll` position binding.

### How content moves

Whatever scrolls by design has one scroller
([`gui/loader/scroller.c`](../../gui/loader/scroller.c)), whoever wrote the page
and whether or not the crown turns it. That is a `Scroll`, a `List`, a page whose
`as` is one of them, and any element with `scrollable="true"`. LVGL lets every
object scroll whose children happen to go past it; such a one has neither the
scroller nor the [indicator](ui-format.md#the-scroll-indicator).

- **Crown.** The content [follows](#following-the-crown) the turn, closer than the
  launcher's grid, as text holds the eye. A turn of 2.5 detents a second used to
  show the content nearly still in half of its frames; now it does in one of
  twenty-five, and at 4 detents a second in none. At those speeds it is at most one
  detent behind, and at 25 detents a second less than two, which is 75 ms then. A
  fraction of a pixel is kept for the next turn.
- **Item snap.** The contacts take the content a quarter of the way to the next
  child each. Once the turn is over it goes on to the child that is nearest to
  the start of the viewport, or as far as the content allows.
- **Finger.** Within the content a drag and its throw are LVGL's. While a finger
  drags, a turn of the crown does nothing. With `snapY` or `snapX` the throw ends at the
  beginning of a child, with `onePage="true"` at the next one at most, however fast the
  finger was. A turn during such a throw goes on from where the content is.
- **Past an end** the content goes on, ever less: where it has been taken by `d`
  pixels it shows `d × r / (r + d)`, with `r` a third of what shows of it. A
  finger holds it there, and so does the crown until the next detent is overdue
  ([`gui_follow_turning()`](../../gui/include/gui/follow.h)). Then it comes back
  by itself, in about a third of a second from anywhere, at the speed it had as it
  was let go of. A throw that runs into an end goes past it by its speed, by half
  of `r` at most. Beyond the content there is only what lies behind it. A turn back
  in starts from the end at once, however far the crown was turned past it. Under a
  finger that has not lifted the content stays with the finger.
- **Content that fits** has both of its ends where it is, so the crown pulls it out
  and it comes back. That is what
  [SwiftUI](https://developer.apple.com/documentation/swiftui/scrollbouncebehavior/automatic)
  has its scroll views do unless they are told otherwise, on the watch too. A
  finger does not move it: LVGL finds nothing to scroll there.
- **`elastic="false"`** has the content stay within its ends, for both.
- **At rest** nothing runs.

LVGL takes content past an end by a quarter of the way the finger goes, a constant
of its own, and shows it coming back by a fixed animation. No setting changes that
for one object. But it tells of each step with `LV_EVENT_SCROLL` before it draws
anything, and the scroller puts the content where it belongs then. It is the first
to be told, so the indicator and [the picture of a list](graphics.md#lists-on-a-picture)
only ever see the right place. Where LVGL tells nothing, as of a finger that moves
by a pixel, the scroller asks for the finger's place itself, in the frames in which
it holds the content past an end. A throw it ends by the object's own switch for
momentum. So LVGL needs no patch.

LVGL lays content that has changed out within its ends. While the content is past
one, the scroller puts it back there until it is let go of.

### Wheels

The options of a `Picker` have one position, a number of options with a
fraction, whoever moves them
([`gui/loader/wheel.c`](../../gui/loader/wheel.c)). What is seen, what is
selected, what the application is told and what is felt all follow from it, at
the moment an option comes to the middle.

- **Crown.** Turned slowly, six contacts are an option, which is a detent and a
  half (`CONFIG_JANUS_GUI_WHEEL_PHASES`): the first detent brings the next option at
  once, and a second one too many does no harm. Below 110 ms a detent the
  options go faster, down to three contacts each at 45 ms, to get through sixty
  minutes. The position [follows](#following-the-crown) at the pace of the turn.
  250 ms after the last contact it goes on to the nearest option.
- **Finger.** The options move by one for 44 px of the finger
  (`CONFIG_JANUS_GUI_WHEEL_FINGER_PX`), or for the height of a row where that is
  more. On the small rows of the date page one for one would change two options
  by the width a fingertip slips. The first 6 px move nothing. A throw goes on at
  the finger's speed and slows down evenly to an option. A tap above or below the
  middle brings the option under it. A finger that has moved to the side has
  neither tapped nor turned.
- **Ends.** Past the first and the last option the others are held back, up to
  two thirds of a row, and come back by themselves.
- **At rest** the position is a whole option and nothing runs.

LVGL's roller stays for the options, their look and their layout. It moves them
one for one by a finger, by a throw it works out as the finger lifts, and by an
animation of its own to a selected option. None of that can be switched off, so
the wheel puts the options back after each of the roller's events, and keeps the
value change of its lift from the page.

### Sliders

The value of a [`Slider`](ui-format.md#values-as-shapes) has one place on its bar, whoever moves it
([`gui/loader/slider.c`](../../gui/loader/slider.c)). What is seen, told and felt
follows from that place.

- **Crown.** A contact is a quarter of the `step`, and the bar
  [follows](#following-the-crown) it. The steps count from the value the turn began
  at, so 42 goes to 47 by 5, not to 45. 250 ms after the last contact the bar goes on to
  the nearest whole step. The last step to an end is as long as what is left. A turn back
  from an end counts from that end, and the first contact is seen.
- **Finger.** The value moves by as much of the range as the finger moves of the bar, a value
  at a time whatever the `step`. The first 6 px along the bar move nothing, and then
  the bar does not jump by them. A finger that goes past an end and turns back is
  followed from there. One that first goes the other way scrolls what is around the
  bar and never moves the value.
- **Both.** While a finger is down it has the value: a turn of the crown does nothing. The
  finger stops one that is on its way. One that is taken away, as by a page that closes,
  leaves the value where it is.
- **Gestures.** A drag along the bar belongs to it: no page or layer is asked for it. A
  drag that begins at the edge of the screen is the page's, as everywhere.
- **Felt** is the crown alone: a `detent` for each step as the bar passes it, and an `edge` once
  for a turn that goes on into an end by half a detent, as the bar gets there.
- **At rest** nothing runs. For the second in which the bar holds against `bind` there is one timer.

### Picker ranges and wrapping

Before ranges, `Picker` accepted only a static newline-delimited `options`
string, used 0-based option indices for `selected`, `bind` and `onChange`,
and always created LVGL's roller in `LV_ROLLER_MODE_NORMAL`
(`gui/loader/controls.c`). To express cyclic and numeric fields without
introducing a date-specific widget, `Picker` has these attributes:

| Attribute | Values | Default | Meaning |
| --- | --- | --- | --- |
| `wrap` | `true`, `false` | `false` | Cyclic stepping by touch and crown (`LV_ROLLER_MODE_INFINITE`). A wrapping `Picker` has no `edge`. |
| `min`, `max` | signed integers (`min <= max`) | — | Numeric range alternative to `options`. |
| `format` | one-integer `%d` format (e.g. `%02d`) | `"%d"` | Formats each value in a range `Picker`, using the same validation as `Label` `format`. |
| `maxBind` | integer subject name | — | Lowers the upper bound of a range `Picker` at run time, clamped to `[min, max]`. |

Rules and validation:

- Exactly one of `options` or the `min`/`max` pair is required on a
  `Picker`. Declaring both together, only one of `min`/`max`, or
  `min > max` is rejected by the page reader. `format` and `maxBind` are
  allowed only on a range `Picker` (rejected with `options`).
- The reader enforces an upper bound on generated options (`max - min + 1`)
  so option lists stay bounded in memory; the limit is at least 128 so
  years `2000`–`2099` (100 values) fit.
- For a range `Picker`, `selected`, `bind` and the `onChange` payload carry
  the numeric value itself rather than an option index; the reader checks
  that `selected` lies in `[min, max]`.
- When `maxBind` lowers the upper limit below the currently displayed value
  (such as switching from a 31-day month to February), the `Picker`
  displays the new limit and emits **no** `onChange`. The application owns
  the model and clamps its state itself, preserving
  `gui/loader/controls.c`'s invariant that only an event delivered to the
  application can change the underlying model.
- A general numeric range `Picker` is preferred over a date-specific
  control because clocks, alarms, timers, settings fields and third-party
  apps reuse the same mechanism.

The reader reports these diagnostics at the `Picker`'s line:

| Case | Diagnostic |
| --- | --- |
| `wrap` on any element but a `Picker`; `min`, `max` or `maxBind` on any but a `Picker` and the [shapes](ui-format.md#values-as-shapes) | `invalid attribute`. |
| Neither `options` nor `min`/`max`, or only one of `min` and `max` | `invalid attribute`. |
| `options` together with `min` or `max`; `format` or `maxBind` on an `options` `Picker` | `conflicting properties`. |
| `min` or `max` outside -9,999 to 32,767, `min > max`, or `selected` outside `[min, max]` | `invalid value`. |
| More than `UI_PICKER_VALUES` (128) values from `min` to `max` | `page limit exceeded`. |

`min`, `max` and `selected` accept a `#` Number. The bounds keep every
value within the six bytes of event payload that `onChange` already needs,
sign and terminating NUL included. A `format` on a range `Picker` needs no
`bind`, unlike a `Label`'s.

At run time the loader keeps each range `Picker`'s `min`, `max`, current
upper limit and format with the object and frees them with it:

- It generates the options from `min` to the limit with `format`, one per
  line, and gives them to the roller, which copies them.
- `bind` and `selected` select the option of the value, clamped to
  `[min, limit]`. `onChange` carries the value in decimal, signed; an
  `options` `Picker` still carries the index.
- A `bind` value shows at once, unless the user moves the options: from the
  first move of a finger on them, or a turn of the crown, until they are at
  rest. Then it waits, and the newest one shows. An application can so
  publish each value `onChange` told it, however late: none ends the motion
  or takes a later turn back. A finger that rests on the options does not
  move them.
- A `maxBind` change sets the limit to the subject's value clamped to
  `[min, max]` and regenerates the options. The displayed value stays when
  it is within the new limit and becomes the limit otherwise, and the
  change sends no `LV_EVENT_VALUE_CHANGED`. A value change of the `bind`
  subject that the new limit allows selects that value.
- A `wrap="true"` `Picker` uses `LV_ROLLER_MODE_INFINITE`. A crown turn of
  `steps` moves the selection by `steps` modulo the current option count; a
  turn that ends on the value it started from sends nothing. A non-wrapping
  `Picker` clamps as before.

#### Captions and neighbouring options

A page with several `Picker`s in a small space shows each as a field: its
value and what the value is, and the options beside it only in the field the
crown turns. These attributes of a `Picker` describe both:

| Attribute | Values | Default | Meaning |
| --- | --- | --- | --- |
| `caption` | text, as a `Label`'s `text` | — | Shown below the value while the `Picker` is not the active target. The other options show only while it is. |
| `captionTextStyle`, `captionTextColor` | text style, color | the `Picker`'s | How the caption is written. |
| `optionTextStyle`, `optionTextColor` | text style, color | the `Picker`'s | How the options above and below the selected one are written, with or without a caption. |

Separate attributes let the caption be lighter than the options, and the
options have tabular figures as the value does.

| Case | Diagnostic |
| --- | --- |
| Any of the five on any element but a `Picker` | `invalid attribute`. |
| `caption` without `crown="true"`, which would hide the options for good; `captionTextStyle` or `captionTextColor` without `caption` | `conflicting properties`. |
| A text style that is not a name, or a color that is neither `0x` and six digits nor a `#` Color | `invalid value`. |

A `Picker` with none of them looks as LVGL's roller does in the theme, with a
band behind the selected option. With any of them the band goes, and the
selected option has the `Picker`'s own text style and color, so `textColor`,
`focusedTextColor` and a `When` color it.

- **Rows:** the roller spaces its rows by the options' font and the
  `Picker`'s line spacing, and drags, throws and repeated pages follow that
  spacing. The selected option is centered in the field whatever the two
  fonts, at rest and while it turns. An option is drawn whole and in one text
  style: the `Picker`'s own within half a row of the middle, and the others'
  outside that. Its color goes over from one to the other on the way there.
  LVGL's roller would cut both styles at the edges of a band in the middle,
  so the loader draws the options itself. Where a field has room behind the
  options at rest, one that leaves fades out before the edge cuts it.
  Raise `lineSpacing` when the options come too close to a much larger value.
- **Caption:** the value and the caption are centered in the field together,
  the value with the same text style, alignment and place across as the
  roller gives it. Keep the top and bottom padding equal, as the roller
  centers on the whole field. The value follows `bind`, `maxBind` and the
  crown, and the caption the language. Both are the roller's children, made
  and freed with it. The roller's own text is transparent meanwhile and is
  still laid out, so the size of a `Picker` does not depend on which target
  is active. A `Picker` without a `width` is as wide as its options, and a
  longer caption wraps.
- **Choosing by touch:** a press makes a captioned `Picker` the target and
  brings up its options under the finger. A finger that lifts without moving
  along the options selects none of them, so a tap that chooses a field never
  changes it, and that lift sends neither `onChange` nor `onRelease`. A
  finger that moves turns the `Picker` at once, and the next tap selects the
  option it lands on.

### Multiple targets and selection

A page may declare one or more crown targets. Exactly one target is active
at a time:

- If a page declares a single `crown="true"` object, that object is the
  default active target (`crownDefault` is optional).
- If a page declares more than one `crown="true"` object, **exactly one**
  must carry `crownDefault="true"`. The page reader rejects a page with
  several crown targets and zero defaults, a page with more than one
  `crownDefault="true"`, or `crownDefault="true"` on an object without
  `crown="true"`, reporting a diagnostic.
- Tapping a crown target makes it the page's active target. `gui/loader/`
  owns this selection; the app writes no selection code. A press on the
  target itself (`LV_EVENT_PRESSED`) selects it, and so does a finger
  scrolling it: `LV_EVENT_SCROLL_BEGIN` while the scroll object of the
  active input device (`lv_indev_get_scroll_obj()`) is the target. A
  programmatic scroll never selects, including the crown's own animation,
  LVGL's animated scrolls and its layout adjustments. A tap on a clickable
  child, such as a row or a button, leaves the active target unchanged.
- There is no implicit search for a scrollable widget and no selection by
  object name.
- Hidden or not-yet-laid-out targets ignore rotation. If the active target
  becomes hidden, the page's default target becomes active again (provided
  it is visible and laid out).

### Active target styling

The loader marks the active crown target with LVGL's focused state
(`LV_STATE_FOCUSED`) and clears it from the previous target. Pages style the
active target through three presentation attributes mapped to
`LV_STATE_FOCUSED` alongside the existing `pressed*`, `checked*` and
`disabled*` attributes in `gui/loader/paint.c`:

- `focusedBackground`
- `focusedBorderColor`
- `focusedTextColor`

In a Janus tree, `LV_STATE_FOCUSED` means the active crown target and
nothing else. LVGL's click focus would otherwise add the state to any
pressed object outside a group and remove it from the previously pressed
one. The loader therefore clears `LV_OBJ_FLAG_CLICK_FOCUSABLE` on every
object it builds. Only the loader sets or clears the state, on the default
target when the tree is built and on each change of the active target.

The loader keeps a page's crown state with the root of its tree and frees
it when the root is deleted. Targets are deleted only with their tree.

### Worked examples

- **Single target (Settings About page):** a vertical `Scroll` holding
  label/value rows sets `crown="true"` (using the default `crownStep` of
  56 px, or an explicit pixel value). Because it is the only target on the
  page, it is active on open and needs no `crownDefault`.
- **Multiple targets (Settings' page for a new date):** three numeric `Picker`
  controls sit on one page: year (`2000`–`2099`), month (`1`–`12`) and
  day (`1`–`31` with `maxBind`, `crownDefault="true"`), all with
  `crown="true"` and `wrap="true"`. Tapping any
  field moves active selection and the focused highlight to that field.
  Turning the crown steps the active field and delivers `onChange` with the
  new numeric value; the page's owner, here the Settings controller,
  clamps the day to the selected month length and publishes the month's
  day count on `maxBind`; Set and Cancel commit or discard. The
  [page](../../assets/system/preferences/date.xml) adds captions and
  its layout to these targets.

```xml
<Resources>
  <Style id="field" background="0x1c1c1e" borderWidth="2" borderColor="0x1c1c1e"
      focusedBackground="0x10281a" focusedBorderColor="0x30d158"
      focusedTextColor="0xffffff" radius="14"/>
</Resources>
<Stack direction="row" gap="6" main="center" cross="center">
  <Picker id="year" style="field" min="2000" max="2099" wrap="true"
      crown="true" bind="edit.year" onChange="setYear"/>
  <Picker id="month" style="field" min="1" max="12" format="%02d" wrap="true"
      crown="true" bind="edit.month" onChange="setMonth"/>
  <Picker id="day" style="field" min="1" max="31" maxBind="edit.max_day"
      format="%02d" wrap="true" crown="true" crownDefault="true"
      bind="edit.day" onChange="setDay"/>
</Stack>
```

## Haptics

### Crown integration

Both `gui/` and `wm/` send the data center command `haptics/play` through
`dc_call()` with `at_ms = osal_time_ms()`, no callback and `DC_NO_TIMEOUT`,
without linking `services/` ([layers and dependencies](layers.md)). Of the
launcher's each handled turn sends at most one command. The SDK has no command for
applications to drive the motor.

For XML pages, a page declares only whether it wants feedback (`crownHaptic`,
`crownHapticEvery`), and `gui/loader/` asks for it on its behalf, as what the
crown moves passes its [marks](#pulses). A target with `crownHaptic="none"` asks for
neither `detent` nor `edge`. What is no target is not felt at all.

A finger is felt on a `Picker` as the crown is, as its options are small and lie under
the finger. A finger that scrolls has the content itself, so that neither its marks nor
its ends are felt. An Apple Watch gives [detents for turns of the
crown](https://developer.apple.com/design/human-interface-guidelines/digital-crown).

- **`Scroll`:** a mark is halfway through each detent of the content, counted from
  where the turn found it, whichever way it goes from there. With
  `crownSnap="item"` it is halfway to each child.
- **`Picker`:** each of its options is a mark, as it comes to the middle.
- **`crownHapticEvery`** makes every so many of them one `detent`.
- **`edge`:** the content of a `Scroll` gets to its end, with a turn of at least one
  whole detent. Less than that at an end where it rests is a bounce of the
  contacts. A `Picker` that does not wrap has half an option for
  that. An end is felt once, until the content has passed a mark again. A `detent`
  that would come so shortly before an end's pulse that the motor could not tell
  the two apart is left out, and otherwise the `edge` waits: it is never the one
  that is lost.

The [launcher](../../wm/launcher/launcher.c) requests feedback for zoom
and for reversing a launch initiated by the crown. Turns ignored during
tap or press transitions, finger drags or menu closing stay silent.

- The grid has one size it rests at. The crown zooms it without steps, out to an
  overview and in towards [one icon](window-management.md#the-grid-of-the-launcher).
  An overview stays for 1.2 s
  after the crown's last contact, a preview that has not opened for 0.3 to 1 s,
  and then the grid goes back to its size. A finger holds it for as long as it
  is down.
- The turn that takes the preview past 70 percent of the screen's width opens the
  icon at once. The page grows on from the size and the speed the preview has,
  while the crown may still turn. A whole detent back takes the opening back.
- `honey_rotate()` returns the signed change in zoom after clamping to
  `[-32, 28]` phases. Motion clears the boundary latch. Opposite phases
  cancel. When the accumulated change contains at least one whole detent
  (four phases), the launcher sends **one** `detent` for the event and
  retains the signed remainder. This also applies to turns queued while
  the grid opens. Reversing a crown launch resets the counters and
  requests a `detent`.
- A turn blocked at either end clears the motion remainder. Blocked
  phases accumulate separately. Four in the same direction request one
  `edge` and latch that end. The upper latch survives the handoff into
  `launch()`, including continued forward turns during expansion. Opening
  or closing the menu, a press of the crown, and touching the grid reset the
  launcher's feedback state: each ends the turn that was going on, and the
  next one's first detent is its own.

### Pulses

A pulse belongs to what the eye sees. Asked for as the crown turns, it came 60 to
200 ms before the wheel showed the next number. [`gui/ticks.h`](../../gui/include/gui/ticks.h)
gives what moves its marks, and asks for a pulse as the picture passes one:

- `CONFIG_JANUS_GUI_TICK_LEAD_MS` early, 15 by default, as a motor takes time to
  be felt. The [follower](#following-the-crown) knows where it will be by then.
- Not within `CONFIG_JANUS_GUI_TICK_GAP_MS` of the last one, 65 by default and more
  than the service's own interval. Marks that pass faster are felt every second
  or third, evenly.
- An end once, until a mark is passed again.

| Turn on About's list | As the crown turned | As the content passes |
| --- | --- | --- |
| 2.5 detents a second | 60 ms before the content was there | 16 to 20 ms before |
| 10 detents a second | 61 ms before to 35 ms after | 16 to 20 ms before |
| Its end, 9 detents | 178 ms before the content was there | 32 ms before |

The motor is a weight on a shaft that a GPIO switches on and off. The time of a
pulse can be right. How sharp it feels is the motor's.

### Haptics service

`services/haptics/` is the sole owner of the vibration motor, driving it
through Zephyr's haptics API. The watch hardware is a GPIO on/off ERM motor
([haptics_gpio_erm.c](../../drivers/haptics/haptics_gpio_erm.c)) with no
PWM or amplitude control and a driver-enforced `max-on-ms` cap.

The service sets the pulse widths and minimum start interval in Kconfig.
The initial values need confirmation on the watch.

| Pattern | Initial timing | Policy |
| --- | --- | --- |
| `detent` | 20 ms on | At most one request per turn that meets the movement threshold. |
| `edge` | 40 ms on | Once for a whole detent blocked at a non-cyclic boundary. |
| `alert` | 300 ms on | Something to be noticed without looking, such as a reminder. Never for input. |
| `search` | 300 ms on | A phone that looks for the watch, which asks for it again and again. The only one that is felt with `settings/haptics` off, as its wearer has asked for it. |

The [command](../../datacenter/include/datacenter/topics/haptics.h) `haptics/play` carries
a NUL-terminated `pattern` in eight bytes and the sender's 32-bit
`osal_time_ms()` in `at_ms`. Zero is a valid timestamp. The data center
copies the request. Callers can omit the callback and continue at once.
A reply timeout would still let the handler run, so it checks the age of
the request itself, independently of the GUI test clock.

All patterns share a 60 ms minimum interval. Measure it from the time
the backend confirms a successful start. Drop a request made inside
that interval, even if it arrives later.
Also drop a request while the motor is active or when the unsigned age
at dispatch is at least one interval. Use unsigned differences across
uptime wrap. A dropped request can neither extend a pulse nor start one
later. A failed start consumes no interval.

After stopping, reuse the pulse's delayed work item to forget the start once two
intervals have elapsed. By then even the youngest request from the blocked
interval has expired. This prevents an old timestamp from suppressing a new
pulse after a full 32-bit clock cycle of inactivity. A new start replaces
the pending expiry with its own stop. Expiry never touches the motor and
does not repeat while idle.

The handler replies once with no result bytes. An unknown or unterminated
pattern gives `DC_EINVAL`. A blocked
request gives `DC_EBUSY`. An unavailable motor or failed start gives
`DC_ENOENT`. Only a successful start gives `DC_OK`.

The system work queue serializes requests, state notifications and the
two delayed work items. Only code running on that queue calls the private
`haptics_set_enabled()` switch. A disable cuts the pulse before the
call returns, even if another callback enables feedback in the same
executor run. The service calls it with each `settings/haptics`, the state of the switch
[Vibration](system-surfaces.md#one-field-of-a-setting) in Settings, which the settings
service keeps over a restart; it is on until that is known. At dispatch, require
`system/screen` to be `DC_SCREEN_ON` and the latest `power/battery` level
to be normal or low. This leaves critical thresholds and hysteresis with
the power service. Missing state prevents playback. Disabling feedback or
receiving an off or critical state cuts a pulse short and cancels its
stop; `search` runs on when only feedback is disabled. Restoring eligibility leaves the motor idle, unless a score plays.

`haptics/score` plays a rhythm: the pulses of a round, each with its offset and its length, how
many rounds, and the uptime at which the first one begins, which may lie ahead or in the past. The
rules are those of [breathing](breathing.md#the-rhythm). [score.c](../../services/haptics/score.c)
works out which pulse is next, and in how many ms, from the score, the number of the last pulse and
the time now alone. So a pulse that comes late moves none after it, and one that would come more
than 40 ms late is left out. One that is in time ends a late one that still runs, but not a pulse
of `haptics/play`, which has the motor until it is over.

A second delayed work item waits for that pulse. It is scheduled exactly while a score plays and
its pulses may be felt: not without a score, nor with the switch off or a critical battery, and
it does not wake for a pulse that is left out. The dark does not count, as a rhythm is for closed
eyes. While a score plays, the start of a pulse is not forgotten in between, which would be a
third wake for each; the next one takes its place, and the end of the score has it forgotten. A
score without pulses ends the one that plays, and the pulse that runs if it is the score's. An
invalid one changes nothing and gives `DC_EINVAL`.

The service starts after the power profile and has no boot hold. An absent
motor leaves other services available. The Zephyr backend uses the same
`gpio-erm` driver on the watch and on QEMU, where the emulated GPIO makes
the output observable. Log each successful start on the simulator.
The driver keeps the pin's level through the watch's sleep by
[a constraint](power-management.md#ownership-at-the-sleep-boundary) that it holds while the motor
runs and at no other time.
The driver's time limit guards a missed stop. A stop can itself fail after
the driver has cancelled that limit. Retry once, then report a persistent
fault and inhibit further starts for the rest of the boot.

### Watch timing test

The HK10 Pro Max+ timing test runs once in a
[RAM image](../development/testing.md#the-ram-image).
It needs an idle watch, an active display and a normal battery reading.
The test owns the input sequence. The service and the driver retain sole
control of the motor. Normal images have no test hooks.

The test injects key and encoder events through Zephyr input after the
root starts. It observes the delivery to the layer on top separately, so a lost
event cannot count as a silent turn. The first half-turn waits at WM, as it
[may belong to a press](#a-turn-that-belongs-to-a-press), and its window is
longer than that. Two half-turns, a turn to the overview, two turns
against the stop and a turn back should give four starts in all. Each
action has a quiet interval for detecting extra or delayed starts.

Direct `haptics/play` requests on the same image isolate service policy.
One arrives after a detent stops but before the minimum interval ends.
It must be rejected without extending, queuing or replaying a pulse.
For a simulated critical reading, only the haptics service sees a changed
level in its private copy of a successful battery read. The test never
publishes a battery level or changes charging policy. A fresh request must
work again on the real reading. The last check waits for the display to
blank normally and requests feedback with `system/screen` off. Capture
the rejection and the absence of a start even when GUI timers are idle.

Bracket each real backend start and stop with kernel uptime readings.
Read the output enable and latch for the vibrator pin before and after
the operation. The SF32 GPIO input API reads the input register. The
test uses the same read-only output registers as the
[power audit](../../ports/hk10promax/pm/audit.c) to check what the
controller drove. Keep the call bounds and the tick resolution with the
results. Pair each rise with one fall and report widths and start
intervals. A missing edge, overflow or timeout invalidates the run.
These observations cover the drive signal. Electrical waveforms,
mechanical spin and perceived strength require separate measurements.

### Page crown test on the watch

A second test in a RAM image covers the feedback of XML pages on
the HK10 Pro Max+: from the Zephyr input event, through WM and the
loader's crown targets, to the pattern the haptics service starts. It
runs on the pages of `hello3`, the tests' application for the crown
([tests/apps](../../tests/apps/builtin.c)):

- Its home page is a `Scroll` whose content fits the screen.
- Its second page is a list longer than the screen. A `pickers` button
  ends the list.
- Its `pickers` page has two range `Picker` targets side by side.
  `hour` runs from 0 to 23 with `format="%02d"` and `wrap="true"`. It is
  the page's default. `level` runs from 1 to 5, does not wrap and has
  `crownHapticEvery="2"`. Both show the active target with
  `focusedBorderColor`. Two more targets below them, `month` and `day`,
  have captions. `day` runs from 1 to 31, wraps and starts at 28.

The motor timing test already measures the drive signal, so this test
does not read the vibrator pin. The two tests wrap the same backend
calls, so one image holds at most one of them. The page test needs an
idle watch, a lit display and a normal battery reading. It owns the input
and keeps the display lit by acting before the screen timeout. It sends
crown turns and presses through the `crown` device and the port buttons,
and touches through the chosen touch device, as the hardware does. A turn is a
number of contacts sent at once: four to a detent for a `Scroll`, and for a
`Picker` the six that are an option when it is turned slowly
([Wheels](#wheels)). Each event waits until the previous window has settled: what
it moves is at rest, the way past an end and back included, and the haptics
minimum interval has passed. No pulse can therefore be dropped or merged between
windows.
It also waits until no slide, page build or launcher motion is under
way and, with the root on top, until the root has built both neighbours
of its middle cell, so that a tap's page has opened and a swipe finds
the page it brings.

Link wrappers record, under a lock, each event `wm_input()` hands on to the
layer on top (`layer_input()`) with its time, that layer and the result, and
each `haptics_hw_start()`, `haptics_hw_started()` and `haptics_hw_stop()` call
with its time and pattern. A wrapper forwards each call once and logs nothing. When a
window closes, the test reads on the GUI thread:

- the top layer, the root strip's middle cell (`root_current()`) and the
  page depth;
- the page's active target (`gui_crown_active()`), named by its XML `id`,
  and whether only that object has `LV_STATE_FOCUSED`;
- the target's value: a `Scroll`'s scroll position in pixels, or a
  `Picker`'s value;
- each pulse started in the window, with its pattern and width.

A window passes when the event was delivered once with the expected
result, the target and value match, and the expected pulse started with a
width within one tick of the profile. Where the turn is longer than a detent
or an option, "+" in the table, there may be more: the last is the one
named and those before it are detents, as how many of them a motor can tell
apart depends on the frames. A start outside every window, including during
swipes and taps, fails the run. The sequence is:

| # | Page | Event | Taken by | Target, value after | Pulse |
|---|---|---|---|---|---|
| 1 | face | turn, 1 detent | ignored | — | none |
| | | four swipes to `hello3` | | | none |
| 2 | home | turn, 1 detent | root | root, 0 | edge |
| 3 | home | turn, 1 detent | root | root, 0 | none |
| | | tap `next` | | second page | none |
| 4 | second | turn, 2 detents | app | root, 112 | detent + |
| 5 | second | turn, 40 detents | app | root, end | edge + |
| 6 | second | turn, 1 detent | app | root, end | none |
| 7 | second | turn, −1 detent | app | root, end − 56 | detent |
| 8 | second | turn, 1 detent | app | root, end | detent |
| | | tap `pickers` | | `pickers` page | none |
| 9 | pickers | none | — | `hour`, 0 | none |
| 10 | pickers | turn, −1 option | app | `hour`, 23 | detent |
| 11 | pickers | turn, 1 option | app | `hour`, 0 | detent |
| 12 | pickers | tap `level` | — | `level`, 1 | none |
| 13 | pickers | turn, −1 option | app | `level`, 1 | edge |
| 14 | pickers | turn, −1 option | app | `level`, 1 | none |
| 15 | pickers | turn, 1 option | app | `level`, 2 | none |
| 16 | pickers | turn, 1 option | app | `level`, 3 | detent |
| 17 | pickers | turn, 2 options | app | `level`, 5 | detent + |
| 18 | pickers | turn, 1 option | app | `level`, 5 | edge |
| 19 | pickers | tap `day` | — | `day`, 28 | none |
| 20 | pickers | turn, 1 detent | app | `day`, 29 | detent |
| 21 | pickers | turn, 3 options | app | `day`, 1 | detent + |
| 22 | pickers | crown press | app | leaves the app | none |

"end" is the second page's last scroll position, read when its window
closes. Rows 2 and 5 pull content past its end, from where it comes back, and
rows 3 and 6 show that the same end is felt once. Rows 7 and 8 show that
motion clears that. Rows 10 and 11 show that a wrapping `Picker` goes round
without an edge. Row 12 shows that a tap on a target selects it silently.
Rows 15 to 17 show `crownHapticEvery="2"`: every second option is felt. Row
19 shows that the tap that selects a captioned `Picker` leaves its value
alone, and row 20 that one detent from rest brings one option.

The run starts 5 s after the root. It logs a line for each window and
ends with one `crown pages test: pass:` or `crown pages test: FAIL:`
line. That line counts failures, windows and pulses. A failed
precondition, a missed settle, a dark panel or a full trace fails the
run. Normal images contain none of the test. The test covers the drive
request and its timing, not the feel of the motor or a physical crown.

The sequence is the table `crown_pages` of the watch step runner in
`tests/support/`, which other watch tests share. An image built with
`-DJANUS_TEST_RAM_STEPS=crown_pages` runs it; the
[testing guide](../development/testing.md#step-tables-on-the-watch)
lists the tables and how to add one.

## Native facilities considered

LVGL's encoder input device and `lv_group` deliver `LV_KEY_LEFT`,
`LV_KEY_RIGHT` and `LV_KEY_ENTER` to a focused object:

- `lv_roller` handles left/right keys, but a scrollable container in an
  `lv_group` moves focus among children instead of scrolling by pixel
  distance or snapping by child item, and `lv_group` has no detent step
  size, cyclic vs. non-cyclic edge distinction or haptics hooks.
- `lv_group` uses encoder press (`LV_KEY_ENTER`) to toggle between
  navigation mode and edit mode, and its focus cycle competes with touch.
  On this watch, touch directly taps a target to select it, and a crown
  press belongs exclusively to WM layer routing (dismissing an overlay,
  returning to the launcher or returning to the face) rather than toggling
  LVGL edit mode.

Janus therefore keeps crown routing in WM and target selection in
`gui/loader/`, while reusing LVGL's `LV_STATE_FOCUSED` solely as a visual
style state driven by the loader's active-target pointer and LVGL's native
option stepping for `Picker`.

## Effects on existing behavior

- Rotating the crown on a watch face no longer starts the launcher zoom.
  Launcher crown scripts open the menu with a crown press instead.
- After stage B1, frame-rate replays are rerun on the watch starting from a
  crown press to establish a new baseline; earlier U7 numbers are not
  comparable.
- [Honeycomb launcher](../../wm/launcher/AGENTS.md) and
  [window management](window-management.md) describe press and rotation
  through `struct layer`'s `input` handler.

## Verification

- `tests/wm/test_input.c` (implemented): routing to `layer_top()` only;
  missing handler or `false` return produces no effect and never falls
  through; `WM_INPUT_CROWN_PRESS` on the root, launched and nested app
  layers reaches the registered menu operations; no operation registered
  leaves the press. A turn reaches the root's middle cell and no
  neighbour, a system page's `turn` operation with its own view, the
  launched app's page rather than the root's middle cell, and the page on
  top of the stack rather than the one below. The tests' application `hello3`
  declares crown targets on each of its pages for these checks.
- `tests/wm/test_crown_guard.c` runs the [rules of the guard](#a-turn-that-belongs-to-a-press)
  alone, both ways round and across the wrap of the clock. `test_input.c` checks
  them behind `wm_input()`: a slow contact late but whole, a turn that goes on not
  late, a layer that changes while a turn waits, the screen going dark, and that
  no timer is left. Then it presses the crown as a finger does, with twelve
  orders of contacts before, during and after the press, over the root, a
  launched app, a nested list, an overlay and a `Picker`. The target must stay
  where it is in every frame, and the press must do its work once.
- `tests/wm/test_launcher_haptics.c` checks a real turn without a handler
  (`DC_ENOENT`), then counts requests and checks their timestamps, patterns
  and silence across reversals, boundaries, presses, touch and transitions.
  It presses with such contacts too, as the menu opens, closes, turns back and
  slides to the clock: the grid keeps its size and no pulse is asked for. WM has no link dependency on `services/`.
- `tests/gui/test_source.c` (implemented): crown, focused-state, haptic and
  `Picker` range/wrap attribute validation; single target without
  `crownDefault` accepted; multiple targets with one `crownDefault="true"`
  accepted; multiple targets with zero or two `crownDefault="true"` rejected;
  `crownDefault="true"` without `crown="true"` rejected; `crownStep` with
  `crownSnap="item"` rejected as conflicting; `crownHaptic` (`detent`, `none`)
  and `crownHapticEvery` (1 to 16) rejected without `crown="true"`, out of
  range or when `crownHapticEvery` appears with `crownHaptic="none"`; `Picker`
  rejected when `options` and `min`/`max` appear together, when only one of
  `min`/`max` appears, when `min > max`, when `max - min + 1` exceeds the
  option cap, when `selected` is outside `[min, max]`, or when
  `format`/`maxBind` appears with `options`; the caption and option look of a
  `Picker`, each value accepted and each case rejected.
- `tests/gui/` (`test_crown.c` and `test_picker.c`, implemented): tapping
  selects active target and moves `LV_STATE_FOCUSED`; `Scroll` moving by
  distance (default 56 px and explicit `crownStep`) and by item; `Picker`
  options and `onChange` (index semantics for `options`, value semantics for
  `selected`/`bind`/`onChange` on range `Picker`); `wrap="true"` goes round without
  an `edge`; `wrap="false"` and `Scroll` send `edge` once at each end until they
  have moved away; `crownHaptic="none"` sends nothing and `crownHapticEvery` a
  pulse in so many marks; `maxBind` lowering below the shown value updates the
  display without emitting `onChange`; loader sends `haptics/play` via data center
  with no `services/` link dependency; hidden or unlaid-out target ignores
  rotation; hiding the active target restores the page default.
  A captioned `Picker` is checked on its pixels: caption or neighbouring
  options as the target moves, the value's place in the field at rest, turned
  and dragged, a choosing tap that changes nothing, and the caption through a
  `bind`, a `maxBind` and a language change, with its memory back at the end.
- `tests/gui/test_scroller.c` moves content as a mechanical crown and a finger
  do, down and across: past both ends, where a finger's place is on the curve at
  every report, also at a pixel each; back at the end exactly, in 0.4 s at most
  and never farther in; a throw across an end; content caught on its way back by a
  finger and by the crown; a finger that a gesture takes away; `elastic="false"`;
  content that changes while it is out; content that fits; each number of contacts
  of an item snap; every pulse against the frame in which the content passed its
  mark; the picture of a list through the rests of a slow turn; and pages deleted
  in each of these states. `test_follow.c` and `test_wheel.c` check the follower and
  the options of a `Picker`.
- `tests/services/test_haptics.c` (implemented): `detent`, `edge`, `alert` and `search` playback
  via `haptics/play`, minimum-interval drop (not queued), blank-display
  suppression, `DC_BATTERY_CRITICAL` suppression, service-held disable switch
  and command schema. Check the application boundary separately in
  [runtime dispatch](../../runtime/calls.c). Publication is limited to
  the application's own state topics and there is no command call.
- QEMU bridge (implemented for routing): `x crown` echoes the layer on top
  and whether it took the event. The launcher scripts check that the face
  ignores rotation, a press opens the launcher, overlays close on a press
  and leave turns, an app returns to the menu, and a press during a nested
  app's leave reverses it.
- The simulator's page (implemented): `c N` and `k crown|side down|up` move the crown's contacts
  and the keys' pins of the emulated board, so that a turn or a press takes the whole way from the
  interrupt on. The CTests `qemu_sim_keys` and `jbm_q_keys`
  [cover both programs](../development/testing.md#the-simulators-page).
- The QEMU [crown_pages script](../../tests/scripts/crown_pages.bridge)
  and [checker](../../tests/scripts/crown_pages.cmake) pair each of thirteen
  events with its acknowledgement and any simulated motor start. The face
  ignores rotation. The first pull on `hello3`'s home page requests an edge, the
  repeat stays silent, a turn down its second page requests detents, one past the
  end of that an edge last, and one on the captioned `day` of its `pickers`
  page a detent. Two shots show that page before and after a tap makes `day` the
  target. After the press, only the second half-turn on the launcher
  completes a detent; the first waits, as it may be a press's. A large turn to the overview produces one detent, the
  next blocked turn one edge, its repeat none and the turn back one detent.
  This checks eight starts and five silent actions. It cannot measure motor
  duration on a watch.
- The QEMU [settings_press script](../../tests/scripts/settings_press.bridge)
  presses the crown on Settings' About page with contacts around the press. The
  frames before it are the same as at rest, and the launcher's after it the same
  as after a press alone.
- The [page crown test](#page-crown-test-on-the-watch) repeats the
  `hello3` part on the HK10 Pro Max+ and adds the end of its list and
  its `pickers` page: wrapping, a tap that selects a target, an end, the
  cadence and a clamped turn. It checks each window's delivery, active
  target, value and pulses on the watch.
- Planned QEMU coverage for Date & Time includes switching targets on tap,
  wrapping values and clamping days.
