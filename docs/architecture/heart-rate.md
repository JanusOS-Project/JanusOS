# Heart rate

The watch measures the heart rate at the wrist while its page is open, and now and then while the
watch is worn. The page shows the rate now, the day, and the resting rate. A paired phone keeps the
history.

| Part | Where | Does |
| --- | --- | --- |
| The sensor's driver | `drivers/sensor/` | Turns the light on and off, sets its strength, gives raw samples |
| The backend | `services/health/zephyr/heart.c` | A second of light with the [movement of the same second](#light-and-movement) |
| The pulse | `services/health/pulse.c` | From samples of light and of motion to beats a minute, and how sure that is |
| The heart service | `services/health/heart.c` | Decides when to measure, publishes, keeps the history |
| The page | `wm/heart/`, `assets/system/heart/` | A [system surface](system-surfaces.md), a destination of the launcher |
| The switch | `settings/heart`, Settings > Health > Heart Rate | Whether it is measured in daily wear |
| The phone | [`activity` and `settings`](companion-protocol.md#activity-0x0003) | The history, the last reading and the same switch |

A watch without a sensor has none of it: no destination, no switch, no value for the phone.

## The sensor

One chip on the accelerometer's bus, at address 0x39, which its maker calls BD1688. There is no data sheet for
it. What is here was seen on an HK10 ULTRA3: its registers are like those of the ams TSL2572, with other times
and steps.

| Register | What it does |
| --- | --- |
| 0x80 | Bit 0 on, bit 1 converts, bit 3 always set. Converts on and on, each result over the last. Cleared and set again, bit 0 begins a new conversion |
| 0x81 | 256 minus the cycles in which light is counted, of 0.5 ms each. The counts go with it: 0xc7 gives twice 0xe3's |
| 0x82 | Gain in bits 2 and 3: 1, 4, 32, 128 |
| 0x83 | The light's current in bits 0 to 3, 0 for off. 0x07 gives half of 0x0f's counts. Never more than 0x0f |
| 0x85 | 256 minus the cycles of waiting before them, which the counts do not go with: 0xf0 and 0xfe gave the same. All eight bits read back as written, which tells that the chip is there |
| 0x92 | Bit 0: a result is ready. Cleared by a new beginning, not by a read |
| 0x94, 0x95 | The result, 16 bits, little endian, read together |

From a beginning to its result there are 2 ms and the cycles of both: 38.3 ms with 0xc7 and 0xf0, which its maker
uses, and 31.3 ms with 0xc7 and 0xfe, which the driver does. A reading every 40 ms, begun at that moment and read at the
next, needs [the difference for its transfers](drivers.md#a-reading-every-40-ms).

A pin of the processor lights a second lamp, to tell skin from anything else or nothing. It is lit for one
conversion at a time and never left on, whatever fails: the driver sees to it, not who uses it.

The driver is one of Zephyr's sensors. It has neither a FIFO nor an interrupt to offer, so the driver reads it on
a clock of its own, **25 times a second**, and hands over a second at a time: 25 readings of the light, and
whether there is skin. In every second it gives up two of the readings, one without light and one with the second
lamp. They are marked as missing (`PULSE_MISSING`) and are never filled with a copy. It is off but for the
time somebody asked for, its light too.

In those two the chip's own light is off and cools, and it comes back stronger: by 0.06 % in the next reading,
0.023 % in the one after it, and less and less. On a table and on an arm the share was the same. That is little,
but the pulse of an arm moved the light by 0.16 %, and twice a second is a pulse of 120 beats a minute, which was
given in place of the true one. The driver takes it out of each reading.

| Channel | Value |
| --- | --- |
| `SENSOR_CHAN_GREEN` | Counts of a reading, the next of the second with each call, `PULSE_MISSING` for none |
| `SENSOR_CHAN_AMBIENT_LIGHT` | Counts without light |
| `SENSOR_CHAN_PROX` | 1 if that second was on skin, by the three readings. The limits are the driver's: they are of its lamps and its glass. As the second before if one of them is missing |
| `JANUS_SENSOR_CHAN_SECOND_LAMP` | Counts with the second lamp alone |
| `JANUS_SENSOR_CHAN_UPTIME` | When the light of the second's first reading was counted, which the [movement](#the-pulse) is matched by |

`SENSOR_ATTR_SAMPLING_FREQUENCY` of 25 begins and 0 ends, and the trigger is `SENSOR_TRIG_FIFO_WATERMARK`, once a
second, as with the accelerometer.

On the simulator [`janus,sim-pulse`](../../drivers/sensor/sim_pulse.c) has the same channels and the same trigger.
What its light sees is a pulse made by rule ([`sim_pulse.h`](../../drivers/include/janus/drivers/sim_pulse.h)): its rate and
strength, breathing, how much the arm moves, noise, whether there is skin, or an error. Tests set it, and
in a script `x heart rate 90 movement 300` does. In an image with
[replayed movement](motion-recording.md#light) it plays a recording of the light along with it.

## Light and movement

[`heart_hw.h`](../../services/health/heart_hw.h) is all that the heart service sees of the hardware: it starts and
stops, and gets a second of both at a time, or the error that ended it. The seconds come on a thread of
their own, `heart`, below the GUI.

The accelerometer has a clock of its own and gives its samples in batches, so the two have to be brought
together. [`align.c`](../../services/health/align.c) gives each of the second's 50 moments the sample that was taken
nearest to it, by its time stamp. Nothing is calculated from two samples. Of two clocks that run apart a sample is there
twice now and then, or left out, and the error stays below 30 ms for as long as it goes on.

- While the light is on the [collector](services.md#motion-sampling) is asked for batches of 80 ms and does not wait for a
  movement (`motion_hw_stay()`). So a second is there within 100 ms of its end.
- A second whose movement is missing waits 2 s for it. Then it has the last pose in place of each sample that
  did not come. Those after it do not wait until there is a sample again.
- A sensor that says nothing for 5 s, as one that was suspended with the system, has failed (`-ETIMEDOUT`).

`heart_hw_present()` is asked once as the system starts. It also puts out a light that was left on by a crash. Before
a restart `svc_stopping()` turns it off.

## The pulse

[`pulse.h`](../../services/health/pulse.h) is its whole interface. It is pure: no clock, no topic, no sensor, no
allocation and no floating point, and the same seconds give the same answer on the host and on the watch. It gets a
second at a time, the light and the movement of the same second, and answers with the rate and how sure it is.

It is judged on the host, against recordings in which an electrocardiogram was taken along. Those that
anyone can get are used for that and do not go into this repository. What it has to reach:

| Wearer | Mean error, where it is at least 50 sure | Seconds in which it is |
| --- | --- | --- |
| Sitting or sleeping | 2 beats a minute | 90 % |
| Walking | 5 beats a minute | 60 % |
| Everything of a day | 5 beats a minute | 60 % |

The first sure value comes within 10 s on an arm at rest. Running is not promised: then there is no value more often,
and none that is the rhythm of the steps.

It looks at a spectrum of the last eight seconds, leaves out what the movement has too, and keeps for every rate from
35 to 210 how likely it is the heart's, which spreads and gains with each second. What it gives is the likeliest rate
and how likely that is. A rate of which nothing is seen for four seconds is no longer given.

What it reaches with people whose recordings were not used for making it
([how it is judged](../development/pulse.md)):

| Wearer | Mean error, where it is at least 50 sure | Seconds in which it is |
| --- | --- | --- |
| Sitting or sleeping | 1.5 to 1.9 beats a minute | 87 to 90 % |
| Walking | 2.9 in a day's life, 2.0 and 5.4 in a laboratory | 66 %, 29 and 51 % |
| Everything of a day | 2.7 beats a minute | 57 % |

The mean error is what it has to be but for one set of walks, in which the steps of one of twelve people were taken for
the heart. For a single person it can be more: of six who walked in a day's life four were 4 to 8 beats off. How often
there is a rate falls short: by up to 3 points at rest and over a day, and on a walk wherever the heart beats near the
rhythm of the steps. The first sure value comes within 10 s in 84 % of the starts at rest and within 30 s in 96 %.

The pulse in this watch's light is much [weaker](../development/pulse.md#a-weak-pulse), and how weak goes by how the
watch sits on the arm. With one like that there is a rate in 60 to 86 % of the seconds at rest, and it takes an arm that
is held still most of the time. What a hand does for a second now and then is left out.

## The recording

What the wrist of a real wearer gives is recorded on a watch to judge the pulse by: `CONFIG_JANUS_PULSE_RECORD`, a
development option of [`main/pulse_record.conf`](../../main/pulse_record.conf) that only an
[image in RAM](../development/ram-image.md) can have. The build stops without `-DJANUS_RAM_IMAGE=ON`, and a release
with it is refused. Nor does it go with [`shell.conf`](../../shell/shell.conf), whose command line would be there in
place of the recorder's: the build stops too. It keeps up to twenty minutes of light and movement in RAM, writes
nothing to the flash and nothing to the log, and gives them to a connected computer. They are the wearer's: they
never go into a repository.

The watch shows nothing of it. A recording goes on in the dark, on the charger and out of the computer's reach, until
its minutes are over, the sensor fails or somebody stops it. It has the seconds that the heart service gets, by the
same [backend](#light-and-movement), which serves one at a time: nobody else measures meanwhile.

```sh
west build -b hk10promax/sf32lb525uc6/ultra3 -d build/ram-image main -- \
    "-DEXTRA_CONF_FILE=$PWD/main/companion.conf;$PWD/main/pulse_record.conf" -DJANUS_RAM_IMAGE=ON
```

Its version ends in `+pulse`. Make a package of it and [load it](../development/ram-image.md#build-and-load), with the
page in a Chrome with DevTools as for a [replay](../development/testing.md#replayed-movement), and leave the page
connected. Then

```sh
node tools/webota/pulse-record.mjs record wear.csv --minutes 5
```

begins, waits and writes the file. `start`, `status`, `stop` and `fetch wear.csv` do the same one by one, and `fetch`
gets what there is so far of one that still runs. A lost link is waited for. The next start forgets the
recording before it, and so does a restart of the watch.

### Its command

| Line | Effect |
| --- | --- |
| `pulse` | One line: `state` (`empty`, `recording`, `done`, `failed`), `format`, `seconds` of the `of` asked for, readings `missing` besides the two of each second, samples `held` for want of one, and the `error` it failed with. With a second there also how long `ago` the first one began, in ms, and of the last one `skin`, the mean of its `light`, `dark` and `lamp` |
| `pulse start [MINUTES]` | Forget what there is, and record 1 to 20 minutes, 20 if not said. `-EBUSY` while one runs or somebody else measures, `-ENODEV` without a sensor |
| `pulse stop` | End it. What there is stays |
| `pulse rows N` | The seconds from number `N` on, as many as an answer has room for, each `N:BASE64` on a line of its own. Empty behind the last one |

A packed second ([`pulse_row.h`](../../services/health/pulse_row.h)) has its uptime, the skin and the two special
readings in 9 bytes. The 25 readings and 150 numbers of movement follow as differences, in half bytes as few as each
needs. Walking in the simulator takes 221 bytes of an answer, and twenty minutes are 265 kB in 134 answers.
The most a second can take is 534 bytes before base64.

### Its file

Text, with `#` in front of what is about it: `# janus pulse 1` in the first line, then `began`, the computer's time at the
first second, and `error`, 0 or what the sensor failed with. After the names come fifty lines for each second, 20 ms apart:

| Column | Content |
| --- | --- |
| `ms` | Since the first second, by the watch's clock |
| `x`, `y`, `z` | The movement in mg |
| `light` | Counts, in every other line, as the light has half the rate. Empty where a reading is missing |
| `dark`, `lamp` | In a second's first line: counts without light and with the second lamp. Empty where missing |
| `skin` | In a second's first line: 1 on skin, else 0 |
| `held` | In a second's first line: how many of its samples are the one before again, for want of a new one |

A second that is not there has no lines. `pulse-record.mjs show wear.csv` says how long a recording is and what it
lacks, and

```sh
node tools/webota/pulse-record.mjs convert wear.csv wear.txt --script
```

makes the lines that load it into the [simulated sensor and the accelerometer's place](motion-recording.md#light), for
a QEMU script. `x replay start` behind them plays both on one time line. Without `--script` they are as a watch takes them.

## When it measures

There are two reasons, and the light is on for no other.

- **The page is in front and the screen is lit.** The page asks with `health/hr_live`. It gets a value
  each second as long as there is one. The light goes off as the page goes, and as the screen gets
  dark, whoever forgets to say so.
- **Daily wear**, with `settings/heart.on`, which is on until somebody turns it off: once every ten minutes
  (`CONFIG_JANUS_HEALTH_HEART_PERIOD_MIN`), until the rate is sure, and at most 30 s.

In daily wear a measurement is not begun

| While | Because |
| --- | --- |
| the watch is on a charger | it is not on an arm |
| it lies as it lay when it was last found off the arm | nobody has put it on since. No light flashes on a table at night. Where nothing tells how it lies, that holds until the screen is lit or the charger comes or goes: then somebody had it in hand |
| [power saving](power-management.md) is on | that is what it is for |
| the clock was never set | the reading would belong to no time |
| the arm moves | the next minute is tried, up to five of them. Then it is measured all the same: whoever works all day has a heart rate too |

It never lights the screen, never vibrates, and never holds up what the user does. It begins with a
`time/clock`, which wakes the watch anyway, and has no timer of its own between two of them.

The table is of daily wear alone. A page measures on the charger too, in power saving and with a clock that was
never set: somebody asks. And where the two meet, or something else goes on:

| What happens | What follows |
| --- | --- |
| Both reasons hold | One measurement, and the light stays on until neither does. A sure reading is the daily one's end, whoever asked for it |
| The page closes while a daily one runs | That goes on, until half a minute from its own start |
| A daily one is due while the page measures | None begins. The next is due a period after the page's last sure reading |
| No skin for three seconds | The watch is off the arm. A daily one ends; the page's goes on and says so |
| The charger, power saving or the switch comes in the middle | A daily one ends at once |
| The sensor does not begin, or ends by itself | The page says so. It is tried again with the next minute, as the page opens again and as the screen lights up. A daily one is not missed by anybody: the next is a period later |
| A [recording](#the-recording) has the sensor | A daily one is left out without a word; the page says that it cannot be measured |
| The clock is set | Nothing. All of this is counted by the uptime, and a `time/clock` is only the occasion to look |
| A restart, or the power goes | The light goes out before anything is stored, and nothing lights it again. After the start the first daily one is due a period later, so that a watch that restarts again and again does not shine all the time |

"Moves" is a sample more than 50 mg off the mean of its batch, or a batch more than 100 mg off the one before, in
the last five seconds. "Lies as it lay" is a pose within 20 mg per axis, as for the
[reminder to get up](alerts.md#the-reminder-to-get-up): no arm comes back to it so exactly. A model whose
accelerometer JanusOS does not read knows neither. It never puts a measurement off for an arm that moves, and has no
reading at rest, as it counts no steps. Found off the arm, it waits for a screen that is lit, by whatever, as
`system/screen` does not say, or for the charger. So a message that lights the screen at night costs three seconds of
light on the table, and a watch that is put on and never looked at is not measured until it is.

The rules are in `services/health/measure.c`, without a clock, a sensor or a topic. `services/health/heart.c`
tells them what goes on and turns the sensor on and off, on a work queue of its own that does nothing else: both
talk to the chip, and off also waits for the sensor's thread, for which the system work queue has no time. The
pulse is worked out on the sensor's thread, below the GUI.

## What a reading is

- `health/hr` has the last one: beats a minute, how sure (0 to 100), and when. Below 50 nothing is
  published. **A value is never made up**: not a zero, not the last one with a new time.
- `health/hr_measure` has what goes on now:

| State | Means | The page |
| --- | --- | --- |
| `IDLE` | The light is off | The last reading with its age |
| `SEARCHING` | The light is on, nothing sure yet | "Measuring", the last reading stays with its age |
| `LIVE` | Readings come | The rate, the heart beats at that pace |
| `NOT_WORN` | There is no skin under it | Says to put it on |
| `FAILED` | The sensor does not answer | Says that it cannot be measured |

  It has a value if and only if the watch has the sensor, from before the first page is built. That is
  how the page, the settings and the phone know.
- `health/hr_day` has today's lowest and highest and the resting rates of the week, and says which day
  today is: whoever gives a rate to a day needs no clock for it, which could be a day on already.

- The pulse module is given light and motion at the same moments, and nothing else. It is pure, counts
  in integers, and knows no clock, no topic and no sensor. Motion is what it is most often wrong by:
  steps make a rhythm of their own in the light. A rhythm that motion has too is believed only if the
  pulse was there before the motion and goes over into it.

## The history

Readings go into quarters of an hour, as the [steps](services.md#activity-history) do and by the same
rules for a clock that is set, a journey and a restart: the lowest, the highest, how many and their
mean, and how many and the mean of those at rest. It is the same code. `health/hr_history` gives them from a
moment on, a phone pages through them as through the steps, and the watch keeps them for
`CONFIG_JANUS_HEALTH_HISTORY_DAYS`. Readings of the open page count with one a minute, so that a minute of
looking does not weigh more than a day.

A quarter keeps sums and no means: each reading added to a rounded mean would move it by another fraction. It
holds 31 readings, which is twice what there is in one. Two quarters that a clock set back makes one are added up
exactly.

**At rest** is a reading without a step in the five minutes before it, on an arm that is still. In the first five
minutes after a start nobody knows that, nor on a watch that does not count steps, and none is.

**The resting rate** of a day is the mean of the lowest fifth of its quarters at rest in which the wearer
was awake, from ten such quarters on. Awake is a quarter with steps within the two hours before it.
Without enough of them the day has none, and nothing is shown.

`health/hr_day` is worked out from the same quarters: with each reading, at midnight, when the clock is set, and
once the stored history is there after a start. While nobody has set the clock it has today's readings by the
clock there is, and the history answers with `DC_ENODATA`.

The history is stored in `/user/health/` with the steps, at the same times, and in the
[same blocks](services.md#what-is-stored). Heart rates alone do not write the flash, except before a restart: those
of a night go with the first steps of the morning. A crash before that loses them. It goes to a paired phone and
nowhere else. No reading is ever written to a log.

`health/hr` has no value after a restart until there is a reading. What is stored are quarters, and a mean of one is
nothing that was ever measured.

It takes 1152 bytes of RAM a day, 9 KB with the usual eight days, and only on a watch that has the sensor.

## The page

`wm/heart/` is a [system surface](system-surfaces.md), the last of the launcher's. Without the sensor there is
none: `only_with` names `health/hr_measure`
([only on some watches](system-surfaces.md#only-on-some-watches)).

Three parts below each other, in the measures of [Steps](steps.md) and moved like those:

| Part | Content | From |
| --- | --- | --- |
| Now | The heart, which beats at the rate; the rate, large, and "BPM". Below it how old it is and what the sensor does | `health/hr`, `health/hr_measure` |
| Today by Hour | For each hour a bar from its lowest to its highest reading; above it the day's range | `health/hr_history`, `health/hr_day` |
| Resting Rate | Today's, large, and a dot for each of the last seven days, today's in the bright red | `health/hr_day` |

What is under the heart goes by what the sensor does. No old reading looks like one of now:

| State | The heart and the rate | Below it |
| --- | --- | --- |
| `LIVE` | Red, beating; white | "Current" |
| `SEARCHING` | Dark and still; the last rate in grey | How old that is, "Measuring…" |
| `NOT_WORN` | The same | How old that is, "Put your watch on" |
| `FAILED` | The same | How old that is, "Couldn’t measure" |
| `IDLE` | The same | How old that is |

- Before the first reading there is ever, "--" stands for the rate, without an age, and while it measures the page
  says to keep the arm still. `LIVE` without a reading yet counts as `SEARCHING`.
- The age is "Just now" for a minute, then minutes, hours and days. Of a reading from before the clock was set, or
  after which it was set back, nobody knows: "Earlier".
- The [heart](ui-format.md#registered-widgets) goes on from where it is in its beat when the rate changes. None is left out
  and none comes twice. At 60 beats a minute it takes 33 frames a beat of 18,700 px each, 9 % of the screen, and
  470,000 instructions a frame on QEMU. Away from the screen and in the dark it takes none.
- A chart goes from the ten below its lowest reading up, with a line in the middle and one at the top, each with its
  number. An hour with a single reading has a dot. An hour or a day without one is left open.
- Without a history, without a reading today and without a resting rate this week the page says so, each in its part.

### When it asks to measure

It sends `health/hr_live` 1 as it comes to the front and 0 as it leaves. The service ends it by itself in the dark,
and [nobody tells a surface of the dark](system-surfaces.md#app-manager), as it stays in front. So the page follows
`system/screen` from `enter` to `leave`, and with each light it sends 1 again.

The screen stays lit until the first reading of a visit, at most 45 s, and then for its usual time
(`wm_display_watch()`). A screen that got dark before there was one gives it another 45 s with the next light. A sensor
that fails is not waited for. An arm that goes down ends it as ever.

### What the topics hold

The page binds the last rate to `health/hr`. The [controller](../../wm/heart/heart.c) publishes the rest:

| Topic | Content |
| --- | --- |
| `heart/now` | The state, the pace of the heart (0 unless the rate is one of now), whether there is a rate, which kind of age it has, and whether to say what helps |
| `heart/hours` | 24 beginnings and 24 ends of bars, the numbers at the three lines and what a full bar stands for, the day's lowest and highest |
| `heart/week` | Seven values up to yesterday and seven with today's alone, the same numbers, today's resting rate, and seven weekdays |

The values of a [series](datacenter.md#series) count from the chart's foot. Both charts have a `state`: 0 without a
history, 1 without a reading in it, 2 with some; the week 3 if today has one too.

The history is read before a launch builds the page, as it comes to the front, with a new quarter of an hour or
another offset from UTC, and when `health/hr_day` has another day or range. While readings come it is read once a
minute, never with each of them. Hours are local ones by the offset in each bucket, as in
[Steps](steps.md#what-the-topics-hold), whose way through a history it shares
([wm/history/](../../wm/history/)).

It is a medical instrument no more than any watch. The page does not judge a rate, and there is no alarm for
a high or a low one: a wrong alarm is worse than none until there are readings of many people to judge it
by.

## The phone

`Today.heart` is the last reading. `activity.ReadHeartHistory` gives the quarters, by the rules of
`ReadHistory`. `settings.heart.on` is the switch. All three are absent on a watch without a sensor, and the app
then shows nothing of heart rate: `ReadHeartHistory` is answered with `NOT_FOUND`. One with a sensor but
an older app behaves as before.
