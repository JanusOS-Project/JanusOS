# The side key and the control center

A press of the side key opens the control center over whatever is on the screen: a few
large buttons for what is wanted now and then and quickly. Another press closes it. On the watch
face a [finger that goes up from the lower edge](#a-finger-from-below) brings it, too.

## The side key

The side key gets an event of its own, as the crown has:

```c
enum wm_input_kind {
	WM_INPUT_CROWN_TURN,
	WM_INPUT_CROWN_PRESS,
	WM_INPUT_SIDE_PRESS, /* the side key was pressed and let go */
};
```

The port sends it as the key comes up, if it was not held long enough for the power menu. A press
on a dark screen only lights it, as with the crown. Holding the key stays the power menu's, which
needs no layer's consent. The port also tells that the key goes down (`wm_side_key()`): the press
may come, and what it takes is [made ready](#from-the-press-to-the-first-frame) meanwhile.

`wm_input()` gives the event to the top layer first, as every other. A layer takes it to
close itself: the control center, an alert, the face picker. The crown and a finger have no
meaning that all layers share, so an event that its layer leaves has no effect. The side
key has one: **a side press that the top layer leaves opens the control center**, unless a
modal layer is there. This is a rule of the key, in `wm/layer/input.c`, given to it as a
function (`wm_side_register()`) as the menu's operations are given to navigation. Nothing there
knows a page or the control center by name.

**A side press answers no question.** A panel that waits for an answer is modal and leaves the
press, so that it has no effect at all: whoever wants the center while the watch asks something
neither refuses it unread nor loses it behind the center. The crown and the panel's own
buttons are what answers.

| On top | A side press |
| --- | --- |
| The watch face or an application of the strip, a launched application, a page over one, Settings, Steps | Is left: the center opens |
| The launcher | Is left. What moves is where it was going first |
| A number to compare with a phone or a web page, asked, on its way or just answered | Nothing. The question stays, and nothing is sent |
| The search for the watch | Nothing. It goes on ringing until its button or the crown ends it |
| The battery panel, whether it offers to save power, warns or was asked for | Nothing |
| The power menu, the one question before the watch is turned off or restarted | Nothing |
| An [alert](alerts.md), which tells something and asks nothing | Closes it, as the crown does |
| The face picker, which the user has opened | Closes it, as the crown does |
| The control center, a page of it | Closes the center |
| The flashlight | Goes back to the buttons, as any press does |
| A [notice](system-surfaces.md#system-notice) | Is no layer: it stays, and what is under it decides |

A press whose key went down before a modal layer came up has no effect on that one: whoever pressed
has not seen it yet. The hold of 3 s is not a press: it brings the power menu over everything, the
center too, and any other panel makes way for it. [JBM](boot-manager.md) and its questions know
nothing of all this.

## The control center

It is a layer of its own in `wm/control/`, not a page of any stack: what is under it stays
as it is, goes on running and comes back unchanged. It has a screen of LVGL's to itself, which
is loaded in the place of the pages' (`layer_screen()`) while the center is open. So nothing
of the pages is drawn under it, hidden or told of it. The screen is 410×494.

- **Ground**: a still picture of the screen as it was, blurred and darkened. It is
  [made once](#the-blurred-ground) as the center opens and is not updated.
- **Top line**: the battery on the left, the clock on the right as in Settings. It scrolls with the
  buttons.
- **Buttons**: two in a row, capsules of 160×100 px with an icon. Do Not Disturb has the time
  under its icon while there is one to tell; the others have no word. A button that is on is
  filled with its color; one that is off is a translucent light gray, and one that can do nothing
  now has a faint icon. Under a finger a button gets smaller, and springs back as it is let go
  (`pressedScale`).
- They are a list as every other: what does not fit, the last of the seven, comes with the crown
  and the finger.

| Button | On, color | A tap |
| --- | --- | --- |
| Do Not Disturb | [`quiet/now.look`](quiet.md#what-a-control-shows): filled violet with the time it ends, light gray with the time it will turn on, or off | Turns it off, or opens the choices |
| Vibration | `settings/haptics.on`, red | Switches it. On is felt |
| Power saving | `power/saver`, yellow. Faint while it is not to be had, as on the charger | Switches it, or says why not |
| Flashlight | | A white screen at full brightness. Any press or a tap ends it, and the brightness is what it was |
| Find phone | While it rings, green. Faint unless [`phone/features.ring`](phone-features.md#the-topic) is ready | Rings it for 10 s (`phone/find`), or ends that. On a faint one a notice says why it cannot |
| Brightness | | Opens a bar with the crown on it |
| Settings | White while it opens | Opens Settings behind the center, which [then goes down](#coming-and-going) |

The order is fixed. Buttons show what the services say, and are followed while the center is
closed, too, so that it opens as things are.

**A tap shows at once.** The button turns under the finger and the service is asked. Its answer
decides: what it has published is what shows from then on. An error, or none within 2 s, turns
the button back with a notice; the phone, which is asked over the air, has 5 s. One question of
a button is on its way at a time. A tap meanwhile turns the button again, and what is wanted by
then is asked for once the first is answered.

### A finger from below

On the watch face a drag up that begins in the lowest 120 px draws the center up. Its upper edge is
under the finger, and it goes on or back as that lets go, as a page does ([drags and
presses](graphics.md#drags-and-presses)).

- **On the watch face only**, with nothing over it. An application of the strip, the launcher,
  Settings and every panel have the lower edge for themselves. It is a rule of the root's
  (`struct root_ops`), and navigation gives it to who has registered for it, with the face in the
  middle (`nav_rise_register()`). Neither knows the center.
- **From farther in than an edge is otherwise** (`BELOW_PX` in [the root](../../wm/root/root.c),
  `struct layer`'s `reach`). A finger comes over the round rim of the glass, which sees it 30 to
  60 px further in, and another 25 if a report of a quick one is lost. Nor does it go straight: one
  that goes up to twice as far aside as up still draws the center up. Nothing else on the face is for
  a drag up. One that goes aside more than that is the strip's.
- **Made ready** from the moment the finger is there, unseen, in the first of the
  [steps](#from-the-press-to-the-first-frame) the key going down begins. A finger that is quicker is
  asked to wait (`GESTURE_LATER`).
- **Under the finger.** The center comes from below the screen, and the finger is above that by
  then: by as much as it went down above the edge, and by the way it has made meanwhile. The center
  catches up within 120 ms (`JANUS_GESTURE_CATCH_MS`), with each frame, and is under the finger to
  the pixel from then on, up, down and at rest. What the finger has done decides as it lets go, its
  way and its speed, wherever the center has got to. If it has let go already, the center comes by
  itself, up to half a second later.
- **A tap there is the face's**, also one that wobbles by the few pixels a trial begins at. What was
  made ready is given up as the finger lifts, goes along the strip or stays until it is a hold
  (`GESTURE_GONE`).
- **The keys while a finger has it**: the side key has it go on by itself, the crown sends it back.
  The finger is nobody's from then on.

### Its pages

The choices of Do Not Disturb, the bar of the brightness and the flashlight are pages of the
center: boxes on its screen, each with the ground behind it, that slide over the buttons as the
pages of an application do. They go back with the crown, a finger from the edge, the title or a
choice made.

- **Choices** are those of `quiet/choices`, asked for as the page opens and again with each minute. A
  choice that cannot be made is dim, says why and takes no tap. Without an answer the page does
  not open, and a notice says so.
- **Brightness** is a [`Slider`](ui-format.md#values-as-shapes) from 5 to 100 percent, 5 for each
  detent, on `settings/display`. One value is on its way to the settings at a time, and then the
  newest.
- **Flashlight** has the screen as bright as it can be (`wm_display_override()`), which neither
  the setting nor the battery saver hears of. It is given back on every way out, before the page
  moves, and as the screen goes dark. The screen stays lit for it (`keep_visible`), for 3 min at
  most: then the page goes back by itself, and the screen goes dark in its usual time. No panel
  comes up over a page that has the screen for itself, so the light ends by itself for a phone that
  asks or searches, which has only 30 s to be answered in. A battery's warning waits for it, and an
  [alert](alerts.md) as long as an alert waits.

### Coming and going

The center comes up from below on a spring and goes down again, as a [sheet](graphics.md#a-sheet)
on pictures of both screens. What is under it gets dark as the sheet covers it, by the sheet's place
and so the same both ways. The side key, a press of the crown, and a finger that pulls the
center down close it; the finger only while the buttons are at their beginning, as it scrolls them
otherwise. The center follows the finger, and goes down or springs back as a page does.

- A press while it comes or goes turns it round where it is. On its way down the crown
  and a finger are for what is under it already.
- Opening while something moves ends that where it was going (`launcher_settle()`, `pm_settle()`,
  `tr_finish_all()`): the menu is open or closed, the page in its place. A finger that is down is
  nobody's until it lifts.
- The screen going dark closes the center at once, whatever it is at, from the key going down
  on: the pages' screen is loaded again, and the memory given back.
- What is under it neither restarts nor moves: an application has the same page at the same place
  as the center goes down again.
- An overlay that comes while the center is made ready has the screen, and the center does not
  open. One that comes over an open center lies over it, and leaves it as it was. A page of the
  center that is not built yet waits for the panel that is being built.
- A tap on Settings ends in Settings, or nowhere else. Its page is built first (`nav_ahead()`),
  which may take a second or two in a language with many characters. The center stays for it, the
  button lit and its icon fading in and out, and nothing under it is touched. Once the page is
  there Settings is launched from the menu, unseen (`nav_menu_launch()`), so the crown leads from
  there to the menu as always, with Settings' icon in the middle, and the center goes down.
- A page that cannot be built, or is not there after 3 s, does not open: a notice says so, and the
  center stays over what was there. Whatever closes the center ends the wait too, and so does a
  panel that comes over it.

### When something is missing

| Missing | Then |
| --- | --- |
| Memory for the ground | The center is black behind its buttons |
| Memory for a picture of a screen | It changes without a motion |
| A file of the center's, or room to stage it | The key does nothing, and the log says which page. A page over the buttons does not open, with a notice. Each is tried again when it is asked for, and after a change of the files or the language |
| A topic that nobody has published | Its button shows off, or faint; without a battery there is no level |

## The blurred ground

`gui/blur.h` makes a small picture soft: three passes of a box over a copy at an eighth of the
size, darkened in the same go. It costs about 52×62 pixels three times over, a small part
of what one full-screen copy costs. The result is drawn enlarged, with the pixels between
interpolated once into a full-size picture in PSRAM, so that a frame only copies it. LVGL's
own blur (`blur_radius`) works on the full layer in each frame and has no hardware behind it
on this chip. The work is done in steps (`gui_blur_step()`) of at most 8 ms on the watch. Once the
small picture is soft (`gui_blur_soft()`), which is less than half of the work, the full-size one can be
had from the top down, as many rows as are drawn of it (`gui_blur_rows()`).

## From the press to the first frame

At most 100 ms, and the frame rate of the launcher while it moves
([performance](performance.md)). The pages of the center are built ahead of the first press, when
the watch is idle, and kept: they are built again only after a change of the language or
of their files. What is left for a press goes in steps of the GUI's:

1. A picture of the pages' screen, 96 rows a step. One that is there already counts.
2. That picture made soft: the ground.
3. A picture of the center on it.
4. What has changed of the first picture meanwhile, a second hand perhaps. Then the sheet starts.

These are some 15 million instructions, half of them for the ground: 60 ms on QEMU. On the watch,
where they are still to be measured, they may take more than the 100 ms. But the press is only
known as the key comes up, so the steps begin as it goes down, unseen, and a finger keeps it down
for about 100 ms. A [finger at the lower edge of the watch face](#a-finger-from-below) begins them in
the same way. If no press or drag follows, as with a hold for the power menu, all of it is given
up. Nothing is made ready for the key while something moves or a finger is on the screen, as the
ground would be of something that is not there any more.

What never stops moving on the page, as the flower of Breathe, stands still from the key down until
the sheet starts, and in the same way before the sheet goes down again
([graphics](graphics.md)). With it moving each step would wait for a frame, and find the picture
out of date. If the key stays down, for the power menu, it goes on as soon as all is ready, about a
tenth of a second later. So it does under a finger that has not moved yet. What has changed by the
press is then the only thing left to draw.

A finger is on its way already, and for it less is done before the sheet moves. The first picture is
the face's [still](graphics.md#pages-at-rest), which is there but for what has changed since. Of the
ground there is the small picture. All the rest the sheet has drawn [as far as it is in
sight](graphics.md#a-sheet), and who draws a part of a page of the center has the rows of the ground
behind it made first (`ground_wanted()`). On QEMU, as slow as in `qemu_control_motion`, a finger at
600 px/s sees the first frame 75 ms after it went down, 218 with all steps before it. What is left of
that is the 10 px of a drag, two reports of the finger's, and the soft picture: 50 ms there, of
calculation alone, which the watch does in perhaps a quarter of the time.

The ground is 396 KB and there only while the center is.

## Verification

`tests/wm/test_input.c` checks the rule of the key with layers of its own. `janus.wm.control`,
in two halves that run beside each other (`janus.wm.control.use` has what it does and how it goes),
starts all of window management and presses the key over each row of the table, with questions that
come before, during and after the center is made ready; ends the center by every way out and by the
dark from each state it can be in, after which the pages, the brightness and the memory are as
before; has it come over something that moves as soon as over a page at rest; goes through each
button and page with answers of the services that are good, bad, late and missing; and has
Settings' page come late, fail and never come, over the face and over another application, with
what was there as it was unless it opens. A finger from below has the center follow it to the pixel,
over the face alone; taps there still click, with the memory as before; and with too little of that
it decides as it lets go. Fingers as they are on a wrist, from 8 to 110 px above the edge, slow and
quick, slanted, with reports lost, have the center nearer with each frame and under them in time.
The blur is checked against a slow reference and by its time.

`qemu_control_center` goes through the buttons and ways out on the whole firmware, with shots to
look at in both languages, and `qemu_control_app` over an application: what is under the center draws
the same frame after it. `qemu_control_quiet` turns Do Not Disturb on and off with its service.
`qemu_first_start_en` and `_zh` have the center over every page of the
system and count what is staged for both. `qemu_control_motion` holds the time from the press to the first frame
and the frames of the sheet, by the key and under a finger, beside those of the launcher. On the watch two
[step tables](../development/testing.md#step-tables-on-the-watch) do both over what a day opens: `daily_pages`
and `daily_speed`.
