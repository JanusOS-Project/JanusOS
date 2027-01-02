# Launcher destinations and system surfaces

Status: every stage is implemented. This document covers what the launcher
can open and how the system's own interfaces, starting with Settings, are
built without application code. Device facts shown by Settings come from
[device information](device-info.md). Crown handling follows [crown input
and haptics](input.md); text follows [fonts and text for every
language](text-fonts.md).

## Problem

Before this design, every launcher cell was an application descriptor with
a user-mode entry point ([catalog](../../apps/apps.c),
[model](../../wm/launcher/model.c)).
Settings must not be an application: it changes the clock, the language
and other system state, and applications get no interface to read or write
system data. An earlier draft made Settings an application and added an
SDK read call for system topics; that call is withdrawn.

Three other gaps appear as soon as a system interface has more than one
page:

- A page can open another page (`page` on a control) and the user can
  return with an edge swipe, but no control can close its page. The
  approved Settings design has a back button in the title bar and Cancel
  and Set buttons that close the page.
- A list whose rows come from data, such as the installed languages, can
  only be written out row by row in the page.
- `When` compares an integer subject. Marking the current language needs a
  string comparison.

The launcher also picked each icon drawing by comparing the icon name in a
chain of conditions in [icons.c](../../wm/launcher/icons.c).

## Goals and scope

- One catalog of launcher destinations. A destination is either an
  application, whose code runs in user mode, or a system surface, whose
  logic is a window-management controller on the GUI thread. Navigation,
  the page manager, the launcher and the input layers treat both the same.
- Settings as the first system surface, with the pages of the approved
  design: the root list, About, Date & Time, and Language; since a
  phone can be paired with, Phone; and the switches and times of what the
  watch does by itself: Display & Brightness, Vibration, Do Not Disturb and
  the reminder to get up. The root has the six rows that are wanted most or
  lead to the others, which are on the pages Health and General.
- [Now Playing](now-playing.md), whose document has its page and what it follows.
- The generic page mechanisms the surface needs, usable by any later
  system surface or application: closing a page from a control, rows
  repeated from a data source, string `When`, and a short system notice.

Not in scope: launcher rearrangement by the user, image icons, settings
that applications can read, and settings search.

## Destinations

### Descriptor

`struct apps_desc` stays the single descriptor type. It gains one field:

```c
/** The controller of a system surface, called on the GUI thread. */
struct apps_system {
	/** Optional: a launch is about to build the surface's page, long before enter. */
	void (*prepare)(void);
	/** The surface becomes the foreground. Returns 0, or -1 to refuse. */
	int (*enter)(void);
	/** The surface stops being the foreground; pending edits are dropped. */
	void (*leave)(void);
	/** Optional: a page of the surface opened over another has closed. */
	void (*page_closed)(const char *page);
};

struct apps_desc {
	/* ... existing fields ... */
	/** Set for a system surface, whose entry is NULL. */
	const struct apps_system *system;
};
```

