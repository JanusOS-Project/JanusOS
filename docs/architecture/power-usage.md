# Power diary

After some days on the wrist the battery percentage says how much energy is
gone, not what is worth changing. The power diary answers that from what the
watch did. It is made for these questions:

1. Which apps use the CPU most?
2. With which apps is the screen lit for long, and what is known to have kept
   it lit?
3. What wakes the CPU in the dark, and how often?
4. How often does a raise of the wrist light the screen without the user doing
   anything, and for how long?
5. Is the watch in deep sleep as much of the dark as it should be, and what
   kept it out?
6. Did a new version make any of this worse?
7. How much of the time were the screen, the CPU and the radio at work?

It is a development tool. `CONFIG_JANUS_USAGE` builds it and is off by
default. [`main/usage.conf`](../../main/usage.conf) turns it on for a watch
build. A release of JanusOS has such a build beside the plain one, its
[trace variant](../development/release.md#which-file-for-which-watch).

The [power recorder](power-management.md#optional-measurements) looks at one
night in detail: residency, wake latency, sleep refusals. The diary looks at
days in summary. It uses the recorder's CPU accounting and so selects
`CONFIG_JANUS_POWER_STATS`.

## What it can and cannot tell

The diary has times, counts and events, which the watch knows exactly, and the
battery's percentage as the watch shows it. The watch has no current sensor.
So there is no energy in the diary, and no report turns a time into a share of
the battery: a screen lit for an hour and a radio on for an hour do not cost
the same, and how they compare is not known. A report gives how long each was
at work and what part of the time that is, under that name.

A cause is told only where the watch knows it:

- **The CPU's wakes.** An interrupt names its device. The end of a wait with a
  time limit names the thread that waited, because that thread set the limit.
  Any other timer is `timer`, two sources at once are `several`, and the rest
  is `unknown`. The thread that runs after a wake is never named for it.
- **The lit screen.** What turned it on and what ended it are known, and the
  inputs meanwhile. An app in front has the time it was in front, which is not
  a cause: only an input, the timeout after it and the system's own notices
  keep the screen lit.
- **An unused raise.** The watch does not see the user look at it. A raise with
  no input after it may have been a glance at the time, so the number is the
  most that can have been in vain.

An AMOLED panel draws more for a light picture than for a dark one. The diary
counts brightness and time and does not look at the picture.

## Ownership

| Part | Owner | Role |
| --- | --- | --- |
| Counting | `trace/usage*.c`, [`trace/usage.h`](../../trace/include/trace/usage.h) | Knows no device, file or topic. Bounded work with interrupts locked, fixed memory |
| Sources | The code that switches the consumer | One call where the state changes. No source polls or wakes the CPU for the diary |
| Clock and storage | `services/usage/` | Passes each published minute on, stores finished records on the storage thread and brings them back at boot |
| Report | `usage` over the command transport | Text, as the recorder's |
| Pages | [`tools/webota`](../../tools/webota/) | Reads the report and answers the questions above |

Zephyr has no equivalent. Its thread runtime statistics count the CPU per
thread, and the diary uses them. `CONFIG_PM_STATS` counts sleep states of
the CPU only, and the settings subsystem is not made for a growing log.

A source that does not exist on a target stays at zero. The report lists the
sources a build has, so that a missing one is not read as an idle one.

## Hours

The diary keeps one record an hour of the clock. The time service's minute
is its only clock: an hour ends with the first minute published in the next
one, when the CPU is awake anyway. An hour in which the watch restarted or
the clock was set is stored in parts, each marked. A record has:

- its start in UTC, the zone's offset, how much of the hour it covers and why
  it is a part;
- the battery's first and last voltage and percentage, and the time on
  external power;
- the time the panel was lit, the sum of brightness and time, and the frames
  written;
- the CPU's time awake at each clock rate, idle and in deep sleep, and how
  often it woke;
- the time of the graphics unit, touch controller, motion sensor and motor;
- the time of slow and fast advertising and of an idle and a fast connection,
  with packets sent and received;
- flash pages read and written and blocks erased;
- wakes of the screen by source, raises of the wrist, and those after which
  the user did nothing before the screen went dark, with the time it was lit;
- the CPU's deep sleep in the dark, and its light waits there by why it did not
  go into deep sleep;
- the version of JanusOS that ran.

Three smaller tables belong to each hour:

- For each destination in front while the panel was lit: how often it came to
  the front, for how long, brightness and time, CPU time awake, CPU cycles,
  graphics time, frames and inputs, and for how long after the last input the
  screen stayed lit. The rest of the hour's work happened in the dark, or
  behind.
- For each thread: its CPU cycles, and those of them while the panel was not
  lit. An app's own thread has the app's name. An interrupt counts for the
  thread that it interrupts. The idle thread has the rest of the time awake: the
  way to sleep and back, the interrupts that end a sleep, and threads that ended
  within the hour.
- For each source that woke the CPU in the dark: how often it ended a deep
  sleep, and how often a light wait.

Threads, destinations, sources and versions are kept by name. The name table holds
`CONFIG_JANUS_USAGE_NAMES` of them, and later ones share the name `other`.

## Timeline

Some questions need a moment, not a sum. Beside the hours the diary keeps
events with a UTC time, a duration and one detail:

| Event | Detail |
| --- | --- |
| `start` | The session begins; the reset cause |
| `lit` | From the screen coming on until it went dark; what woke it, how many inputs followed, what ended it and how long after the last input |
| `front` | From a destination coming to the front until it left or the panel went dark; its name |
| `supply` | External power connected or removed; the battery's voltage |
| `clock` | The clock was set by more than two seconds; by how much |

An event is written once, at its end, with the time it began. Until the clock is
known and the earlier sessions are back from storage, a few events are kept
aside and take their place afterwards.

## What woke the CPU

Only wakes in the dark are told apart: with the screen lit the frames are the
reason. A wake has one source, by the first of these that applies:

| Known | Source |
| --- | --- |
| The port's wake flags name more than one of the deadline, a pin and the radio | `several` |
| The kernel's next deadline was reached, and a thread's own wait ends with it | `wait` and the thread's name |
| It was reached, and it is no thread's: a kernel timer, a delayed work item, or the tick counter's own limit | `timer` |
| A wake pin | `irq` and the device on the pin |
| The radio's core, or the port's [next look](power-management.md) at that core while it kept the CPU from deep sleep | `irq` and `bluetooth` |
| An interrupt was pending as the wait ended | `irq` and the devicetree node it belongs to |
| None of these | `unknown` |

The owner of the deadline is looked up as the CPU goes to wait, among all
threads, and only in the dark: `osal_thread_waiting()` gives the thread whose
own wait ends first, and it is the owner when that is the kernel's next
deadline. A work queue's delayed items count for its thread. Zephyr's tracing
hooks cannot tell this: they report which thread becomes ready, which is what a
wake leads to and not what it came from.

A light wait is charged to the idle policy's reason for not choosing deep
sleep ([Optional measurements](power-management.md#optional-measurements)):
the next deadline is too near, the radio's core is at work, a device or a lock
holds the deeper state, the way there would cost more than it saves, or any
other. The lock's holder is not known.

## Memory and storage

Hours, tables and events are rings of fixed size in RAM, sized by the
`CONFIG_JANUS_USAGE_*` options for about two weeks. The oldest go first.

With `CONFIG_JANUS_USAGE_SAVE` the usage service also keeps them in
`/user/usage/`, in a [log](storage.md#logs) of the storage subsystem: whole
records appended to one of two files. When the file in use is full, the other
one is emptied and becomes the one in use, so at least one full file of
history stays and the space is bounded by `CONFIG_JANUS_USAGE_FILE_KB` for
each. The records of one append are a block with a length and a CRC. Reading
stops at the first one that is torn and goes on with the other file; if that
was the file in use, the next append starts the other one.

The service stores what is finished once an hour, right after the hour ends
by the clock the watch shows, as one append where it fits in 4 KB: each costs
the flash a block's erase. What cannot be stored waits for the next hour.
Before a restart or power off that the system knows of the service closes the
hour and stores it, in a second at most. An unexpected reset loses what
happened since the last append. A volume that cannot be used costs the
history of earlier sessions, never the counting. In a [RAM image](../development/ram-image.md)
the same path runs and nothing outlives the reset.

## Report

Read it with the command line of a development image, with the shell off, as
for the recorder. Lines are comma separated. The first line of a table names
its columns, so a reader finds a value by name and tolerates new ones. `N` is
a sequence number: ask from 0 or from the last one seen plus one, until no
row comes. A number that has been overwritten gives an error, and the summary
gives the first one left.

| Command | Response |
| --- | --- |
| `usage` | One line of `key=value`: `version`, `session`, `utc`, `offset`, `hours` and `events` as first and end sequence, `pending` records to store, `errors` of the storage, and `sources`, the states and units this build feeds, joined by `+` |
| `usage names` | `kind,id,name` for each `app`, `thread`, `build`, source of a wake (`wait`, `irq` or `wake`) and CPU `rate`, whose name is in Hz. When they do not fit one answer, `usage names N` leaves out the first N |
| `usage hours N` | The hours from N on. The last row is the hour under way, marked in `flags` |
| `usage apps N` | A row for each destination in the hours from N on, an hour never split between two answers |
| `usage threads N` | The same for each thread |
| `usage wakes N` | The same for each source that woke the CPU in the dark |
| `usage events N` | The timeline from N on |

The columns of an hour are `seq`, `utc`, `offset_min`, `flags`, `span_ms`;
`mv0`, `mv1`, `pct0`, `pct1`, `supply_ms`; `lit_ms`, `light` in percent times
seconds, `frames`; `run0_ms` to `run3_ms` by CPU rate,
`idle_ms`, `deep_ms`, `deep_n`; `gpu_us`, `touch_ms`, `motion_ms`, `motor_ms`;
`adv_slow_ms`, `adv_fast_ms`, `conn_idle_ms`, `conn_fast_ms`, `sent`,
`received`; `flash_read`, `flash_written`, `flash_erased`; `wake_crown`,
`wake_lower`, `wake_touch`, `wake_wrist`, `wake_other`, `raises` and `unused`,
the times the wrist woke the screen and no input followed, and `unused_ms`, how
long it was lit then; `dark_deep_ms`, the deep sleep in the dark; `wait_timer_ms`, `wait_radio_ms`, `wait_device_ms`,
`wait_cost_ms` and `wait_other_ms`, the light waits in the dark by their
reason; and `build`, the version's id. The dark is what `lit_ms` leaves of
`span_ms`. `idle_ms`, `deep_ms` and `deep_n` count at any time; `dark_deep_ms`,
the five waits and the table of wakes only in the dark.

An app's row has `hour`, `app`, `visits`, `lit_ms`, `light`, `run_ms`,
`kcycles`, `gpu_us`, `frames`, `inputs` and `tail_ms`, the time after the last
input until the screen went dark. A thread's has `hour`, `thread`, `kcycles`
and `dark_kcycles`, a wake's `hour`, `source`, `deep` and `idle`.

An event has `seq`, `utc`, `ms`, `kind`, `detail`, `extra`, `end` and
`tail_ms`: for `lit` the source, the inputs, what ended it and the time from the
last input, or from the start without one, to the dark; for `front` the app's
id, for `supply` 1 or 0 and the millivolts, for `start` the reset cause as
Zephyr's flags and the session, for `clock` 0 and the seconds it was moved by.
The sources are 1 the crown, 2 the lower button, 3 touch, 4 the wrist and 0 any
other, such as a start. The ends are 1 the timeout, 2 the lowered wrist and 0
any other, such as a restart.

The table of hours has a row for every hour. The others have none for an hour in
which nothing was in front, or whose rows were overwritten first. The end of
`hours` in the summary counts the hour under way.

Bits of `flags`: 1 the record starts after its hour did, 2 it ends before, 4
the clock was not known, 8 it is still under way.

Reading over Bluetooth is itself use, and shows in the hour it happens in.

## On the web page

The [web page](../../tools/webota/index.html) lists **Power diary** once a
connected JanusOS answers `usage`. One button reads the whole diary with the
commands above. The page answers the questions at the top for the latest day,
or for another one picked. A day has these parts, in this order:

| Part | Shows |
| --- | --- |
| The day | The battery's first and last percentage, the time lit, deep sleep as a share of the dark, the CPU's time awake, and at most five findings |
| CPU by app | The CPU's time awake with each app in front, its share and what it is per minute in front. The rest is one row: in the dark, or before anything was in front. Then frames, graphics time and the app's own thread |
| Screen by app | Visits, time in front, inputs and the time lit after the last input. The ten longest times lit, each with what is known to have kept it lit |
| What woke the CPU in the dark | Each source with its wakes from deep sleep and from light waits, their share and how many come in an hour of dark. Beside it the threads that ran in the dark, which are not the cause |
| Raises of the wrist | How many turned the screen on, how many of those had no input, and how long the screen was lit for them |
| Deep sleep in the dark | Its share in each hour as a chart. For each low hour the light waits by reason, the CPU's time awake and what else is recorded of it |
| Versions | The last version against the one before, once the diary has two |
| How long each was at work | Time and part of the time for the screen, CPU, graphics unit, sensors, motor and Bluetooth, and the number of frames, packets and flash accesses |
| In detail | The timeline and all threads, folded |

| File in `tools/webota` | Role |
| --- | --- |
| `src/usage.js` | Reads, parses and saves the diary. Puts the parts of an hour together and sorts the hours into days of the watch's own clock |
| `src/usage-report.js` | Every sum, limit and sentence of the report, and the comparison of versions |
| `src/usage-view.js` | The report as elements of the page |
| `usage.mjs` | The same report as text, from a saved diary |

A finding is a number that passed a limit. The limits stand at the top of
`src/usage-report.js`, each with its reason. They say what is worth a look,
not what is wrong. An hour is low when less than 90 percent of at least 10
minutes of dark was deep sleep.

A diary that comes in part is shown in part, and the page says what is
missing: rows the watch has overwritten, an answer that was cut off, a command
that failed, or a link lost midway. The apps, threads and wakes of an hour may
be gone before the hour is. The reader then looks for the oldest ones left, and
the report leaves such an hour out of the part that needs them. A column or a
table that the version on the watch does not have is "not recorded by this
version", never 0.

**Save as JSON** keeps everything that was read. The text report reads it
again, also when an older version of the page saved it:

```sh
node tools/webota/usage.mjs saved.json
node tools/webota/usage.mjs saved.json 2026-12-21
```

**Save as CSV** gives a file for each table, with the names of its rows.

### Comparing versions

Each hour names the version that ran. The report holds the last version
against the one before it, or two others that are picked, and only in
situations that are the same for both:

- **Standby**, apart for not connected and connected: records of at least 30
  minutes on the battery alone with the screen lit for under 1 percent of them.
  Deep sleep, wakes, the CPU's time awake and the battery's fall in an hour.
- **In use**: each app that both versions had in front for at least 5 minutes.
  The CPU's time awake, frames and the part lit after the last input.
- **All day on the battery**: the battery's fall in an hour, if the shares of
  time lit are within a quarter of each other and the mean brightness within 10
  points. If not, the report gives both numbers and does not compare.

A figure is worse or better only if both versions have at least four records
and the middle halves of their values, from the first quartile to the third, do
not meet. For the battery both need 8 hours and a fall of 5 percent. Its
values are the rates of whole stretches, each with the percent by which a gauge
of whole percents can be wrong. Otherwise the report says "no difference
shown", or what evidence is missing.

A longer history than the watch keeps comes from two saved diaries. An hour
that is in both counts once:

```sh
node tools/webota/usage.mjs --compare old.json new.json
node tools/webota/usage.mjs --compare old.json new.json --before VERSION --now VERSION
```

A diary from a version that does not record its name takes part as an unnamed
version, called by the time it was read.

## Changing it

- Add a consumer: add its state or unit to `trace/usage.h` with what 0 means,
  one call at its owner, its column at the end of the row and its row in the
  tests. A changed record layout gets a new format version. The reader ignores
  records of another one.
- Never add a column for something that has to be guessed. Where the watch does
  not know a cause, count it as unknown, so that a report can say how much of
  the answer is missing.
- Keep a source's call where the state really changes, after the device has
  answered, so that a failed transition is not counted.
- Measure the diary itself. A build with it differs from one without it by no
  more than 3 percent in the time the CPU is awake over the same movements,
  and wakes it no more often.
