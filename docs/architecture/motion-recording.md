# Replaying and recording movement

The step counter and the wrist gestures are judged by movement, and a change to
either needs the same movement twice. Two development facilities give it: one
writes down what a watch on a wrist goes through, the other plays it again.

| Facility | Fragment | What it does |
| --- | --- | --- |
| [Replay](#replay) | [`main/replay.conf`](../../main/replay.conf) | Feeds recorded samples to the running firmware in place of the sensor's, and gives back each step, gesture and change of the screen with the time of its sample |
| [Recording](#recording) | [`main/record.conf`](../../main/record.conf) | Writes the sensor's samples, the touches, keys and changes of the panel, and what the rules made of the movement, into unused blocks of the flash |

Both are off by default and no code of them is in a normal build. The samples
are personal data: keep them out of the source tree.

## Replay

### What takes part

A replay replaces the sensor and nothing behind it. The
[collector](../../services/health/zephyr/motion.c) waits for its interrupts,
drains its FIFO, changes the batch length, parks and reports discontinuities as
it always does, and `motion_consume()` gets the batches with their boundaries.

```mermaid
flowchart LR
    L[Command line] --> P
    subgraph P[Replay device, accel0]
      Player[accel_player: recording, FIFO, movement interrupt]
    end
    P -- Zephyr sensor API --> C[Collector]
    C --> O[outcome_consume]
    O --> M[motion_consume: steps, wrist]
    M --> T[Topics] --> S[Screen]
    T --> O
    O --> W[replay: rows]
```

| Part | Owner | Role |
| --- | --- | --- |
| Device | [`accel_replay.c`](../../drivers/sensor/accel_replay.c) | A Zephyr sensor device, `janus,accel-replay`, that `main/replay.overlay` names as `accel0`. Its timer stands in for the chip's interrupt line |
| Player | [`accel_player.c`](../../drivers/sensor/accel_player.c) | What the chip does with movement, without a clock: the recording, the FIFO's watermark and the movement interrupt. Portable C |
| Outcome | [`outcome.c`](../../services/health/outcome.c) | Sits between the collector and the consumer and tells what goes in and what comes out, for the replay and the recording. Portable C |
| Rows | [`replay.c`](../../services/health/replay.c) | Writes that down for the length of a replay. Portable C |
| Commands | [`zephyr/replay.c`](../../services/health/zephyr/replay.c) | `replay` over the command transport of the [power diary](power-usage.md) |
| Host | [`tools/webota/replay.mjs`](../../tools/webota/replay.mjs) | Loads a recording, starts it, reads the rows: in QEMU, on a watch through the web page, or on the host itself |

Zephyr's sensor emulation (`emul_sensor`) sets one channel value at a time and
has no FIFO, trigger or clock. A device of the same API is what lets the
collector stay as it is. The real sensor's driver is still built, but nobody
brings its chip up.

### Time

A recording is samples 20 ms apart, counted from its start. It is made of
stretches: a gap between two of them is a time without samples, as when the
watch was parked. All times that a replay reports are milliseconds of the
recording, so they do not depend on when it was started.

- The collector takes a sample's time from the device (`accel_replay_now()`)
  instead of the uptime at which it drained the FIFO. In a normal build that
  one line reads the clock. So a batch that is late has the time it should
  have, and two runs give the same times.
- In real time that is the uptime of the sample, and gestures light the screen.
- Faster than real time the samples would lie in the future. They are dated
  back, so that the last one is a second old at the end. The display's own rule
  drops a gesture of that age, so a fast replay never turns the screen on or
  off. The gestures are reported all the same.
- One interrupt gives exactly the watermark's number of samples. A chip read
  late gives more, but then the batches would depend on the load.

### Light

`main/replay.overlay` also names a [heart rate sensor](heart-rate.md#the-sensor) that plays a recording, as `heart0`. Its
readings are kept by the second, 25 of the light, one without it, one with the second lamp, and whether there was
skin. Second N goes with the samples from number 50 N on. While a heart rate is measured the seconds come at the
time of the replay's samples (`accel_replay_line()`), at any speed, and are dated as those are. A second that
is not there between others comes without a reading. [`pulse-record.mjs convert`](heart-rate.md#its-file) makes the
lines that load both from what a watch recorded.

A measurement that begins during the replay is given the rest of it, and one that was there before all
of it. Before and after the replay, and behind the last second, the light is the simulator's, made by rule. So is
the movement before and after it.

### Rest, gaps and parking

Before and after a replay the device gives a watch that lies still, until the
collector parks. A start and an end are reported to the collector as a read
error, the way a FIFO overrun is. It restarts the stream and tells the consumer
`MOTION_RESET`. The consumer keeps over that how much the arm moved lately, so the replay
has it forget this too (`motion_forget()`). So a replay neither starts with a
state from before nor leaves one behind.

While the collector is parked, the player looks for the movement that would
raise the chip's interrupt, with the settings of the
[driver](../../drivers/sensor/sc7a20h.c): a conversion every 80 ms, a high-pass
filter that also runs during the stream, and 64 mg on any axis for longer than
one conversion. The samples up to there are never read, as on the watch, and the
stream goes on with `MOTION_RESUME`. The filter's corner is taken as 1/500 of
the sampling rate. That is what the settings mean on chips with the same
registers. It is not measured on this one.

In a gap the watch lies still in the last pose, and nothing wakes it before the
gap ends. The sample after a gap always wakes a parked collector, since
something did wake the watch there. So a
recording that this watch made while parking parks and wakes at the same samples
again.

### Commands

They come in and are answered like `usage`, over the page's link, or as
`x replay ...` in a QEMU script.

| Command | Effect |
| --- | --- |
| `replay` | One line: `state` (`empty`, `loaded`, `running`, `done`), `samples`, `spans`, `room`, `end` and `at` in samples, `speed`, `rows` and `lost`, and `light` in seconds |
| `replay clear` | Forget the recording and the rows |
| `replay light N BASE64` | Seconds of light from number `N` on, up to 3: for each 25 readings, the one without light, the one with the second lamp and 1 for skin, as little-endian 16-bit numbers, 65535 for none |
| `replay put AT BASE64` | Samples from number `AT` on, as little-endian 16-bit x, y, z in mg. In order; the same line again changes nothing |
| `replay check` | `crc=`, the CRC-32 of the recording: each stretch's first number, as 32 bits, and its samples. `lightcrc=`, the same of each second of light |
| `replay start [SPEED]` | Forget the rows and play from the beginning, up to 100 times as fast |
| `replay stop` | End it where it is |
| `replay rows N` | Up to 64 rows from number `N`, as CSV |

A line holds 29 samples, so ten minutes take about 1040 lines.

A row has `seq`, `ms`, `kind`, `value` and `extra`:

| Kind | `ms` | `value` | `extra` |
| --- | --- | --- | --- |
| `reset`, `resume` | First sample of the new stream | | Milliseconds skipped before it |
| `wrist` | First sample of the batch from which gestures are on or off | 1 or 0 | |
| `screen` | First sample of the batch that saw the screen change | 1 on, 0 off | When it changed, in real time, else 0 |
| `raise` | The confirming sample | | |
| `lower` | The confirming sample | 1 if the hand was put back | First sample away, or back |
| `cancel` | The confirming sample of the `lower` it takes back | | |
| `steps` | Last sample of the batch that confirmed them | How many | |
| `turn` | The sample at which the dial begins to turn toward the eyes, or at which that has come to nothing | 1 or 0 | |
| `worn` | First sample of the batch that saw the watch [leave the charger](services.md#after-a-long-rest) | 1 | |

A raise ends its turn without a row of its own. A turn that begins and ends within a
batch has none at all: nobody is told of it.

The consumer looks at the screen once a batch. `ms` of a `screen` row is
therefore not when the panel changed but the exact input of the rules, which is
what a second run needs to come out the same.

Steps of a replay go into the day's count like any others. Use a build whose
`/user` is volatile.

### Comparing with the host

`replay.mjs host` builds the collector, the consumer, the step counter, the
gesture rules, the player and the rows from this tree with the host's C compiler
([`tools/replay/`](../../tools/replay/)) and runs a recording through them. Only
Zephyr's calls and the data center's are replaced, by a few functions that never
wait. The host has no screen: `--seen` takes the `screen`, `wrist` and `worn` rows of
another run. With them the two runs must agree row by row, and `replay.mjs
compare` says where they do not.

## Recording

A day on the wrist, kept on the watch until it is read out. It is the only
facility that writes to the flash past the file system, so most of its design is
about what it must not touch.

### Three builds

One fragment makes three builds. Each has an overlay that says which blocks the
[NAND driver](../../drivers/nand/) may change at all, and an option that says
which code is built.

| Build | Option | Overlay | Can change | What it is for |
| --- | --- | --- | --- | --- |
| Check | `JANUS_RECORD_CHECK`, the default | `main/record_check.overlay` | Nothing. The write path is not compiled | See that the window is what it should be |
| Trial | `JANUS_RECORD_TRIAL` | `main/record_trial.overlay` | Block 704 | Write one block full, read it back, erase it |
| Day | `JANUS_RECORD_DAY` | `main/record.overlay` | Blocks 704 to 793 | Record |

All three need `-DJANUS_RAM_IMAGE=ON`, so that `/user` is a volume in RAM.
A build whose `/user` is the real partition does not compile. Nothing else in
such an image writes to the flash: the protection covers the partitions, the
bad block table and its spare blocks, and with the spare blocks protected the
bad block layer swaps nothing.

The check and trial builds record as well, but only into memory.

### The window

Blocks 704 to 793 of the chip, 11 MiB, lie in the middle of the `user`
partition. On the Pro Max+ it was chosen on, the blocks behind them still hold data
of the stock system, which no JanusOS has written over. littlefs hands out blocks
from a start that it derives from the file system's content, so an unused middle
is likely but not certain. Hence the checks. They run at the start, before each recording, each erase and each
trial, and with `record check`:

| Check | `refused:` |
| --- | --- |
| The chip has 1024 blocks of 64 pages of 2048 bytes and takes writes | `chip` |
| No block is swapped for a spare one, so a block of the partition is a block of the chip | `table` |
| The driver would change exactly the blocks this build is for, asked for each of the 1024 | `protection` |
| `user` is where the devicetree has it, with its size | `partition` |
| Its file system mounts, read only and never formatted, at `/record`, and can be walked | `mount` |
| No block of the window is in use by it (`lfs_fs_traverse`) | `used` |
| The window can be read | `read` |
| There is a free page | `full` |

If one fails, the flash is left alone, the recording goes into memory, and the
status says so.

Then every page of the window is read. A block is blank (all `0xff`, spare bytes
too), a recording's (pages with the magic and a right checksum, and otherwise
only torn ones), torn (nothing legible, as after a power cut in its first page
or in an erase), something else, or marked bad. Only blank blocks are written.
Only a recording's and torn ones are ever erased. Something else is left as it
is, even though the file system does not use it.

Pages are written in order, each once:

- A block is erased just before its first page, although it is blank.
- After a restart the recording goes on behind the last page that is not blank,
  leaving one page out: a cut may have begun to program it without a trace. A
  block already begun is gone on with, never erased.
- A block that fails is given up, neither marked nor swapped, and the page goes
  to the next one. After the third such block the recording stops.
- With the last page of the window it stops, marks that page and says `full`.
  It never starts over.

### What is recorded

| Record | When | Data |
| --- | --- | --- |
| Samples | Every batch of the collector | x, y, z in mg as read, the time of the first, and how it follows the last batch: next, after lost samples, after a park, or with its time corrected |
| Start, stop | A session begins or is ended | The firmware's version |
| Clock | At the start, every 15 minutes, and when the time or the zone is set | Seconds since 1970, minutes from UTC |
| Panel | The panel turns on or off | Why: a key, a finger, the wrist, a notification, the timeout |
| Touch | A finger touches, moves or leaves | x, y |
| Crown, key | Each time the encoder says that it turned; a key goes down or up | Steps or phases; which key |
| Battery | The percentage or the charging changes | Percent, charging, mV |
| Outcome | As the [rows](#commands) of a replay, for each batch | Kind, value, extra |

Each has the uptime in ms. What is told is what the hooks see: whether the
gesture layer took a touch for a tap is not recorded, and is to be worked out
from the path.

### Format

A page of the flash is a page of the recording and is readable alone.
[`trace/record.h`](../../trace/include/trace/record.h) defines it: 32 bytes of
header with a magic, version, flags, session, page number, uptime, the count of
dropped records and a CRC-32, then the records. Samples are in blocks of up to
32. The first one of a page or after a boundary is whole. The others are the
differences from the one before, each axis in as many bits as the largest
difference of the block needs. Nothing is lost by it, whatever the samples are.

On recordings of this watch and of public data sets a sample takes about 3 bytes
instead of 6, with everything else that is recorded: 1.5 in bed, 4 on a walk,
and 6 in the worst minute. Rice codes would save another 8 % of the samples,
which is not worth their code.

### From the hooks to the flash

```mermaid
flowchart LR
    O[outcome_consume] --> R
    H[Hooks: pointer, crown, keys, panel] --> R
    T[Topics: clock, battery] --> R
    R[trace/record.c: pages in RAM] --> Q[Queue record, lowest priority]
    Q --> W[window.c] --> N[Raw NAND driver]
```

`trace/record.c` is in the lowest layer, so that a hook is one call from
wherever something happens. Without the option the calls are empty. Telling
packs into a page in RAM with interrupts locked for one record at a time. It never waits,
allocates or logs. What finds no room is counted and dropped.

There is no timer. A full page is handed to a queue of the lowest priority by
the thread that filled it, so the processor is awake already. While a finger is
on the glass the pages wait, unless half of the 128 are full. At a power off
through the menu the last page is written although it is not full.

At 50 samples a second and 3 bytes a sample a page holds 13 seconds, so there are
270 page writes and 4 block erases in an hour of movement, and none while the
watch is parked. A day with 11.6 hours of movement comes to about 3,100 page
writes and 49 erases, 6.4 MB. The window holds 5,760 pages: 21 hours of
movement, or nearly two such days. A block is erased twice for a recording, before
it is written and by `record erase`.

### Commands and states

| Command | Effect |
| --- | --- |
| `record` | The state, and what the last check, erase or trial found |
| `record check` | Look at everything, change nothing |
| `record start` | Record into the flash, or into memory if that is refused |
| `record start memory` | Record into memory, the newest 128 pages |
| `record stop` | End it. It does not go on by itself after this |
| `record sum BLOCK` | How many pages of the block are in use, and their CRC-32 |
| `record read BLOCK OFFSET` | Up to 1488 bytes as base64 |
| `record erase 704-793` | Day build only. The window must be named in full |
| `record trial 704` | Trial build only |

A job runs on the queue and the command returns at once: ask `record` until it
does not say `busy`. All but `stop`, `sum` and `read` are refused with `-EBUSY`
while something is recorded. Each can be given again without harm.

A recording that nobody stopped goes on by itself five seconds after a restart
of the same build, as a new session. What happens in those seconds is kept in
memory and goes with it. A recording that was stopped, or that is full, does
not go on.

The first line of `record`:

| Field | Meaning |
| --- | --- |
| `state` | `idle`, `busy` or `recording` |
| `job` | What it is busy with |
| `to` | `flash`, `memory` or `none` |
| `ended` | `never`, `no`, `stopped`, `full` or `failed` |
| `session`, `pages` | The session, and the pages of it that are stored |
| `waiting`, `lost`, `errors` | Pages still in RAM, records dropped, blocks given up |
| `free` | Pages left in the window |
| `memory`, `flash` | The blocks that `sum` and `read` have something of |

### On the host

[`motion-record.mjs`](../../tools/webota/motion-record.mjs) gives the commands
through the web page and exports: it asks for each block's checksum, reads the
block unless its file already has it, checks it, and saves the file. So an
export that was cut off goes on, and one of a running recording fetches what is
new. `show` turns the file into text.

`replay.mjs` takes the exported file in place of a CSV. `replay.mjs host FILE
--check` runs the day through the firmware's own files and compares each gesture
and the steps of each stretch with what the watch made of it as it recorded.
Each time the collector started over, the host starts over too.

Where the power was cut the last batch may be stored without what came of it, so the
steps of that last stretch and the gestures in its last 200 ms are not compared.
Two things can still make them differ although nothing is wrong:

- The recorder does not keep the collector's batches, which are at most 200 ms.
  The host cuts its own, and may see the screen change up to a batch later than
  the watch did.
- A session that begins in the middle of a stream, or a lost page, starts the
  step counter's groups of four samples elsewhere. The steps up to the next park
  can then be off by a few in a hundred. The replay also takes the wearer to have
  moved as in daily life before that. If they had rested, the watch
  [asked for more](services.md#wrist-gestures) of a raise for some minutes.
