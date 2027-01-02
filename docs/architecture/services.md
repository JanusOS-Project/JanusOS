# System services

[Service startup](../../services/core/start.c) creates storage, a system work
queue and a data center executor. It then publishes the device's
[identity](device-info.md) and starts time, settings, power, the power
profile, haptics, Do Not Disturb, health, reboot handling, and with their options the phone
service, the [companion](companion.md) and the web link.
The confirmation service coordinates trial boot with startup and storage.
Services can outlive every visible page.

| Responsibility | Source | Important boundary |
| --- | --- | --- |
| Time | [time](../../services/time/) | Translate the clock source into published time |
| Settings | [settings](../../services/settings/) | Publish initial values and serialize changes |
| Power | [power](../../services/power/) | Interpret samples, charge state and alerts |
| Haptics | [haptics](../../services/haptics/) | Apply the [pulse and suppression rules](input.md#haptics-service) to system requests. `settings/haptics` turns off all of it but the search for the watch |
| Do Not Disturb | [quiet](../../services/quiet/) | Say whether anything may [disturb the user](quiet.md) now. The rules are pure C, with a second implementation against them in the tests |
| Health | [health](../../services/health/) | Convert sensor readings to topic payloads. Keep the [steps of the last days](#activity-history) |
| Persistence | [storage](../../services/storage/) | Queue work, isolate the settings backend and measure `/user` on its own thread |
| Boot confirmation | [confirm](../../services/confirm/) | Coordinate UI readiness and the boot record |
| System control | [system](../../services/system/) | Publish the device identity once; keep reset, power and identity reads in the hardware backend |
| Power diary | [usage](../../services/usage/) | With `CONFIG_JANUS_USAGE`, give the [diary](power-usage.md) its minutes and keep its records in a log. Never wake the CPU for it |
| Update connection | [weblink](../../services/weblink/) | Coordinate the link with the running system |
| Phone | [phone](../../services/phone/) | Carry the question [whether somebody may connect](companion.md#pairing-and-the-user) between the link and the topics: a web page or an app, and with `CONFIG_JANUS_COMPANION` a phone's pairing. With that, have the storage load and delete the bonds too. It knows nothing of what a phone says |

## Readiness is a protocol

A service needing persistent settings registers a boot hold before issuing
its load. Complete the hold through the boot helpers on success and failure.
The boot thread waits within a budget. Subscribers must see a coherent initial
state even when storage is unavailable. Check both the normal and delayed
load paths when adding a setting.

A [RAM image](../development/ram-image.md) gives the storage a function that fills its empty
`/user`, `services_fill_user()`. It runs right after the mount and before the first load.

Use short callbacks on the shared system queue. Schedule a later step for a
long operation. Keep backend types inside the relevant `zephyr/` directory.
Follow the [service guide](../guides/adding-a-service.md) for a concrete path.

## Before a restart

`system/reboot` calls `svc_stopping()` on the system queue before it resets
the board. The port calls `services_stopping()` before it turns the power
off. Both have the services store what they keep for the next start, bounded
to about a second whatever the flash does. Today that is the
[activity history](#activity-history) and then the power diary, which get the
second together: the user's data goes first. Before both the light of the
[heart rate sensor](heart-rate.md#light-and-movement) goes off, which a
restart does not reset. Settings are not part of it: one
saved in the last `CONFIG_JANUS_STORAGE_SAVE_DELAY_MS` may be lost. A phone's
bond is not at risk, as it is
[written at once](storage.md#settings-of-zephyrs-own-subsystems).

With `CONFIG_JANUS_COMPANION` they then end the link, so that a phone hears that the
watch goes instead of missing it seconds later. The web link's thread does it while
the queue waits, for 1.2 s at most: one for the companion's last words, the rest for the
end of the connection. In QEMU it takes about 30 ms with a phone and next to nothing
without one. The link does not come back, so `system/reboot` finds out first whether
there is a place to ask for the recovery menu in, and leaves all as it is without one.

## Calendar updates

The time service reads the RTC on the shared system queue at minute
boundaries and after a clock or zone change. If the RTC is busy, it
reschedules the same work once after 20 ms. The retry reads a fresh
timestamp, keeps any pending zone change and anchors the next tick to
the calendar minute. A second failure restores the usual one-minute
retry interval. Normal operation has no extra timer.

`time/set` takes a moment in UTC, as phone sync has it. `time/set_local`
takes the date and time a clock in the watch's zone is to read, as a person
sets it: only the service has the zone table, so it works out the offset in
force at that moment, not the one in force now. A time that the start of
summer time skips reads later by the change; one that its end repeats is the
first of the two. Its `second`, 0 unless given, is for whoever changes the date and
leaves the time of day going. Years run from 2000 to 2099, as the RTC's calendar does. A
date or a time that does not exist is refused and changes nothing.

`settings/time.automatic` says who sets the clock, 1 by default: a phone, when there is
one, or only the user. The time service takes either command from anybody all the same.
Whoever acts for a phone asks for it ([companion.md](companion.md#set-the-time)), and so
does the page that sets the clock by hand
([system-surfaces.md](system-surfaces.md#who-sets-the-clock)).

`settings/locale.automatic` says in the same way whose the language is, 1 by default: the
phone's, when there is one, or the user's own choice. The settings service takes a
language from anybody. Whoever acts for a phone asks for it
([companion.md](companion.md#whose-language-the-watch-speaks)), and whoever acts for the
user sends both fields in one command
([system-surfaces.md](system-surfaces.md#language-selection)). A setting stored before
the field existed has no key for it and loads with 1, its language and clock format kept.

The [zone table](../../services/time/zones.c) is short, and a phone may be in any
zone. `settings/time` therefore also takes a fixed offset by the name `UTC+hh:mm` or
`UTC-hh:mm`, up to 14 hours. It never changes to summer time by itself: whoever set it
has to set the next one. The query `time/zone` says whether the table has a zone and
its offset at a moment. For a fixed offset it says `DC_ENODATA`, as that is no zone.

## Battery cadence

The watch enables `CONFIG_JANUS_POWER_MINUTE_POLL` for a 60 s period.
The power service listens to `time/clock` on its own executor. Ignore
events more than two seconds into a minute and minutes already covered
by a fresh reading. A separate 62 s deadline covers a failed RTC or a
missing publication. Other periods use their own timer. Startup and
charger events always queue a reading directly. Resetting the deadline
cannot remove a charger notification queued while a sample is in flight.

One reading averages 22 conversions, each with an interrupt of its own. In
the dark they were most of the watch's wakes, for a charge that nobody sees
and that falls by much less than 1 % in some minutes. With
`CONFIG_JANUS_POWER_DARK_POLL_S`, 300 s on the watch, the service lets
minutes pass without a reading while the screen is off. This holds only on
the battery and above the low level, so that the charger and a low battery
are followed as before. It also needs a charge that is known: after a failed
reading, and while `CONFIG_JANUS_POWER_SMOOTH` still moves the published
charge towards the one read by 1 % a reading, the period stays at 60 s. The
deadline moves along to 302 s. When the screen comes on with a reading older
than 62 s, or after a failed one, a new one follows after two seconds.

The power service tracks external supply independently of battery current.
`CHARGER_PROP_ONLINE` gives the supply status. A stopped charger still
counts as attached. A lost online reading leaves the last known input
intact for edge detection and cannot manufacture a cable event. A
current-only gauge may inhibit saving while charging without claiming to
know the cable state.

A [profile publisher](../../services/power/profile.c) reads the latest
settings and saver states on the system executor. It applies
[temporary limits](../../power/include/power/preferences.h) and publishes
only changes. Late loads and settings edits go through the same path.

## Motion sampling

With `CONFIG_JANUS_MOTION`, the health service starts one
[collector](../../services/health/zephyr/motion.c) for `accel0`. It owns the
sensor and passes bounded batches of three-axis samples in mg to the service.
The collector runs one priority above the service queue so a synchronous
battery measurement cannot delay a FIFO read until the buffer overflows.
A gap starts a fresh stream. Unavailable hardware leaves the rest of the
service running. See [the FIFO contract](drivers.md#wrist-accelerometer).

On the Max+ the [overlay](../../main/boards/hk10promax_sf32lb525uc6_plus.overlay)
defers the sensor's driver, and the collector's thread brings it up. A bus
that hangs keeps the CPU, so the thread does this at a priority below the GUI
and the boot thread, and goes up to its own before the stream starts. A sensor
that does not come up is tried again about 1, 5 and 30 s after the start. Then
the collector logs `accelerometer unavailable` once and ends. Between the
tries the supply is off and the thread sleeps without a power request, so they
cost three short wakes. Steps, gestures and the wake pin begin with the first
batch, whenever it comes. Until then `health/steps` is not published, and the
[history](#activity-history) keeps what it has.

With `CONFIG_JANUS_MOTION_IDLE`, four seconds of four-frame averages within
40 mg per axis of a fixed pose parks the stream. The collector waits indefinitely on a
motion interrupt. The first two seconds use four frames per interrupt for
prompt gesture recognition. Longer motion uses ten frames, still at
50 Hz. A gesture in progress requests four-frame batches again for
at least 400 ms, using the Zephyr batch duration attribute in ticks.
A timeout of twice the batch duration covers missed interrupts. A bus error or FIFO overrun resets the stream. Repeated
route failures fall back to continuous sampling and repeated acquisition
failures stop the worker. The collector timestamps frames 20 ms apart.
While a [heart rate](heart-rate.md#light-and-movement) is measured, `motion_hw_stay()`
keeps four-frame batches and the stream going, on an arm that is still too.

For bench work, `CONFIG_JANUS_MOTION_STATS` reports cumulative samples,
notifications, timeouts and errors. `CONFIG_JANUS_MOTION_CAPTURE` also logs
batches of signed little-endian XYZ triples in base64 with the first sample
time and a discontinuity flag. Both options default off. Treat captures as
personal data and keep them outside the source tree.
`CONFIG_JANUS_MOTION_REPLAY` [replays recorded movement](motion-recording.md) through
the same collector and says what it gives. `CONFIG_JANUS_RECORD`
[records it](motion-recording.md#recording) for a day.

## Steps

A wrist shakes in walking, and also in washing up, folding clothes or brushing teeth. So the
steps are found in two stages. The
[adapter](../../services/health/steps.c) averages each axis over four samples, across the
borders of the FIFO's batches, and has 12.5 readings a second. The Bangle.js counter finds the
strokes in their magnitude and reports them from the sixth regular one on. The
[gate](../../services/health/walk.c) sees the same readings and decides whether these strokes
are steps: only those that belong to a walk count. They go into the
[activity history](#activity-history), whose sum for the local day is the `health/steps` state
of the watch face's Steps complication. There is no storage write per step. How long there was
a walk is what the [reminder to get up](alerts.md#the-reminder-to-get-up) goes by.

### What a walk is

Every 0.96 s the gate looks at the last 5.12 s. All of this must hold:

| Condition | Why |
| --- | --- |
| In each of the last three seconds the magnitude varies by 0.2 g or more. For a walk to begin, in every second of the window | A foot that comes down shakes the arm, however still the hand is held. After a rest a few strokes would be all there is in the window, and would follow any rhythm |
| One rhythm of 1.2 to 2.3 Hz is the strongest | So fast do people put one foot before the other |
| Or one of up to 3.3 Hz, if it has 2.5 times the power of the strongest slower one and each second varies by 1 g | Nobody walks as fast as this, it is a run. A runner leaves the ground, and in the air there is nothing to pull at the wrist. A hand that brushes or scrubs is as fast but seldom as strong. The factor keeps the harmonics of a hard step from passing for a run |
| The rhythm holds 45 % of the movement's energy, or the movement repeats to 45 % after two steps. To go on with a walk, 33 % is enough | Steps follow each other like a clock, housework does not. After two steps the same foot and the same arm are back, which is still seen when the swing of the arm hides the single step |
| The same in two looks in a row, which see 6.1 s together | Work falls into a rhythm for a moment, but seldom for longer |

The conditions follow the idea of M. Straczkiewicz, E. J. Huang and J.-P. Onnela,
[A "one-size-fits-most" walking recognition method for smartphones, smartwatches, and wearable accelerometers](https://doi.org/10.1038/s41746-022-00745-z),
npj Digital Medicine 6, 29 (2023). Their method takes a wavelet transform of a whole recording
on a computer. The gate has its own code: a Fourier transform of 64 readings and the
autocorrelation at the distance of two steps, both in integers.

### Steps that come late

Until a walk is confirmed its steps wait, for at most 11 looks or 10.6 s, and then count all at
once. A walk of less than about six seconds therefore gives nothing. While a walk goes on its
steps count at once. When the signs of it stop, at a door or a turn, the steps wait again and
count if it goes on. At the eleventh look without a sign the walk is over, and the next one needs
its own confirmation.

Steps count at the moment they are confirmed. A quarter of an hour or a day that ends in
between gets those few too little and the next one too much: at most about 40 steps, which is
what a run makes in this time, and usually none. The sum of both is right. The history has
buckets of 15 minutes, so this is not worth a time for each step.

A gap in the stream drops the pending strokes, the partial group and every step that waits, and
keeps what was counted. The sensor parks after four seconds of rest and comes back with a gap,
so a walk after a longer stop is confirmed anew. Its first steps are not lost by that, they wait
like those of any walk.

### What it gets wrong

This was given up knowingly. The figures are from public recordings of people at home, outdoors
and at tasks, and compare with the Bangle.js counter alone.

| Given up | How much | Why |
| --- | --- | --- |
| Minutes with only some walking in them | Of the steps in such minutes, up to 80 of them, 63 % count. From 100 steps a minute on it is 98 % (CAPTURE-24) | A few slow steps between two tasks look like the tasks |
| Stairs down | 66 % count, and 95 % of those up (PAMAP2) | The shock of a hard step is so short that its harmonics hide the rhythm. To add them up lets housework in |
| Strokes at the pace of steps | Bouncing a ball still counts, to 97 % (WISDM), vacuum cleaning to 58 % (PAMAP2) | They are as strong and as regular as steps. What stops them stops walks |
| Walks under 6 s | Nothing by themselves. Near a longer walk they count with it, in all about half of their steps (OxWalk) | So short a time is not enough to tell a walk from a few strokes |

Two more are known. Work directly after a walk can keep the walk open while its strokes are
regular. And a hand that rests on a trolley or a rail may shake too little.

People who took no part in the choice were tried once, at the end. Of 19 people with marked
steps at home (OxWalk) the false steps in minutes without a step fell from 2203 to 729, and the
median error of a recording from 19 to 14 %. All steps together are 11 % too few instead of
15 % too many: who walks slowly and in short pieces loses up to half. For 75 people over a day
(CAPTURE-24) 80 % of the counts in walks are left, and 37 % of those outside. In an even, a half
regular and an irregular walk of 30 people (Clemson) the error is 4 % as before, 15 instead of
13 %, and 19 instead of 30 %.

The share of 45 % is a balance. A lower one finds more of the slow walks and lets in more
housework, a higher one does the opposite. Of the values tried it has the least error in the
steps of whole recordings among those that keep housework with a counted number of steps, and
such recordings of housework, desk and car together, within 15 % of the truth. Judge a change
by recordings of people with marked steps, and by some that took no part in the choice. The
cases in [tests/motion](../../tests/motion/test_steps.c) are made up: they show that the rules do
what they say, not that the rules are right.

### What it costs

The state of the stream takes 200 bytes, the gate has 1.2 KB of code and needs 472 bytes of the
collector's stack while it looks. On QEMU's Cortex-M33 without DSP instructions a second of
samples takes 8700 instructions at rest and up to 16 300 in motion, of which the counter and the
averaging need 6000. That is about 0.7 ms at 24 MHz with one instruction per cycle. Cycles on the
watch have not been measured.

### Origin of the counter

The build uses Gordon Williams's
[Espruino stepcount.c](https://github.com/espruino/Espruino/blob/f73b627d72b73c007e69f356fe2dac1defd354ba/libs/misc/stepcount.c)
under [MPL 2.0](https://mozilla.org/MPL/2.0/). A [standalone adaptation](../../zephyr/patches/espruino/0001-stepcount-per-stream.patch) keeps the upstream
coefficients and cadence gates, with per-stream state, a local integer square
root and no JavaScript dependency.

## Activity history

[activity.c](../../services/health/activity.c) is the one place that steps are counted
into, whatever counted them, and that [heart rates](heart-rate.md#the-history) are told to. What
follows holds for both: each has a history of its own, by the same code. It keeps them in buckets of 15 minutes of Unix time, each
with the offset from UTC at which it was counted. The buckets are the only record.
Today's total in `health/steps` is the sum of those that belong to the local day, so a
day that begins, a journey and a clock set anew need no rules of their own. The
[arithmetic](../../services/health/history.h) knows no clock, lock or flash and is
tested by itself.

The query `health/history` gives the buckets from a moment on, the oldest first and as
many as the caller's buffer holds, with the key to go on from. The
[companion](companion.md#history-of-activity) pages through it for a phone. The number
`id` stays the same for as long as nothing was lost. After a loss there is another one,
and a reader starts again from 0.

`CONFIG_JANUS_HEALTH_HISTORY_DAYS`, 8 by default, is how far the history goes back at
least. A day takes 768 bytes of RAM. A quarter of an hour without steps has no bucket and
takes no room, so a watch that is taken off at night keeps more days than that. The
oldest bucket makes room for a new one.

The daily goal in `health/steps` is the stored setting `settings/health`,
`CONFIG_JANUS_HEALTH_STEP_GOAL` until somebody changes it. The step that makes the day's
total reach it is told of by [`health/goal`](alerts.md#the-step-goal), once a day.

### A clock that is set

| What happens | What the history does |
| --- | --- |
| Nobody has set the clock yet | Steps are counted, and `health/steps` has them. Their buckets are *loose*: neither stored nor given out, and the query says `DC_ENODATA` |
| The clock is set for the first time | Loose buckets move by the same jump and are then ordinary ones. What was walked before is at its real time |
| The clock goes forward | A gap |
| The clock goes back by less than a bucket, as when a phone corrects it | The steps of the bucket that was counting stay with the one that counts now. None is lost |
| The clock goes back further | Buckets that would be in the future are deleted. `next` is before the key a reader asks with |
| The watch starts with a clock that is behind the last stored bucket | It lost its time with its battery. Nothing is deleted, and the clock counts as not set |

### What is stored

With `CONFIG_JANUS_HEALTH_HISTORY_SAVE` the history is also in the
[log](storage.md#logs) `health`. It is off by default, as it writes the flash all day
while the watch is worn. What has changed is appended every
`CONFIG_JANUS_HEALTH_HISTORY_SAVE_H` hours, 2 by default, at a minute the CPU is awake
for anyway, and [before a restart](#before-a-restart). Nothing is written while
nobody walks: heart rates wait for the next steps, or the restart. A crash loses the steps since the last append. Without the option
the history and the day's steps begin again with each start.

A block is little endian. It says what each history is from one bucket on up to the end.
Reading it back drops what earlier blocks said of that time, so a bucket stored while it
was counting, or deleted by a clock set back, is right after the next block.

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 2 | Version: 1 with steps alone, 2 with heart rates behind them. A block of another one is left out, with a line in the log |
| 2 | 2 | Buckets of steps that follow |
| 4 | 4 | `id` |
| 8 | 4 | `counter`, what the step sensor's own counter read |
| 12 | 4 | The bucket of steps this block is from. All ones if no bucket has changed |
| 16 | 4 | Bit 0: nobody has set the clock. The rest is 0 |
| 20 | 4 | 0 |
| 24 | 8 each | Buckets: start, then steps in bits 0 to 19 and the offset in minutes, signed, in bits 20 to 31 |

In version 2 follows, from the end of those on:

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 4 | The bucket of heart rates this block is from |
| 4 | 2 | Buckets of heart rates that follow |
| 6 | 2 | 0 |
| 8 | 12 each | Buckets: start, then two words that have, from bit 0 of the first on, the lowest and the highest rate (8 bits each), how many there are and how many at rest (5 each), and their two sums (13 each). The offset is in bits 20 to 31 of the first word, as with steps, and those of the heart rates go on in the second |

A watch without the sensor only writes version 1, and one with it does so as long as no heart rate has changed. A
block is checked as a whole before any of it counts: quarters in order, and heart rates whose mean is
between the lowest and the highest.

`counter` is for a sensor that counts by itself, also while the system restarts. The
first reading after a restart is compared with it. A lower reading means that the sensor
has started again too.

Counting never waits for the flash. Until the log is read, new steps are kept aside, and
`health/steps` is published once it is known what to add them to. What cannot be read is
missing. If that is all of it, the history starts empty with another `id`.

## Wrist gestures

[wrist.c](../../services/health/wrist.c) looks at every sample at 50 Hz. On a dark screen
[raise.c](../../services/health/raise.c) finds the turn that brings the dial to the eyes. On a
lit one it finds the arm that is lowered. Positive Z leaves the glass, X runs along the forearm
and negative Y points to 12 o'clock. The samples stay as they are for the steps and the
detection of rest.

An accelerometer tells one direction, up, and only while the arm is not shaken. It cannot tell
where the eyes are, nor a turn about the vertical. So the rule asks how the dial moved, not
only where it is. Missing profile data, disabling `settings/display.raise_to_wake` or enabling
the saver blocks gestures. Step counting continues.

### A raise

Nor does the rule know where the eyes are, only that the way to them lies on an arc from the
dial's normal toward 6 o'clock. Who looks down at a forearm in front of the body has the eyes
*above*, at 35°, and reads a dial that is nearly level. Who looks ahead, at a screen or a road, has
them *ahead*, at 65°, and brings the 12 o'clock side up. Both look at the watch.

A turn is a raise when all of this holds. The first and the third point have to hold for two
samples in a row:

- **The dial is in view.** Its normal is within 45° of the way to the eyes above, and its
  12 o'clock side is up by 15° or more.
- **The arm turned it there.** Within the last second up was at least 30° elsewhere on the
  watch, and the dial looked smaller: from above by 0.15 of its size or more, or from ahead by 0.4.
  A dial that was in view already and turns a little there does not count.
- **The turn slows down.** Up moved by less than 12° in the last 60 ms. Nobody has to wait for
  a still hand, but an arm that swings past does not stop.
- **The reading is gravity.** It is between 750 and 1250 mg.

A shock must not look like a turn. So up is a mean of 80 ms, and a pose the dial can turn away
from is a mean of 320 ms, about as long as the swing of a step or the shake of a handlebar. If
the dial comes into view for the third time within five seconds, the arm is at work: strokes,
strides or a road. Then the dial has to stay for eight samples. Somebody who looks stops there,
a stroke turns back.

The eyes ahead are for hands on a keyboard. They hold the dial level, so from above it is in view
all the time, and a look gains next to nothing there. From ahead it is a clear turn, and only one
way: the 12 o'clock side has to come up. The way back to the keys loses what the look gained, and a
hand that brings the 3 o'clock side up, to the face or with a cup, does not gain it.

An arm that is lifted straight out in front of the body, or laid on a desk, brings a level dial into
view as well. Nobody reads there: who wants to bends the elbow, and that tilts the dial toward the
eyes. Gravity cannot tell a straight elbow from a bent one, only how the dial ends. So the 12 o'clock
side has to be up a little, whichever way the arm came.

What was in view while the screen was lit counts as seen. An arm that is still up when the
time-out ends the look does not light the screen again. A raise is told once, however long the
screen takes to light. The pose from before a pause of the sensor stays valid, because the
sensor pauses only at rest. After lost samples nothing is known of the pose, and the first one
is no turn.

| Number | Why |
| --- | --- |
| 35° and 45° | Together they reach up to a dial pitched by 80°. Who reads tilts the dial toward the eyes by about 50° |
| 15° | An arm that is lifted straight out ends with the dial at −5° to 13°, a hand on a table at −10° to 10°. Who bends the elbow for a glance, with the arm low, tilts it by 20° or more |
| 30°, 0.15 | More than a forearm sways while it types or rests, less than the way up from any of these poses |
| 65°, 0.4 | Eyes ahead read a dial pitched by 50° to 80°. A level dial gains 0.4 when it comes up by some 30°. Less than that is the sway of hands at work |
| 1 s | The slowest natural raise. An arm that drifts for longer does not come to look |
| 12° in 60 ms | 200° a second. An arm on its way turns by up to 400° a second, and passes this shortly before it stops |
| 750 to 1250 mg | A raise adds less than a quarter of gravity as it ends |

### After a long rest

Who sleeps turns over and lays the arm down in many ways, and a light then wakes. A share says
how often the arm turned lately: each 80 ms it is noted whether the pose moved by 5° in 320 ms,
and the share fades to a third in eleven minutes. Below 12 percent the wearer rests. That holds
for the whole night of a restless sleeper too, who turns often but briefly, while an arm in use
turns much more. It ends some minutes after getting up. A rested wearer has to bring the dial
within 33° of the eyes above or 15° of the eyes ahead, and keep it there for 20 samples. Who looks
at the time at night does both. An arm that is laid down seldom does.

An hour at a desk is a long rest too, and there people read a dial pitched by up to 80°. The narrow
15° is what sleep allows: with 33° for the eyes ahead as well, the lights in sleep rise by a quarter.
To let the rest end sooner once the arm is in use finds hardly more looks than this, and lights
more often in sleep.

The share fades by time stamps while the sensor pauses or samples are lost. It starts at 25
percent, as in daily life.

A watch on the charger lies as still as the arm of a sleeper. Who takes it off there puts it on and is
up, so `motion_consume()` sets the share back to 25 percent as `power/battery` goes from external
power to the battery. Without that the first two minutes on the wrist would ask for a rested wearer's
look, 0.4 s later. A watch that lay on a table for hours cannot be told from a sleeper's.

### Ahead of a raise

`WRIST_TURN` says that the dial has begun to turn to the eyes and will be in view in 30 ms if
it goes on like that. The turn may be 20° by then. Where the dial has to stay for longer than
two samples, the event comes when it begins to stay, or while it stays if the turn before has only
run out then. Exactly one of `WRIST_RAISE` and
`WRIST_TURN_OVER` follows, within `RAISE_TURN_MS` of samples, also after lost samples or when
gestures are switched off. That is less than the rest after which the sensor pauses, so no turn
is open while there are no samples. A very quick turn gives `WRIST_RAISE` alone. Window
management [powers the dark panel](power-management.md#power-before-the-light) between them.

While a turn is going on the collector is asked for short batches. Their size changes when a
gesture is told, not which one or its time stamp.

### Known misses

On 94 people who took no part in the choice of the rule (CAPTURE-24, OxWalk) it lights the screen
37 % as often in sleep as the detector before it, and 20 and 9 % as often in the day, more often
for nobody. It finds 93 % of the turns that end as a look does, and 80 % after a long rest. Without
the 15° that would be 98 and 93 %, with 45 % of the lights in sleep and 38 and 29 % in the day.

Gravity tells of a turn and nothing else. A dial that is lifted level to the eyes, or a head that
bends over an arm that stays where it is, cannot be found.

A glance at a dial that stays flatter than 15° is not found, as an arm held straight out ends there.
One that is held out with the dial tilted by more lights the screen. So does an arm that goes down
slowly from a dial pitched by 70° or more once the screen is dark, as it passes the middle of the
view.

A look from a level dial has to bring it up by more than 30°, and by more still if it was pitched
toward the eyes before. If that takes two seconds or longer, no second of it may be turn enough.

A slow turn is often announced only 20 to 60 ms ahead of its raise, so the panel gets less of a start.

### A lowering

A lit screen has three views: 35° about a level dial, the 45° of a raise about the eyes above, and
25° about a dial pitched by 45° the other way. They are left at 50°, 55° and 40°. 200 ms outside
all of these wider angles give `health/lower`, if the dial was in one of the views before.

A raise says that it was. So the arm can go down as soon as the screen is lit, or before that.
As the view of a raise is one of the three, no raise ends in a pose that would darken the screen
again. If something else lit the screen, a view has to last for 60 ms first: a watch
that is lit by a key on an arm that hangs stays so.

Out-of-range acceleration interrupts confirmation. Only sampled time counts across an intentional pause. A reversal within the batch
suppresses the lower event. A later reversal or stream reset retracts an outstanding lower
request. The [display policy](power-management.md#wrist-gestures-and-inactivity) checks for
intervening activity and foreground protection.

### A hand put back

A hand on a keyboard or a desk holds the dial level, and there it can be read. So the views never
end a look that began at the keys. What ends it is that the arm takes back what the raise was. After
a raise lit the screen, `health/lower` comes with `put_back` when both of this hold for 300 ms:

- **The look is over.** The dial is 25° or more away from the highest pose since the raise, the one
  with the 12 o'clock side up the farthest.
- **The arm is down.** The dial is within 25° of the pose the raise turned away from. Or it is level,
  with the 12 o'clock side up by less than 8°, after that was up by 33°.

| Number | Why |
| --- | --- |
| 25° from the highest pose | More than an arm sinks while somebody reads |
| 25° from the first pose | A hand does not come back to exactly where it was |
| 33° and 8° | Who lifts the hand from the lap and lays it on the desk does not come back at all. A desk makes the dial level. 33° is 25° higher, and a flat glance does not get there |
| 300 ms | A look that ends takes longer. Half a second after the hand lies still the screen is dark |

None of that says that nobody looks: people work a watch that lies on a desk, and read it there.
So this ends a look only at a watch that nobody has used since it was lit. After a touch or a turn of
the crown only an arm that is away from all views, or the time-out, ends it. The dark screen does not
light again as long as the hand stays there, for a dial that was in view on a lit one counts as seen.

It is told once each time the dial is put back, and taken back like any other lowering if the dial comes up
again before the screen is dark.

### Cost

The rule runs for as long as the watch is worn, so it compares cosines in integers. It has one
square root and three divisions for each direction, and no angle is ever computed. On a
Cortex-M33 a sample takes about 610 instructions, 2000 at most. `struct wrist` has 236 bytes.