A destination of either kind that makes no sense without something the phone does names
it in `needs`. The system then keeps it waiting while the phone at hand cannot do it
([what the connected phone can do](phone-features.md#a-destination)).

#### Only on some watches

A destination about something that not every watch has, a sensor for one, names in
`only_with` a state that has a value only on a watch that has it:

```c
struct apps_desc {
	/* ... */
	/** Without a value of this state the watch does not have the destination. */
	const struct dc_topic *only_with;
};
```

Without a value the destination is not there. It is not dim and does not wait, as one
that needs a phone does: a phone may come, a sensor never does. No icon stands for it, so
the others close up, and `apps_find()` and `apps_lookup()` do not find it, so no page, no
link and no command opens it by its name. `apps_present()` is the one place that asks.

The value itself does not matter, only that there is one (`dc_has_value()`). The service
that owns the state publishes it when it starts, or never: services start before the GUI
thread builds the first page ([from reset to the first frame](startup.md)), so the
answer is the same from the first frame to the last. The strip beside the watch face is
made earlier, before the data center is. `apps_validate()` therefore refuses `only_with`
without `APP_NO_ROOT`, and a topic that is no state.

Validation in `apps_validate` requires exactly one of `entry` and
`system`. Application pages stay under `S:apps/`. A system surface's pages
must be under `S:system/<name>/`, and an application may not name a path
there. Names, state topics and the event topic follow the existing rules
(`rtm_app_topics_valid`): they are named after the destination.

A system surface is defined in window management, next to its controller.
`apps/` keeps no reference to `wm/`. `main/` composes the firmware catalog
once, before it builds the data center topic table: the applications from
`apps_builtin`, then the system surfaces from `wm_system_surfaces()`.
Catalog order is launcher order. Tests that register their own catalog
keep doing so.

### App manager

A system surface has an app manager row but never a runtime handle:

| Call | Application | System surface |
| --- | --- | --- |
| `am_hint`, `am_prepare` | Reserve capacity, may wait for reclamation | Ready at once |
| `am_activate` | Start or resume the thread | Call `enter`; on -1 the activation fails |
| `am_hold` | In front, suspended or not started | In front, without `enter` |
| Foreground moves away | Suspend or admit to the background set | Call `leave`, unless it was held |
| `am_trim`, reclaim, collect | Apply | Never; it holds no thread or domain |
| `am_stats` | `resident`, `background`, `suspended` | Counted only in `registered` and a new `system` count |

The surface's pages, like an application's, belong to the page manager
and follow the same cache and return rules.

A launch shows the page before the surface is in front: it is built from the
press on, its picture opens out of the icon, and `enter` comes at the end of
that motion. A surface that works out what its page shows sets `prepare`.
Navigation calls it right before the page is built, also when the page comes
later because [the phone was not there](phone-features.md#a-destination). It
publishes the topics the page binds and nothing else: no subscription, no
timer, no command, as a finger that goes on gives the launch up without a word.
`enter` publishes them once more, since nothing is followed in between. A
surface whose topics are right while it is not in front, or whose first page
binds none of them, leaves it out, as Breathe and Settings do.

### Navigation, pages and input

Navigation, prediction, transactions and the launcher animation are
unchanged: they work on descriptors and app manager rows, never on kinds
or names. The page manager registers the surface's event topic for its
pages exactly as for an application's, so actions on its pages publish to
its event topic. The input routing of [input.md](input.md) puts both
kinds in the `app` layer.

### Launcher

The model places catalog entries in order after the watch face's icon
([The grid of the launcher](window-management.md#the-grid-of-the-launcher)).
Surfaces are the last of the catalog, in the order of `wm_system_surfaces()`:
Settings first, then [Steps](steps.md), [Breathe](breathing.md),
[Now Playing](now-playing.md) and the [heart rate](heart-rate.md#the-page). A new one
goes to the end, so that it moves none of the others to another place.

`icon` names a launcher symbol. [icons.c](../../wm/launcher/icons.c)
replaces its conditions with a table of symbols, each with a name, a tile
color and a drawing routine. A name not in the table draws the tile with
the first letter of the translated title, in the launcher's built-in
font; a letter that font lacks leaves the tile plain. Settings uses the
`gear` symbol. The launcher keeps drawings between frames, each icon's
tile while it is open and the whole grid as it opens after it has closed;
both go when the language changes, counted by `gui_language_changes()`
once the titles are translated, and an open launcher is drawn again at
once.
Image icons can later be added as a second kind of `icon` value without
changing descriptors that name symbols.

## Settings

### Ownership

| Part | Place |
| --- | --- |
| Descriptor and controller | `wm/settings/` |
| Pages | `assets/system/preferences/` (`S:system/preferences/`) |
| Date limits | `wm/settings/datemath.c`, the days of a month and the clamp, a pure library with tests |
| Strings | The system language packs, `settings.*` keys |

The destination name is `preferences`. The settings service already owns
the `settings/` topic namespace, and a destination's topics are named after
it, so the surface cannot be called `settings`. Its pages are under its
name like any surface's. Its title is the translated `settings.title`
("Settings", "设置"): a descriptor title starting with `@` names a key of
the language in use.

The controller works through the data center and the GUI, and otherwise
uses only the descriptor types, the notice and the log. It reads services
through state topics and changes them through commands with bounded,
cancellable replies on `gui_dc_exec()`, as the
[battery panel](../../wm/overlay/battery.c) does.

### Pages

The pages follow the approved Settings design: black background, grouped
rows on a darker fill with rounded corners, a title bar with the clock on the
right, and a back chevron with the page title on every page but the root, whose
rows alone have icons. The sizes below are those of the 410×494 screen; the
412×496 one has the same pages.

```text
root ─┬─ phone ───── forget
      ├─ quiet ───── quiet_for, daytime
      ├─ display ─── timeout
      ├─ vibration
      ├─ health ──┬─ sit ──────── interval, daytime
      │           └─ heart
      └─ general ─┬─ about
                  ├─ datetime ─── date, time
                  └─ language
```

Three pages over the root is as deep as the page manager goes
(`CONFIG_JANUS_PM_DEPTH`): `date`, `time`, `interval` and the reminder's
`daytime` can have no page under them, which would not open.

| Page | Content | Stage |
| --- | --- | --- |
| `root` | Rows Phone, Do Not Disturb, Display & Brightness, Vibration, Health and General, each with an icon; each opens its page | Two levels |
| `health` | What is about the body: the rows Reminder to Get Up and, only on a watch with [the sensor](heart-rate.md#the-sensor), Heart Rate | Two levels |
| `general` | What is looked up or set once: rows About, Date & Time and Language | Two levels |
| `about` | Name, JanusOS Version, Model, Serial Number, Storage as a label over a value, bound to their topics; one `Scroll` crown target | About |
| `datetime` | [Who sets the clock](#who-sets-the-clock): the switch Set Automatically with a phone, and rows for the date and the time while they are set by hand | Automatic time |
| `date`, `time` | Year, month and day, or hour and minute, as range `Picker`s; Cancel and Set | P15 editing, P17 writing |
| `language` | With a phone a row for its language, Same as Phone; one row per installed language in its own name; [one check mark](#language-selection) | P16, Language of the phone |
| `phone` | The phone and whether it is connected; Ring Phone while it can ring; a line if its app is too old for something; Unpair Phone, which opens `forget` | Phone |
| `forget` | What unpairing means; Unpair and Cancel | Phone |
| `display` | The brightness, a `Slider` the crown turns; the switch Raise to Wake; Screen Off, which opens `timeout` | Daily |
| `timeout` | 15 s, 30 s, 1, 2 and 5 min, a check mark on the one set | Daily |
| `vibration` | The switch and what it means | Daily |
| `quiet` | [Do Not Disturb](#do-not-disturb): on or off and until when; the switch Every Day, and rows From and To | Daily |
| `quiet_for` | The ways to turn it on, each with when it would then end | Daily |
| `sit` | The switch of the [reminder to get up](alerts.md#the-reminder-to-get-up), which is off until it is turned on, after how long, and rows From and To | Daily |
| `interval` | 30, 45, 60, 90 and 120 min, a check mark on the one set | Daily |
| `heart` | The switch for [measuring through the day](heart-rate.md#when-it-measures), and what that is for | Daily |
| `daytime` | [A time of the day](#a-time-of-the-day): hour and minute; Cancel and Set | Daily |

[`root.xml`](../../assets/system/preferences/root.xml) is a title bar over
one column of rows. A row is a `Row` in the page's `row` style, 366×84 px: a
white symbol of 32 px on a round tile of 48 px, and a `headline` title. All six
open a page, and the tile says so well enough: a chevron at the end of each
would say the same thing six times. The rows are in a `Scroll`, a crown target,
as four fit above the panel's rounded corners and there are six. It ends with
the 40 px of room that About has.

A tile has the color its thing has elsewhere. White on each has a contrast of
4.6:1 or more, over the 4.5:1 that the `legible` check asks of a text; it leaves
icons out.

| Row | Symbol | Tile |
| --- | --- | --- |
| Phone | `mobile` | 0x208239, a dark green |
| Do Not Disturb | `dark_mode`, the moon | 0x5e5ce6, the violet of its button in the control center |
| Display & Brightness | `light_mode`, the sun | 0x0071e3, a blue |
| Vibration | `mobile_vibrate` | 0xd70015, a red |
| Health | `favorite`, the heart | 0xd62e7c, a pink that is told from Vibration's red above it |
| General | `settings`, the gear | 0x6e6e73, a gray as the launcher's gear has, darker for the contrast |

[`general.xml`](../../assets/system/preferences/general.xml) and
[`health.xml`](../../assets/system/preferences/health.xml) are lists of rows
under the title bar of a page over the root. Their rows are of the same height,
with a title and a chevron and without an icon, as on every page below the root.
A page that belongs to one of them gets its row by repeating the four lines of
one that is there with its own `id`, `page` and title; a switch in such a row is
the one of `vibration.xml`. The list is a `Scroll` already, so that nothing else
changes once there are more rows than fit. A row in the root itself is for what is
wanted often, or for a page of several others.

Going back from a page finds the one below as it was left, its list too: it stays
in the page manager's stack and is never built again. Opening a page directly, by
`pm_page_build()` or as the base of a stack, goes by its name, which does not say
where its row is.

A page over the root starts with the title bar of
[`about.xml`](../../assets/system/preferences/about.xml): one `Row` with
`close="true"`, `id="back"`, 56 px high, that holds the chevron and the
title in 0x30d158, and the clock where the root has it. The title is at
the same point as the root's. Each page repeats these four elements and
their `chevron` font, changing the title alone. They are not a component,
because `Use` takes no parameter for the title.

About's entries are in a `Scroll` below the title bar, which stays while
the crown or a finger moves the list. The list ends with 40 px of room,
which brings the last entry clear of the panel's 64 px corners. A value
longer than its line wraps, and its entry grows: a version or a name is
read whole nowhere else, and the page format has no way to mark a text as
cut. The list goes past its ends and comes back, and shows the system's
[scroll indicator](ui-format.md#the-scroll-indicator), as every page that
scrolls does without asking for it. Entering Settings asks
the storage service to measure again with `system/storage_refresh`,
without waiting for the reply; About follows the topic
([device information](device-info.md#display)).

[`datetime.xml`](../../assets/system/preferences/datetime.xml) has the
root's rows in a `Scroll`, a crown target. The row Set Automatically holds
a [`Switch`](ui-format.md#controls) of 72×44 px that takes no tap itself: the
whole row does. Under it a `footnote` line says that the phone sets the
date and time. The rows Date and Time have what the clock shows as a `body`
value before their chevron, the date in the language's own form and the time
with 12 or 24 hours as set.

[`date.xml`](../../assets/system/preferences/date.xml) and
[`time.xml`](../../assets/system/preferences/time.xml) each put what they
set on the screen without a scroll: a hint, then a row of fields
116 px high, then Cancel and Set, 64 px high. A field is a `Picker` with a
[caption](input.md#captions-and-neighbouring-options): the value in
`numeralMedium` over what it is, or between its two neighbours in
`numeral` while the crown turns it, with a 3 px border in 0x30d158.
The day is that field when the page for the date opens, the hour on the
other. All five wrap.

### Topics and events

`preferences/edit`, a state topic:

| Field | Type | Meaning |
| --- | --- | --- |
| `year`, `month`, `day`, `hour`, `minute` | `DC_S32` | Values shown by the pickers |
| `max_day` | `DC_S32` | Days in the selected month, bound to the day picker's `maxBind` |

`preferences/clock`, a state topic:

| Field | Type | Meaning |
| --- | --- | --- |
| `mode` | `DC_U8` | [Who sets the clock](#who-sets-the-clock): 0 no phone is known, 1 the user, 2 the phone |
| `automatic` | `DC_BOOL` | Whether `mode` is 2, as a `Switch` is on at 1 |

`preferences/language`, a state topic:

| Field | Type | Meaning |
| --- | --- | --- |
| `mode` | `DC_U8` | [Whose the language is](#language-selection): 0 no phone is known, 1 the user has chosen it, 2 the phone's |
| `code` | `DC_STR` | The language whose row has the mark, empty while the phone's row has it |

A binding changes a page's subjects in the order of the topic's field
table, and a `Picker` whose limit goes up keeps the value it shows.
`max_day` therefore comes before `day` in the table: from a February to
the 31st of a month, the limit has to allow the day before it comes.

`preferences/switches`, a state topic, has a `DC_BOOL` for each `Switch` that is
one field of a setting: `raise`, `vibration`, `daily`, `sit` and `heart`.

`preferences/watch`, a state topic, says what this watch has that not every one does, as Settings comes to
the front. A row about something that it lacks is hidden.

| Field | Type | Meaning |
| --- | --- | --- |
| `heart` | `DC_BOOL` | Whether `health/hr_measure` has a value, so that there is a [sensor for the heart rate](heart-rate.md#the-sensor) |

`preferences/daytime`, a state topic:

| Field | Type | Meaning |
| --- | --- | --- |
| `hour`, `minute` | `DC_S32` | Values shown by the pickers |
| `end` | `DC_BOOL` | 1 for the end of a period, 0 for its beginning: the page's title |
| `same` | `DC_BOOL` | 1 once Set was tapped on the time that the other one has |

`preferences/quiet`, a state topic:

| Field | Type | Meaning |
| --- | --- | --- |
| `on` | `DC_BOOL` | Whether Do Not Disturb is on, or will be once the service has replied |
| `period` | `DC_BOOL` | 1 with the choice "until the period ends", in the place of two others |
| `clock` | `DC_BOOL` | 0 while until the morning cannot be chosen, as nobody has set the clock |
| `state` | `DC_STR` | Until when it is on, or when it will be |
| `hour`, `morning`, `ends` | `DC_STR` | When each choice would end |

`preferences/ui`, the event topic. The controller subscribes on `enter`
and unsubscribes on `leave`.

| Event | Data | Action |
| --- | --- | --- |
| `setYear` to `setMinute` | New value, in decimal | A value the edit has already, or one the field cannot have: nothing. Another: mark the edit dirty, store, clamp the day, publish once |
| `setDate`, `setTime` | | A clean edit: close the page. A dirty one: send `time/set_local`, unless one still waits for its reply, which closes the page |
| `automatic` | | Send `settings/time_set` with the switch the other way, in the place of one that waits for its reply |
| `language` | Language code | Send `settings/locale_set` with the language, and with a phone `automatic` 0, unless it is so or already asked for |
| `phoneLanguage` | | Send `settings/locale_set` with `automatic` 1, unless it is so, already asked for or no phone is known |
| `ringPhone` | | Send `phone/find` for 10 s, unless one waits for its reply. A notice says whether it rings |
| `forgetPhone` | | Send `phone/forget`, unless one waits. A success closes the page |
| `raise`, `vibration`, `daily`, `sit`, `heart` | | Change that [field of a setting](#one-field-of-a-setting), a switch, to the other value |
| `brightness`, `timeout`, `interval` | New value, in decimal | Change that field to the value, unless it is so or already asked for |
| `daytime` | `quietFrom`, `quietTo`, `sitFrom` or `sitTo` | The press on a row. The [time of the day](#a-time-of-the-day) that the page is for, which the tap then opens |
| `daytimeHour`, `daytimeMinute` | New value, in decimal | As `setHour` and `setMinute`, for that page |
| `daytimeSet` | | A clean edit: close the page. A dirty one: send it to the setting it is from, unless one still waits or the period would have no length |
| `quietChoices` | | The press on the row that opens `quiet_for`: ask the quiet service for its choices again |
| `quietSet` | `off`, `hour`, `morning`, `good` or `period` | Send `quiet/set`, in the place of one that waits |

### Who sets the clock

[automatic.c](../../wm/settings/automatic.c) makes `preferences/clock` from
`phone/link` and `settings/time.automatic`, and the page shows itself by it:

| Mode | The page |
| --- | --- |
| 0, no phone is known, or the watch cannot tell | Date and Time alone, whatever the setting says. Without a phone nobody else can set the clock |
| 1, a phone is known, connected or not, and the switch is off | The switch, Date and Time |
| 2, a phone is known and the switch is on | The switch and the line that the phone sets the date and time |

A tap turns the switch at once, before the settings service has replied. An
error, or no reply in 2 s, puts it back, with the notice
`settings.automatic_failed` ("Couldn't change setting"). A tap while a change
waits takes its place, as [with the language](#language-selection), and the
last one stays.

The app can turn it as well
([companion-protocol.md](companion-protocol.md#settings-0x0004)), and a
forgotten phone turns it back on ([companion.md](companion.md#without-a-phone)).
Whatever turns it on closes the page for the date or for the time if it is
open, with [`pm_close()`](#close-a-page), and drops the edit: there is
nothing to set by hand then. A Set that has not been replied to by then is
not waited for any more. It may still set the clock, which the phone then
puts right. The rows of the page vanish under a finger without taking its
tap ([ui-format.md](ui-format.md#page-structure)).

### Date and time editing

The controller keeps one edit for both pages, from `enter` to `leave`,
whether one is open or not. It starts clean. While clean, it follows
`time/clock` every minute, over midnight too, so a page always opens on the
current time. The first `onChange` with another value makes it dirty and
stops following. One with the value the field has already, which a finger
that rests on a `Picker` can send, leaves it clean. Years run from 2000 to
2099; a clock outside them, one never set, is shown in the nearest.

Changing the year or month clamps the day to the month length and
republishes `max_day`. The day picker lowers its limit by itself and
without an event, as [input.md](input.md) specifies, so the controller
clamps its own day the same way, and publishes the edit once with both.
A day clamped does not come back with the month that had it.

Set sends a local date and time with `time/set_local`: the time service has
the zone table and works out the offset in force at that date
([services.md](services.md#calendar-updates)). Each page sets what it shows,
and the rest is the clock's at that moment:

- The date with the time of day it is then, to the second, so that a new
  date leaves the time going. The part of a second is dropped, as the
  service sets whole ones: each such Set puts the clock back by less than 1 s.
- The time with second 0, on the date it is then.

A dirty edit only is sent: a write of the time of an edit nobody changed would
put the clock back by up to 59 s. A clean edit closes the page without a
notice, and so does Set in the moment before the page hears that the phone sets
the clock now. One write waits for its reply at a time, for at most 2 s, and
Set does nothing meanwhile. The write takes milliseconds, so nothing on the
page shows that it waits, and the `Picker`s still change the edit.

- Reply 0: the edit is dropped, and so on the new time, which the service
  has published before it replies; the notice `settings.time_set`
  ("Date & time set") shows and the page closes. A finger that drags the
  page at that moment keeps it: the page goes with the finger, or stays,
  clean.
- Error, or no reply in 2 s: the page and the edit stay, with a value
  changed meanwhile, and the notice `settings.time_failed` ("Couldn't set
  the time") shows. Set can be tapped again. After a timeout the service may
  still set the clock, which a dirty edit does not follow.
- The page closes, the switch goes on or the surface leaves while the call
  waits: the call is cancelled, so that a late reply can neither close another
  page nor show a notice. The clock may be set all the same.

Cancel, the back button, an edge swipe and leaving the surface all discard
the edit: it is clean again and on the clock's time.
[`page_closed`](#know-that-a-page-closed) does it for all of them, before
`leave` or after, once the page is gone. Until then the page keeps the
values it had, so that none changes as it slides away; Cancel has `close`
alone and sends no event. An `onChange` that is delivered only after its
page has gone changes nothing.

### Language selection

The watch speaks its phone's language until its user chooses one. On the
language page that is one choice: the first row is the phone's language,
`settings.language_phone` ("Same as Phone", "跟随手机"), and a row for each
language follows. [language.c](../../wm/settings/language.c) makes
`preferences/language` from `phone/link` and `settings/locale`, and the
page has its one check mark by it:

| Mode | The page |
| --- | --- |
| 0, no phone is known, or the watch cannot tell | The languages alone, the mark on the one in use, whatever `automatic` says |
| 1, a phone is known, connected or not, and `settings/locale.automatic` is 0 | The phone's row and the languages, the mark on the one in use |
| 2, a phone is known and `automatic` is 1 | The same, the mark on the phone's row and on no language |

The languages are one row per entry of `S:lang/index.txt`, a file
generated at build time from the system language packs
([resources](resources.md#languages)). Each pack declares its own name in
its own language (`lang.name = 简体中文`); the build rejects a pack without
one. Packs added later under `/user`, for a build that reads
[overrides](resources.md), are not listed until the index there is
regenerated; this is a known limit.

[`language.xml`](../../assets/system/preferences/language.xml) has About's
title bar over a `Scroll`, a crown target as the list grows with the packs,
with the scroll indicator once it does. Its rows are as the root's, with
a check mark in the title's green in place of the chevron. The mark of a
language is a string `When` on `preferences/language.code`, which follows
the settings service: it is on what is so and not on the row last tapped.

A tap on a language sends `language` with the row's code, one on the first
row `phoneLanguage`, and the row's pressed background answers it at once.
The controller calls `settings/locale_set` and waits 2 s for the reply. The
service validates the code and publishes `settings/locale`.

A tap on a language while a phone is known sends it and `automatic` 0 in one
command, so that nobody sees the one without the other. From then on the
phone's own language is
[refused](companion.md#whose-language-the-watch-speaks). Without a phone it
sends the language alone, and the next phone sets its own. A tap on the
phone's row sends `automatic` 1 alone: the language stays until the phone
hears of it and sends its own. The app can do both as well, and a forgotten
phone takes its row and its language along
([companion.md](companion.md#without-a-phone)), also while the page is open.

One change waits at a time:

- A tap on the row with the mark does nothing, and neither does one on the
  row already asked for. The language in use is a change while it is the
  phone's: it becomes the user's.
- A tap on another row while a change waits takes its place: the waiting
  call is cancelled and the newer one sent, also when it is for the row
  the page still marks. The service may already have the first, and handles
  them in order, so the last tap decides.
- An error, or no reply in 2 s: the page stays as it is and the notice
  `settings.language_failed` ("Couldn't change language") shows.
- The surface leaves while waiting: the call is cancelled and nothing is
  said of it.
- The page closes while waiting: Settings is still in front, so the change
  goes on, and a failure still shows the notice. The controller keeps
  nothing for the page and has no [`page_closed`](#know-that-a-page-closed).

Every text follows the language in place: the labels of the open page, of
the pages beneath it and of the face, and the launcher's drawings
([Launcher](#launcher)). What a page keeps until it is built again is the
order of its fonts ([text-fonts.md](text-fonts.md#resolution)):
each language's name has its glyphs from the first in every language, but
after a change to English on a page built in Chinese, its Latin letters
stay in the Chinese family's design until the page is next opened. The
home pages on the strip are not opened again, so the root
[builds them again](window-management.md#the-strip-in-another-language)
once Settings and the launcher have left it on top.

### One field of a setting

[change.c](../../wm/settings/change.c) changes a field of a setting from an event of a
page. A table has a line for each: the event, the state, the set command and the
field's name, by which the topic's own field table has its type and its bit in
the mask. A new switch is a line there, one in `preferences/switches` and its row.

- A switch goes the other way with the tap, before the service has replied, and
  back on an error or without a reply in 2 s, with the notice
  `settings.automatic_failed`.
- A choice from a list, and the brightness, are bound to the setting itself: a
  mark is on what is so. A value that a phone has set and the list has not leaves
  it without a mark; the row that opens it shows the value all the same. A
  screen time-out of 0 is the firmware's own and shows as Default.
- The bar for the brightness is 12 px high, but its `Slider` is 70 px high with
  the rest as padding: 12 px and the reach of a finger beside it are less than a
  [target](graphics.md#targets) needs. The crown moves it by 5 % a detent.
- A newer change of a field takes the place of one that waits. Changes of
  different fields do not know of each other.
- The surface leaves while one waits: it is made all the same, and nothing is
  said of it.

### A time of the day

A period has two ends, and there are two periods: Do Not Disturb and the
reminder to get up. All four have one page, [`daytime.xml`](../../assets/system/preferences/daytime.xml),
which looks and turns as the page for the time does. The row that opens it says
which one it is for with `onPress`, as a control has either a `page` or an `onTap`: the
press comes before the tap that opens the page. One that turns into a scroll opens
nothing and changes nothing. One that comes while the page still slides away ends
that slide first, and with it the edit before.

[daytime.c](../../wm/settings/daytime.c) has one edit for the page. Until a `Picker`
changes it, the edit follows the setting, as a phone can change that too.

The settings service refuses a period that begins when it ends. The page says
so before that: Set on the time that the other end has sends nothing, and the
line over the `Picker`s reads "From and To can't be the same" in red until one is
turned. If a phone moves the other end there while the change is on its way, the
service's refusal is told in the same words. Any other failure keeps the page and
its edit, with the notice `settings.automatic_failed`. A success closes the page
without a notice, as the row under it has the new time.

### Do Not Disturb

[quiet.c](../../wm/settings/quiet.c) puts into words what the
[quiet service](quiet.md) says. It has no rule of its own: whether it is on,
until when, which choices there are and what each comes to are the service's.
The texts are made again with each `quiet/now`, each minute, and in another
language or with another clock, by the helper that everything in window management
uses for a moment, [`wm/text/moment.h`](../../wm/text/moment.h).

The first row of the page is there twice, of which one shows. While it is on, a
tap turns it off at once. While it is off, a tap opens the choices, and
their page closes as soon as it is on, whoever turned it on. Without a clock the
row Until Morning is there, does nothing and says that the time has to be set
first.

## New page mechanisms

Each mechanism is general; Settings is only its first user.

### Close a page

`close="true"` on a `Button`, `Row` or `NavigationRow` closes the page that
contains the control, with the same slide as the edge swipe, after its
action events are published. On a page that is not above another page it
does nothing and logs once. `close` with `page` on the same control is
rejected. The loader reports the request through a callback registered by
the page manager with `gui_on_page_close`, as `gui_on_page_open` does. A
controller that has to wait for a reply closes the page itself through
`pm_back()`, which runs the same path.

`pm_close(name)` closes a page that has no more reason to be there, whatever
it is at: one that slides or that a finger holds is first where it was going,
and one still being built is given up. It returns -1 and changes nothing for
a page that is not on top of the stack. It is for a page that depends on
something that changes by itself, such as
[who sets the clock](#who-sets-the-clock). What a user asks for or waits for
is `pm_back()`'s, which leaves the user's own movement alone.

The [page manager](../../wm/page_manager/pm.c) closes whichever page is on
top of the stack and logs `pm: close` with the page's file. While that page
or the page below it is still sliding, a close or `pm_back()` does nothing,
and `pm_back()` returns -1, as it does with no page above another. A
`close` on the page a stack starts from, or on a system page, logs
`pm: <page>: close on a page above no other, ignored` once per page built,
with the page's file or the system page's name. A control outside every
page that the page manager holds, such as one in an overlay, logs once per
boot. A control on a page further down the stack cannot be tapped, and its
`close` does nothing.

### Know that a page closed

A controller that keeps something for one of its pages, such as an edit or a
pending reply, sets `page_closed` in its `struct apps_system`. The page
manager calls it on the GUI thread with the page's name in the descriptor,
once for each page of the surface opened over another, as soon as the page is
gone. What closed the page makes no difference: a control with
`close="true"`, `pm_back()`, `pm_close()`, an edge swipe, a crown press that
leaves the surface or the launcher opening over it. A page whose opening is
given up before it has slid in, for example because a modal layer came up, is
reported the same way. A page that could not be requested at all, and an edge
swipe that springs back, are not. The page a launch shows is not either, as
its end is `leave`, nor is any page of an application or a system page.

A surface that leaves the foreground with pages open gets `leave` first, then
`page_closed` for each page still open, the top one first: navigation moves
the foreground, which may be refused, before it takes the pages down. An
opening or a close that is still under way may end before that, and its page
is then reported before `leave`. A controller therefore takes the two calls
in either order. `page_closed` neither opens nor closes a page itself.

### Repeated rows

```xml
<List>
  <Repeat source="S:lang/index.txt">
    <Row onTap="language" data="{item.code}">
      <Label text="{item.name}"/>
      <Image src="check" style="hidden">
        <When bind="language.code" equals="{item.code}" style="shown"/>
      </Image>
    </Row>
  </Repeat>
</List>
```

`hidden` and `shown` are the page's styles with `opacity` 0 and 255
([page format](ui-format.md)).

`Repeat` has one child, the row template, and a `source` naming a resource
file. The source is UTF-8 text: a header line `# fields: code name`, then
one item per line with tab-separated fields. The resource worker reads it
as a page dependency and expands the template once per item before the
plan reaches the GUI, replacing `{item.<field>}` in attribute values.
Expansion counts against the 256-element budget, and a source is limited
to 64 items and 4 KB; exceeding a limit fails the load. Unknown fields, a
missing header and nested `Repeat` are rejected. The source is staged like
any other dependency and released with the plan.

### String `When`

`When` keeps its integer form. When the bound field is a `DC_STR`,
`equals` is compared as text. The reader cannot tell the two kinds of
field apart, so an `equals` that does not parse as an integer on an
integer field fails the page when the GUI builds it, at the `When`'s
line.

### System notice

`wm/overlay/notice.c` shows one line of translated text near the bottom of
the screen for 1.2 s on LVGL's top layer. It takes no input and is not a
layer in the input stack; a newer notice replaces the current one, and the
display turning off removes it. Only window-management code shows notices.
Application notifications are a separate, later design.

`notice_show()` takes a text or an `@key` of at most 63 bytes and refuses
one while the screen is not on. It also returns -1 for a template that
does not compile while a notice is shown, and that notice goes; with none
shown, such a text is logged `notice: unavailable` and no notice comes.
The notice is the page
[`S:system/notice.xml`](../../assets/system/notice.xml), staged for each
notice and released when it goes, so nothing is held between notices. A
text longer than the screen's width is cut at its edge. The notice's
header, `wm/overlay/notice.h`, is outside `wm/include`, so no other layer
finds it on its include path. The `wm_notice_callers` test of the main build fails
if any object outside `janus_wm` refers to a notice function, except the
QEMU simulator's `notice TEXT` command, which the QEMU tests use, and the
watch's step tables, which test the notice.

### Phone page

[`phone.xml`](../../assets/system/preferences/phone.xml) shows
`phone/link` ([companion](companion.md#pairing-and-the-user)) by itself. By
its state it has another title, another line under it and other rows, each
hidden with [`When`](ui-format.md). Without a link to a phone in the build,
the topic is never published, and the page says that the watch cannot
connect to a phone yet. The page starts no pairing: a phone does, with the
app. A phone's name is text from outside. It is a value in the page's
template, so nothing in it is taken for one.

What the phone can do is `phone/features` ([its values](phone-features.md#the-topic)). Ring
Phone is there while `ring` is 4. While `update` is 1, the line "Update Janus on your
phone" is under "Connected", in the same entry. The page says it and nothing else does,
as long as the user does not open what is missing.

Unpairing has a page of its own, as it cannot be taken back: a phone has to
be paired again from the start. It has no confirmation beyond that page.

## Alerts

The reminder to get up and the step goal come over the screen as the phone's panels do,
through one gate, [`wm/overlay/alert.c`](../../wm/overlay/alert.c). [Alerts](alerts.md) has its
rules.

## Phone panels

[`wm/overlay/phone.c`](../../wm/overlay/phone.c) shows what a phone, or a web page
that asks to connect, brings up over whatever is on the screen, in the modal slot it
shares with the battery panel:

| Panel | While | Tells | Ends |
| --- | --- | --- | --- |
| [`pairing.xml`](../../assets/system/pairing.xml), "Allow this connection?" | `phone/pairing` is asking or waiting, and done once it was shown | `phone/pair_reply`, yes by Allow, no by Don't allow or a crown press | When the question does, or with a no |
| [`locate.xml`](../../assets/system/locate.xml) | `phone/locate` is on | `phone/locate_stop` by Found It or a crown press | With the search |

- A panel lights a dark screen with `wm_display_light()` and comes once
  `system/screen` is on. This is no gesture: it works with raise to wake off
  and with the battery saver on.
- It keeps the screen lit while it is on top. The link ends a question after
  29 s and the companion a search after the time the phone asked for, so it
  cannot stay for good. Both screens are dark and the search's moves.
- The question shows the seconds that are left, and a ring for them, which are
  orange for the last ten. The topic says until when. At 0 the panel waits for
  the topic to say that the question is over.
- The question comes with the haptics pattern `alert`. The search has its own,
  `search`, with every wave, which is felt with vibration off too. Nothing else
  runs the motor for them, and [Do Not Disturb](quiet.md#what-it-holds-back)
  holds back neither.
- A question is before a search, and a search goes on after it. The battery
  panel gives way to both, and a warning of its own waits. So do
  [alerts](alerts.md#while-an-alert-waits). The power menu
  goes over both; what is still wanted comes back once it has closed.
- A no is final for that question. After a yes the phone has the last word,
  and until then neither a tap nor the crown does anything.
- A panel whose page cannot be built answers no or ends the search:
  a number that nobody can compare must not be accepted.
- A yes that came to nothing, as the phone gave up, is said in a notice. A
  question the user refused or did not answer, or whose client has gone, closes
  without a word. What was under it, an open launcher or a destination that waits
  for the phone, is as it was.

## Native facilities considered

- **LVGL `lv_menu`** has its own header, back button and page stack. It
  would duplicate the page manager's stack, transitions and edge swipe, and
  the launcher return path would not see its pages. Not used.
- **LVGL XML components** have no data-driven repetition. `Repeat` expands
  at plan time on the worker, so the GUI thread still builds a fixed tree.
- **LVGL string subjects** already carry `DC_STR` fields
  ([bind.c](../../gui/bind/bind.c)); string `When` observes them instead
  of adding a binding type.
- **Zephyr settings subsystem** stays behind the settings service; the
  surface never touches storage.

## Failure behavior

| Case | Behavior |
| --- | --- |
| A page fails to load | The launcher shows the open failure as for an application; the surface stays enterable |
| `enter` returns -1 | Activation fails and navigation cancels the transaction |
| `time/set_local` or `settings/locale_set` fails | The page stays; a notice explains; nothing else changes |
| `settings/time_set` fails | The switch goes back to what the setting is; a notice explains |
| `phone/find` or `phone/forget` fails or has no reply in time | The page stays; a notice says it |
| `S:lang/index.txt` is missing | The Language page fails to load; the rest of Settings works |
| A device fact is unavailable | The value shows "—" ([device information](device-info.md)) |
| `system/storage_refresh` cannot be sent | A warning in the log; Settings opens and About shows the last measurement |

## Stages

| Stage | Content | Done when |
| --- | --- | --- |
| Destinations | Descriptor field and validation, catalog composition, app manager rows, symbol table, an empty Settings root, `close`, `pm_back`, notice | Settings opens from the launcher and returns like an application; QEMU launcher tests unchanged |
| About | The root's rows, About bound to its topics, the storage refresh on `enter` | QEMU screenshots in both languages match the approved design; the `settings_about` table passes on the watch |
| P15 | Date & Time editing with crown targets, and its row; Set closes the page, as Cancel does | QEMU screenshots in both languages match the approved design; the `settings_datetime` table passes on the watch |
| P16 | `Repeat`, string `When`, language index, Language page and its row | Switching language redraws Settings and the launcher in place; QEMU screenshots in both languages; the `settings_language` table passes on the watch |
| Automatic time | The switch, a page each for the date and the time | The `qemu_settings_automatic` test and `qemu_link_whole_automatic` with a phone; screenshots in both languages; the `settings_datetime` and `settings_time_set` tables pass on the watch |
| Language of the phone | The first row of the Language page | The `qemu_settings_language_phone` test and `qemu_link_whole_language` with a phone; screenshots in both languages |
| Phone | The Phone page, the page to unpair, the phone panels | The `qemu_phone_panels` test and screenshots in both languages, `qemu_link_page_panel` with a web page; pairing with a real phone on the watch |
| Two levels | The pages Health and General, and the root with six rows and their icons | The suite "rows of settings" of `tests/wm/`; the `qemu_settings_about`, `qemu_settings_daily` and `qemu_targets` tests; screenshots in both languages and of both screens |
| Daily | Display & Brightness, Vibration, Do Not Disturb and the reminder to get up, with the pages under them; the root's `Scroll` | The `qemu_settings_daily` and `qemu_settings_quiet` tests; screenshots in both languages; the `settings_quiet` and `daily_pages` tables pass on the watch |
| P17 | Set sends `time/set_local`, reply handling, notices | Month ends, leap years, Cancel and a failed write pass in QEMU; the `settings_time_set` table passes on the watch |

## Verification

- Catalog validation: a descriptor with both or neither of `entry` and
  `system`, an application naming `S:system/`, a surface naming `S:apps/`.
- App manager: a surface is never reclaimed, counts only as `registered`
  and `system`, and gets one `enter` and one `leave` per foreground period;
  a refused `enter` cancels navigation.
- Launcher: Settings, Steps, Breathe and Now Playing after the applications, or
  alone after the watch face, and the heart rate behind them only with its sensor;
  an unknown symbol drawn as a letter tile.
- Pages: `close` on a nested page and on a home page, `close` with `page`
  rejected; `Repeat` limits, unknown fields and nesting; string `When`.
- `page_closed`: once, with the page gone, for each way a page closes and each
  way its opening is given up; none for a swipe that springs back, a home page
  or a surface without the member; after `leave` for the pages left open.
- The rows: the six of the root in their order, each with its title in both
  languages, its symbol, which the font must have, and its tile's color; those of
  General and Health; the page that a tap on each opens, by its title and its
  name; each page as the base of a stack; and the root's list where it was
  after two pages over it have closed, by the chevron and by the edge.
- Settings: `enter` sends one refresh and returns before it is handled,
  About's labels against its topics, a language change on the same labels,
  and no page, subscription or LVGL memory left once About is closed.
- Language: a row for each pack by its own name and the mark on the one in
  use; a change made, refused, without a handler, without a reply in time
  and with a late one, a second tap while one waits, and closing the page or
  leaving while one waits; the same labels after each, and nothing left of
  the page once it is closed.
- Whose the language is: the rows and the one mark by each mode; a tap on the
  phone's row, on a language and on the one in use while it is the phone's,
  each in one change; made, refused, without a reply in time and with a late
  one, and a newer one while one waits; and a phone that is forgotten with the
  page open, also while a change waits.
- Date limits: every month length, leap years in range, clamping when the
  month or year changes and wrapping at both ends. The time service's tests
  cover the conversion to UTC, summer time included.
- Who sets the clock: the page by each mode, a tap anywhere on the switch's
  row, refused, without a reply and a second one while the first waits, a
  phone that comes and goes, and either page closed with its edit as the phone
  takes the clock over, at rest, sliding and under a finger, with a Set on its
  way.
- Date and time: `preferences/edit` against the `Picker`s of both pages after
  each tap and turn, one publication a change; the clock over a minute and a
  midnight with a clean edit and with a dirty one; a finger that comes back to
  where it was; each way out with a dirty edit, `leave` before `page_closed`
  and after it, a late `onChange`, and nothing left of the page once it is
  closed.
- Set: the fields sent for a dirty edit and nothing for a clean one, a date
  with the time of day to the second, over a minute the clock has not told of
  yet and over a midnight, a time from second 0, one call for two taps, a
  value changed while it waits, an error, no reply in time and a late one,
  each way out while it waits with another page open as the reply comes, and a
  reply while a finger drags the page.
- Switches, choices, times of the day and Do Not Disturb: every page before a
  setting is known; a switch with the tap, refused, without a reply and with a
  late one, tapped twice and left; the mark of each choice and none; each of the
  four ends of a period from its row, unchanged, turned by the crown, equal to the
  other end before and after it was sent, refused, late, dropped and closed while
  it waits; the words of each look and day; the choices with a period, without
  one and without a clock, each taken; and every page in both languages with
  both clocks, nothing running into anything else.
- Phone: the page by each state, a name that looks like a template, one
  command at a time, replies in time, refused and after the page has gone.
  Ring Phone and the line about the app by each value of `phone/features`.
  The panels: the number with its zeros, one answer whatever is tapped after
  it, another question after a no, a question that ends in the dark, the
  order of the panels, and nothing left of them.
- QEMU: open and leave Settings by tap and crown press, return to the
  launcher's grid with its icon in the middle, General and About by their rows and
  back by the chevron, an edge swipe and a crown press, the same frame of it after the
  screen has been off, its scroll indicator after a crown turn, the switch of Date &
  Time by a tap and from elsewhere, crown editing of a date and a time and
  Cancel, the clock after Set over the end of a year, on a clamped day and in
  summer time, language switching without a phone and with one, a failed write
  injected through the simulator, each page of what is used from day to day with its
  setting after a change, no pulse while vibration is off, and Do Not Disturb
  through an hour, a night and a time that cannot be.

### Watch test

The watch step table `launcher_settings` repeats the QEMU launcher test
on the HK10 Pro Max+, through the watch's own crown, buttons and touch
panel. A crown press on the face opens the launcher at rest, the watch face's
icon in the middle of the screen, Settings' at its right and those of the others
around it. A tap on Settings' icon opens it: it is in front, and its root's
`title` reads "Settings" in the image's English. A crown press returns to the
launcher, which has Settings' icon in the middle of the screen now, and one more
goes back to the face's icon and opens the face. From there the launcher has that in
the middle again. A turn of seven detents, the zoom's whole travel, requests one
`detent` and opens the watch face. Then Settings opens a second time and returns, and
one press opens the face. Each window also checks the event's delivery, the layer on top and
the pulses started; a pulse or crown event outside every window fails
the run. Build it with `-DJANUS_TEST_RAM_STEPS=launcher_settings`
([testing](../development/testing.md#step-tables-on-the-watch)). Only a
person watching can judge what the panel shows: the slide, the circle
growing from the cell and shrinking back, the gear and the title drawn
whole, and how the pulse feels.

The table `settings_about` opens Settings by the same tap, turns its root past
its end, where the last pulse is an `edge`, and opens General and then About by
their rows. About's five values must be what the watch's topics hold at that
moment. One detent moves the list by 56 px with a `detent`, the list's scroll
indicator whole once it has and gone at most 1.5 s later; a long turn takes it
past its end, where the last pulse is an `edge`, and it comes back to the end,
where the storage's sizes are measured and on the screen; one more turn there
is not felt again; the title "About" stays on the screen throughout. A tap on
the chevron returns to General, another one to the root, whose list is at its
end as it was left, a crown press to the launcher with Settings' icon in the
middle, and one more to the face. The log has the serial number's first and last
two characters only. A person watching judges the slides to About and back, that nothing in
the list is cut by the panel's corners at either end, and the contrast of the
rows, the chevron and the values; that the list gives past its ends and comes
back as smoothly for the crown as for a finger; and of the scroll indicator,
that its track can just be seen, that its thumb follows without lag and presses
against an end, and that it fades without a flicker.

The table `settings_datetime` opens Settings by the same tap, General at the
end of its root, and Date & Time by its row there. Its image starts [without the phones](../development/ram-image.md#what-is-lost-at-a-restart)
the watch is paired with, so the page has its rows for the date and the
time. A tap opens the page for the time, whose two fields must show the
watch's clock, with the hour chosen. The table then publishes on
`preferences/ui` what the five `Picker`s would, so that the edit is
2028-01-31 10:59. It taps and turns each field, by the contacts of the crown
that so many options take, with a `detent` for each option or, where they pass
too fast for the motor, for some of them: the hour over midnight and back,
and the minute over 59 and back. Cancel returns to Date & Time with the edit
on the clock's time again. The page for the date opens on the clock's with the
day chosen, is given the same edit, and has the month turned over December to
February, which takes the day to the 29th, the day over that end and back,
and the year to 2029, which takes the day to the 28th, and over 2099 to
2000. Every window compares the fields with `preferences/edit`, whose value
is in its line. The chevron leaves that page, and an edge swipe the page for
the time after the hour has been turned once more; a crown press from it goes
to the launcher with Settings' icon in the middle, and one more to the face. Set is not
tapped, and the clock is never set. Build it with
`-DJANUS_TEST_RAM_STEPS=settings_datetime`. A person watching judges that
the values scroll under the crown without a jump, that the values beside
the chosen one are whole within the field, and the contrast of the hint
and of those values.

The table `settings_time_set` taps Set, and is the only one that sets the
watch's clock. It reads the RTC first, opens the page for the time by the same
taps, turns the hour by a detent and taps Set. The page must close with the
notice "Date & time set" and `time/clock` be on the edit, and the RTC, read by
itself and not through the time service, on that minute's beginning and the
time since the tap. Then it does the same with the day on the page for the
date, after which the RTC must have the new date and the time of day that it
would have had without it, to 2 s. Whatever the windows found, the run ends
with the clock put right: `time/set` with the first reading, the uptime since
and the correction the image was configured with, and the RTC read again,
within 1 s of it. Built without a correction it only reads the RTC.
[Testing](../development/testing.md#a-table-that-sets-the-clock) has both
builds. A person watching judges that the notice is whole and read easily, and
that the page goes as soon as Set is tapped.

The table `settings_language` changes the language there and back. From the
face in English it opens Settings by the same tap, General at the end of its
root and Language by its row there, and taps 简体中文: the page's title, the check
mark, and the titles and rows of General and of the root under it must be
Chinese at once, with every label on the page as high as a line of the font it
has and no code point missing from the start of the run. The chevron returns to
General, General's to the root at its end, a crown press to the launcher with
Settings' icon in the middle, and one more to the face, all in Chinese. A swipe brings in
`hello0`, an application of the tests, whose page was built before the change:
its title must have Noto Sans SC first, the family of a text style in Chinese,
and the face after an edge swipe back Instrument Sans, which it declares. Then
the same way goes back to English, where `hello0` must have Instrument Sans
first. Its image starts without the phones the watch is paired with, too: the
page has the languages alone. The launcher draws a gear for Settings and no
text, so the table checks the title it has for it. The run sets English first
and at the end the language it found. Build it with
`-DJANUS_TEST_RAM_STEPS=settings_language -DCONFIG_JANUS_TEST_APPS=y`. A person
watching judges that the row answers the finger at once, that the texts change
together and without a blank or half-drawn frame, and that Chinese and Latin
letters are whole and sit on one line in each row.

The table `settings_quiet` opens Settings by the same tap and the Do Not Disturb
page by its row, the second of the root.
The volatile user volume begins without a period: the page is off with
nothing to come. A tap on that row opens the ways to turn it on, whose hour
must end when the quiet service says; a tap on it closes them, and the row
says until when; a tap on that row turns it off. The switch for every day goes on
and off again, each time with the setting. The beginning of the period is turned
by one detent on its page and dropped by Cancel, and must be 22:00 still. The
chevron returns to the root as it was, and two crown presses to the face.
Every sentence with a moment in it is compared with the one that
`moment_text()` makes of the service's value. Nothing is left on. Build it with
`-DJANUS_TEST_RAM_STEPS=settings_quiet`. A person watching judges that the
switches follow the finger at once, that the row of the state is easily read
on its ground, and that the root's list stands out past the bottom edge, so that it
is seen to go on.

The table `page_close` closes `hello3`'s second page on the watch. Its
back button, `close="true"`, returns to the home page at depth 0 without
a pulse, and so does an edge swipe from the left after a turn of two
detents. From the pickers page an edge swipe returns to the second page
at the end of its list, where the page kept it; a turn back to the top
and the back button close it from there. Then the table shows the notice
on the GUI thread as window management does. It must come on the top
layer, whole on the screen, with the image's translation of
`@settings.title`; a second notice, `@battery.cancel`, must change the
same notice's text. A tap on the notice's middle opens the pickers page
from the button under it, and the notice must go by itself 1.2 s after
the second was shown. A last notice, shown 0.5 s before the screen
timeout, must go with the panel as it turns off by itself; a crown press
lights the panel again on the same page without a notice, a pulse or an
event to WM. Build it with
`-DJANUS_TEST_RAM_STEPS=page_close -DCONFIG_JANUS_TEST_APPS=y`; it needs
the default settings, which a [RAM image](../development/ram-image.md) starts with. Only a person watching
can judge the slides, the notice's pill and its text drawn whole, and
the panel coming back.

The table `touches` puts a contact on the face and leaves it there, as a
sleeper's arm does. It opens the face picker, and the panel must go dark under
it, at the latest the screen timeout and the 3 s of a resting contact after it
came. The picker goes with the light. A crown press lights the panel on the
face, and the contact, which still lies there, moves and lasts as long as a
hold, must open nothing. After it has lifted a hold opens the picker again.
Then taps that roll by 14 px on Settings' cell of the launcher, on the root's
row General and on the rows of that page, one that takes 0.3 s and rolls by 17
px, one 3 px over a row and one beside it must all open their page, and one 3
px from the corner of the screen must close it. A drag of 24 px on a row must
open nothing. Build it with `-DJANUS_TEST_RAM_STEPS=touches`. The touch panel
itself reports none of these contacts: what its controller makes of a real arm
or fingertip only a person can try.
