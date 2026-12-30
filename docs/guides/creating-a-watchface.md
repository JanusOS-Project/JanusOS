# Create a watch face

Start with [Minimal](../../assets/faces/minimal/) for time and date or
[Modular](../../assets/faces/modular/) for options and complication slots.
The system owns the face page and picker. A face package supplies data and
layout without a separate application entry point.

1. Create a stable directory under `assets/faces/` with `face.txt` and
   `face.xml`. Give it a distinct display name, localized names where
   supported and an order. Keep the directory identity stable across updates.
2. Use [Janus XML](../architecture/ui-format.md). Register `Complication`
   and `Ring` through the face engine before staging a face. In Minimal,
   `@time.hm` selects a localized string and `{face/clock.second:02}`
   formats a two-digit field. A face names fonts by text style or by a
   `<Font family=… weight=… tnum=… size=…>` resource, as
   [Minimal](../../assets/faces/minimal/face.xml) does, never by font file.
   A face may carry its own families under `faces/<name>/fonts/<family>/`,
   searched before `/sys/fonts/`, and before `/user/fonts/` in a build that
   reads [overrides](../architecture/resources.md); a family replaces the
   family of the same name below it. A family is described by a hand-written
   `family.in` and its `.ttf` files; `janus_sys_files` has the build make
   its `family.txt`, as the test face
   [fontface](../../tests/gui/sys/faces/fontface/) does. The build's `fonts`
   check reports every page literal that lacks a glyph in any language.
   Check every dimension referenced by the layout.
3. For options, follow Modular's numbered sections. Keep names, values and
   colors aligned. For each slot, choose a default in its allowed list,
   and list the [things](#what-a-slot-shows) that its layout has room for.
   Include all referenced language files.
4. Register each file with `janus_sys_files` in
   [assets/CMakeLists.txt](../../assets/CMakeLists.txt). Rebuild the system
   image. Check both the thumbnail and the full face.

## What a slot shows

A slot shows a thing. The engine knows the data of each thing, the same for
every face, and the face decides how a slot looks:

| Element | What it shows of the thing in its slot |
| --- | --- |
| `Complication` | Its value, or with `show="icon"` its icon, or with `show="note"` its note: a short line that tells what the value is |
| `Ring` | Its amount, an arc clockwise from the top |
| `Bar` | The same amount along a line, from the left |

| Thing | Value | Note | Amount | No data |
| --- | --- | --- | --- | --- |
| `steps` | Steps of the day | The goal, or that it is reached | Up to the goal | Nothing counts steps, or the stored ones are not read yet |
| `battery` | Charge in percent | Its name | Up to 100 | Not measured yet |
| `hr` | Heart rate | Its name | 40 to 140 a minute | No reading yet |
| `date` | Day of the month | Its name | None | Never |
| `none` | Nothing | Nothing | Nothing | |

A slot has no size of its own. Which of these elements stand in it and how
wide they are is all that makes one large. Modular has a wide slot, a card with
the icon, value, note and bar, and a round one, a ring around the icon and
value. A slot's `things` in `face.txt` are those that fit it: steps with five
digits and a separator do not fit into Modular's ring, and `none` would leave an
empty card.

A thing without data shows a dash for the value, its name as the note and an
empty amount, never a zero that nobody measured. It is the same thing with the
same icon, so a watch without a step counter has a face that says so. When the
first value comes, the elements change where they are.

The face gives a thing its colors in `[thing.<id>]` of `face.txt`. An element
takes them with `color="thing"`, a `Ring` and a `Bar` by default. `fullColor`
is the color while the amount is full, of an element that has a `color` too, as
Modular's note has when the goal is reached.
[complication.c](../../gui/watchface/complication.c) has every attribute.

A new thing is an entry there, with its words in the system's
[language files](../../assets/lang/). Add one only for data that a topic has.

## Check it

Verify discovery, selection, persistence and fallbacks for missing resources.
Check long translations, minute rollover, second updates, blank and wake, and
cancelling the picker. Check each slot without data, with the longest value,
with a full amount and with the battery low and charging. Compare the selected
face before and after a restart. See [face tests](../../tests/face/) and
[picker scripts](../../tests/scripts/).
Keep storage and binding changes in the [face engine](../../gui/watchface/).
