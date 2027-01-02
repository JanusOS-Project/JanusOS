# Heart rate

The watch measures the heart rate at the wrist while its page is open, and now and then while the
watch is worn. The page shows the rate now, the day, and the resting rate. A paired phone keeps the
history.

| Part | Where | Does |
| --- | --- | --- |
| The sensor's driver | `drivers/sensor/` | Turns the light on and off, sets its strength, gives raw samples |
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
| 0x85 | 256 minus the cycles of waiting before them. All eight bits read back as written, which tells that the chip is there |
| 0x92 | Bit 0: a result is ready. Cleared by a new beginning, not by a read |
| 0x94, 0x95 | The result, 16 bits, little endian, read together |

From a beginning to its result there are 2 ms and the cycles of both, 38.3 ms with 0xc7 and 0xf0, which its maker
uses. So a reading every 40 ms fits, begun by the driver at that moment and read at the next.

A pin of the processor lights a second lamp, to tell skin from anything else or nothing. It is lit for one
conversion at a time and never left on, whatever fails: the driver sees to it, not who uses it.

The driver is one of Zephyr's sensors. It has neither a FIFO nor an interrupt to offer, so the driver reads it on
a clock of its own, **25 times a second**, and hands over a second at a time: 25 readings of the light, and
whether there is skin. In every second it gives up two of the readings, one without light and one with the second
lamp. They are marked as missing (`PULSE_MISSING`) and are never filled with a copy. It is off but for the
time somebody asked for, its light too.

| Channel | Value |
| --- | --- |
| `SENSOR_CHAN_GREEN` | Counts of a reading, the next of the second with each call, `PULSE_MISSING` for none |
| `SENSOR_CHAN_AMBIENT_LIGHT` | Counts without light |
| `SENSOR_CHAN_PROX` | 1 if that second was on skin, by the three readings. The limits are the driver's: they are of its lamps and its glass |

`SENSOR_ATTR_SAMPLING_FREQUENCY` of 25 begins and 0 ends, and the trigger is `SENSOR_TRIG_FIFO_WATERMARK`, once a
second, as with the accelerometer.

On the simulator a device with the same channels plays a pulse made by rule: its rate, its strength, how much the arm
moves, whether there is skin, or a recording put into it.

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
| Sitting or sleeping | 1.4 to 2.0 beats a minute | 84 to 90 % |
| Walking | 3.3 in a day's life, 2.1 and 5.1 in a laboratory | 70 %, 31 and 50 % |
| Everything of a day | 2.8 beats a minute | 57 % |

The mean error is what it has to be but for one set of walks, in which the steps of one of twelve people were taken for
the heart. For a single person it can be more: of six who walked in a day's life four were 5 to 9 beats off. How often
there is a rate falls short: by up to 6 points at rest, by 3.5 over a day, and on a walk wherever the heart beats near
the rhythm of the steps. The first sure value comes within 10 s in 82 % of the starts at rest and within 30 s in 96 %.
Recordings of a watch have to tell what its own light gives.

## The recording

What the wrist of a real wearer gives is recorded on a watch to judge the pulse by: `CONFIG_JANUS_PULSE_RECORD`, a
development option that only an image in RAM can have. It keeps the last twenty minutes of light and movement in RAM,
writes nothing to the flash, and gives them to the [command line](../development/ram-image.md) of a connected
computer. They are the wearer's: they never go into a repository.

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
| it lies as it lay when it was last found off the arm | nobody has put it on since. No light flashes on a table at night |
| [power saving](power-management.md) is on | that is what it is for |
| the clock was never set | the reading would belong to no time |
| the arm moves | the next minute is tried, up to five of them. Then it is measured all the same: whoever works all day has a heart rate too |

It never lights the screen, never vibrates, and never holds up what the user does. It begins with a
`time/clock`, which wakes the watch anyway, and has no timer of its own between two of them.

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

- The pulse module is given light and motion at the same moments, and nothing else. It is pure, counts
  in integers, and knows no clock, no topic and no sensor. Motion is what it is most often wrong by:
  steps make a rhythm of their own in the light. A rhythm that motion has too is believed only if the
  pulse was there before the motion and goes over into it.

## The history

Readings go into quarters of an hour, as the [steps](services.md#activity-history) do and by the same
rules for a clock that is set, a journey and a restart: the lowest, the highest, how many and their
mean, and the same of those at rest. `health/hr_history` gives them from a moment on, a phone pages through
them as through the steps, and the watch keeps them for `CONFIG_JANUS_HEALTH_HISTORY_DAYS`. Readings of
the open page count with one a minute, so that a minute of looking does not weigh more than a day.

**At rest** is a reading without a step in the five minutes before it, on an arm that is still.

**The resting rate** of a day is the mean of the lowest fifth of its quarters at rest in which the wearer
was awake, from ten such quarters on. Awake is a quarter with steps within the two hours before it.
Without enough of them the day has none, and nothing is shown.

The history is stored in `/user/health/` with the steps, at the same times. It goes to a paired phone and
nowhere else. No reading is ever written to a log.

## The page

Three parts below each other, as in [Steps](steps.md):

| Part | Content |
| --- | --- |
| Now | The heart, which beats at the rate; the rate, large, and "BPM". Below it the state or how long ago |
| Today | For each hour a bar from its lowest to its highest reading; above it the day's range |
| Resting rate | Today's, large, and a point for each of the last seven days |

- It measures as it opens. The screen stays lit until the first reading, at most 45 s, and then for its usual
  time.
- It is a medical instrument no more than any watch. The page does not judge a rate, and there is no alarm for
  a high or a low one: a wrong alarm is worse than none until there are readings of many people to judge it
  by.

## The phone

`Today.heart` is the last reading. `activity.ReadHeartHistory` gives the quarters, by the rules of
`ReadHistory`. `settings.heart.on` is the switch. All three are absent on a watch without a sensor, and the app
then shows nothing of heart rate. One with a sensor but an older app behaves as before.
