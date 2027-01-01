# Performance budgets

A watch feels slow for two reasons. A motion skips scans of the panel, or
nothing moves for a while after the finger has asked for something. Both
have a budget here, a rule for keeping it and a way to measure it.
[Reading a slow frame](graphics.md#reading-a-slow-frame) helps to find the
cause once a budget is missed.

## Budgets

Measure them on the watch, with the panel's own scan of 17.5 ms. The
launcher is the reference. Everything else moves about as well as it does.

| Measure | Budget |
| --- | --- |
| A frame of any motion, from the start of drawing to the panel | One scan. At most one frame in 20 may take two |
| Frames a second while a finger or the crown moves a page or a list | At most 5 percent below the launcher's grid under the same input |
| From the release of a tap, or the press of a button, to the first frame of the motion it asks for | 100 ms |
| A page that a finger moves, behind the finger in its first frame | What the finger does in two frames |
| The same, the first time since the boot | 200 ms |
| A step of work on the GUI thread | 8 ms, and never a file, a lock held by a slower thread or an unbounded loop |

A change that misses a budget needs a reason in its commit, with the
numbers. A budget changes only here, in a commit of its own.

## Rules

- Prepare a result once. What a file, a font catalog, a layout or a picture
  yields stays valid until its inputs change: the resource revision, the
  language, the size. Key a cache by those inputs, give it an owner and a
  bound, and drop it when an input changes. Never parse or resolve the same
  thing at every opening.
- Start before the user has finished asking. A press on something that opens
  a page may prepare the page. It must not change anything visible or
  persistent, and it is given up when the press becomes a drag. Prediction
  is an owner's request that can be cancelled, never a second way to open.
- Have what an input will show ready while nothing happens, once. What changes
  afterwards is noted and drawn at the next input. A screen at rest runs no timer and
  draws nothing for it.
- Use the turn. Queued steps run one after another while the turn has time
  left before the next frame. A step says how much it did and returns. It
  does not wait for the next turn when there is time in this one, and it does
  not start when there is not.
- Let preparation go on under a motion. A slide draws pictures, so it leaves
  time in each scan. Work that the user waits for gets a share of that time,
  and its thread is never kept from running by a motion that fills every scan.
  Nor is a visible step (`gui_schedule`): one that finds no room for two
  refresh periods, 32 ms, runs after the next frame all the same, once in each
  such time, and never before an input. The motion may skip a scan for it, so
  a step stays well below one. Steps that are over sooner go together for half
  a period: a page is built of dozens.
- Move pictures. A motion that covers most of the screen shows pictures drawn
  before it began, in [one pass](graphics.md#one-pass-over-a-scene). Draw
  widgets again only for what the motion uncovers, a band at a time.
- Show that the input arrived. A press has a visible effect in the next frame
  even while something else moves.
- Bound the memory of all of the above, and keep a plain path for when there
  is none left. The plain path is allowed to be slower.

## Checking a change

QEMU counts work and the watch measures time. QEMU does not show what PSRAM,
the panel's scan or a starved thread cost, so a good time on QEMU proves
nothing. The count of work is the same on both.

1. On QEMU, assert the count: files read, catalogs parsed, objects built,
   pages of the NAND read, frames that drew widgets. A second opening of a page prepares nothing
   that the first one kept. A test of this kind fails when a cache stops working,
   and does not depend on the speed of the host. `qemu_page_reads` prints the pages of the NAND
   that each opening reads, in English and in Chinese: the watch takes 0.35 to 0.44 ms for one.
2. On the watch, run the [step table](../development/testing.md#step-tables-on-the-watch)
   of the surface with the [performance monitor](#performance-monitor).
   `ws_step.respond_ms` and `ws_step.pace_as` turn the budgets into checks,
   and the tables `ui_speed` and `daily_speed` check them, one for the launcher
   and Settings, the other for the control center, Steps and Breathe, in an
   image with the [tests' applications](../development/testing.md#the-tests-applications):
   the grid of a few icons goes nowhere under a finger, and is no reference.
   The table `music` has Now Playing's, with the time that a cover takes.
   A RAM image reads no flash. After a change to what a page reads, run the two tables of
   speeds [from an installed image](../development/testing.md#speed-tables-from-the-flash), in Chinese.
3. Compare with the launcher in the same image. Give both numbers in the
   commit message of a change to a surface: the time to the first motion and
   the frames a second.

## Performance monitor

`CONFIG_JANUS_GUI_PROFILE` builds the monitor. It is off by default and
belongs in no release: every recorded span costs time on the paths it
measures. [`main/perf.conf`](../../main/perf.conf) turns it on for a watch
build.

[`trace/ui.h`](../../trace/include/trace/ui.h) lists the stages. These
answer why nothing moves yet:

| Stage | Meaning |
| --- | --- |
| `response` | From the release or button press until the first frame of the motion it started is on the panel |
| `job_wait` | A queued GUI step, from its request until it starts |
| `prepare_wait` | A page's files, from the request until the file worker begins |
| `prepare` | The worker's whole preparation of a page |
| `resolve` | The part of it that reads the font catalog and resolves the fonts |

An input asks for a motion once. The next input replaces one that led to
none, and one older than 2 s no longer counts, so that a motion that starts
by itself is not taken for an answer.

A development image answers over the [command
transport](power-management.md#optional-measurements):

| Command | Response |
| --- | --- |
| `perf` | Frames written since the last reset, the median, p95 and longest time between them, the scans skipped, and count, median, p95 and longest of `response` |
| `perf stages` | One line a stage that has samples: name, count, total and longest time in microseconds, sum of values |
| `perf samples N` | Samples from sequence number N on: number, end time, duration, stage, value |
| `perf reset` | Starts over |

Reading does not stop the measurement. Reset, make the movement, then read.
Time between frames counts only while frames follow each other within
100 ms, so a pause between two movements is not a slow frame.
