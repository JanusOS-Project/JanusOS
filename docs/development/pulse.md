# Judging the pulse

[`services/health/pulse.c`](../../services/health/pulse.c) finds the heart rate in the light from the skin and
the movement of the arm ([Heart rate](../architecture/heart-rate.md#the-pulse)). Whether it keeps its rules is
tested with light made by rule. How good it is, only recordings of people with an electrocardiogram can tell. This
is how both are done, and what came of it.

## How it works

Each second, over the last eight of them:

1. **The change from reading to reading**, as a part of the light itself. So neither the lamp's strength nor the
   skin's colour matters, and slow drift is small. If the lamp's strength steps between two seconds, what is from
   before is brought to the new one. Missing readings are put between their neighbours. Each change is averaged with
   the one before it: what a sensor makes up by itself changes as fast as it is read, and a pulse does not.
2. **A spectrum** of that and of the movement along three axes: two transforms of 512 points. Each line of the light
   becomes its share of all the change.
3. **What the movement has too is left out**, line by line: its rhythms, its shocks, which are weak in the long run,
   and on a walk all multiples of the arm's swing, which is half as fast as the steps. The accelerometer shows little
   of the swing, and the light much.
4. **Each rate from 35 to 210 is rated** by its line and that of twice the rate, its harmonic, which a pulse has. If
   there is as much at half the rate, the rate is itself a harmonic. So the double and the half are told apart.
5. **How likely each rate is** is kept from second to second. It spreads by as much as a heart changes in a second,
   and each rate gains by what it explains. What movement hides does not gain, and does not lose at once either: it
   gets less sure while it spreads.
6. **The likeliest rate is the answer**, and how likely the five beats to each side of it are is how sure it is. A
   table that was counted on recordings turns that into how often it was right.

A rate of which nothing is seen for four seconds is no longer given, and one that was not clearly seen for twenty is
forgotten. Without light there is none at once.

## Recordings

Three sets that anyone can get without an account. Neither they nor anything made of them goes into this repository.
Unpack each into an empty directory, and run nothing that is in it.

| Set | What it is | Licence |
| --- | --- | --- |
| [PPG-DaLiA](https://archive.ics.uci.edu/dataset/495/ppg+dalia) by Reiss, Indlekofer and Schmidt | 15 people, 2.5 hours each of a day's life, an Empatica E4 | CC BY 4.0 |
| [GalaxyPPG](https://zenodo.org/records/14635823) by Park and others | 23 people, about an hour each in a laboratory, a Galaxy Watch 5 on one wrist (`galaxy`) and an E4 on the other (`band`) | CC BY 4.0 |
| [Wrist PPG During Exercise](https://physionet.org/content/wrist/1.0.0/) by Jarchi and Casson | 8 people on a treadmill and a bicycle | ODC-By 1.0 |

The set of the IEEE Signal Processing Cup 2015 is not used: its authors gave it out for the cup and for academic
research.

`recordings.py` needs NumPy and makes a small file of each recording: light, movement in mg at 50 Hz, what was done,
and for each second the mean heart rate of the eight that end with it. In GalaxyPPG that is counted anew from the
electrocardiogram, as the list of beats in the set runs away from it by up to two minutes for some people.

```sh
python3 -I tools/pulse/recordings.py dalia ppg+dalia.zip recordings
python3 -I tools/pulse/recordings.py galaxy GalaxyPPG.zip recordings
python3 -I tools/pulse/recordings.py wrist physionet.org/files/wrist/1.0.0 recordings
```

`judge.py` builds the watch's own `pulse.c` for the computer and gives it each recording as the watch's sensor would:
25 readings a second, each the mean of 28.5 ms, as counts with the sensor's noise, the 7th and the 19th of each second
missing. The level is set to 12000 counts and a usual pulse to 1 % of them (`--level`, `--depth`, `--noise`,
`--missing`).

```sh
python3 -I tools/pulse/judge.py recordings --all --persons
python3 -I tools/pulse/judge.py recordings --starts
python3 -I tools/pulse/judge.py recordings --no-pulse
python3 -I tools/pulse/judge.py recordings --module tools/pulse/autocorrelation.c
python3 -I tools/pulse/judge.py recordings --people tune --set CHANCE=30U
```

**People with an odd number are for choosing the numbers in `pulse.c`, people with an even one only for the report.**
Without `--people` only the latter are judged. Whoever changes a number looks at `--people tune`, and at the others
once, when all is done. The more often they are looked at, the less they say.

## Results

All of this is of people with an even number. They were looked at three times: when the numbers were fixed, after a
made-up walk with little movement had shown a fault, whose cure changed one number (`QUIET`), and after a watch had
shown how [weak a pulse](#a-weak-pulse) its light gives. "Sure" is the part of the seconds with a confidence of at least 50, the others are about those: the mean error in beats a minute,
the error that 95 % stay below, and how many are within 5 beats.

| Set | Doing | Seconds | Sure | Error | 95 % | Within 5 |
| --- | --- | --- | --- | --- | --- | --- |
| dalia | sitting | 4096 | 86.0 % | 1.46 | 4.9 | 95.1 % |
| dalia | walking | 3618 | 66.1 % | 3.13 | 11.3 | 79.8 % |
| dalia | cycling | 3266 | 66.7 % | 4.20 | 24.0 | 89.7 % |
| dalia | everything | 56772 | 53.3 % | 2.74 | 9.1 | 85.9 % |
| galaxy | at rest | 19292 | 83.1 % | 1.70 | 5.9 | 93.4 % |
| galaxy | walking | 1400 | 49.0 % | 4.17 | 8.4 | 89.7 % |
| galaxy | running | 2298 | 37.9 % | 1.52 | 5.5 | 93.6 % |
| galaxy | everything | 43761 | 71.1 % | 1.71 | 5.6 | 93.9 % |
| band | at rest | 19292 | 89.0 % | 1.93 | 6.7 | 91.8 % |
| band | walking | 1400 | 26.9 % | 1.87 | 6.6 | 91.8 % |
| band | running | 2298 | 21.1 % | 1.45 | 5.5 | 94.4 % |
| band | everything | 43761 | 79.2 % | 1.89 | 6.6 | 92.0 % |
| wrist | walking, running | 1745 | 0 % | | | |
| wrist | cycling | 979 | 46.0 % | 2.44 | 5.4 | 93.6 % |

- **The error is where it has to be, how often there is a rate is not.** At rest it is sure in 83 to 89 % of the
  seconds and not in 90 %, over a day in 53 % and not in 60 %. On a walk it goes by the person: whose heart beats
  near the rhythm of the steps or of half of them gets none. In the wrist set the steps drown the pulse, and there is
  none. Movement may hide less (`WEAK`, `QUIET`), and there is a rate more often: then it is the steps' now and then.
- **In one of twelve walks of GalaxyPPG it gave the steps for the heart**, for 29 s. That is the error of 4.17 there;
  without that person it is 2.0. Over all seconds in which it is sure, the rate given is wrong and a rhythm of the
  steps in 0.2 to 0.9 %.
- **People differ more than these means show** (`--persons`). At rest the error is 0.7 to 4.1 from person to person.
  Of the six who walked in dalia two were 1.1 and 1.7 off, and four 5.3 to 8.0, with 39 to 57 % of their seconds
  within 5 beats though it said 58 to 68 sure. On GalaxyPPG's walks five of twelve had no rate at all on one wrist,
  and five on the other.
- **First rate:** of 605 starts at rest 82 % were sure within 10 s and 95 % within 30 s, half of them after 4 s. The
  first one is 2.7 beats off in the mean.
- **Confidence** promises no more than it keeps, over all people of a set: of the seconds with 50 to 59 sure 68 to
  79 % are within 5 beats, with 60 to 69 75 to 90 %, with 70 to 79 76 to 97 %, with 80 to 89 86 to 94 %, and from 90
  on 97 to 99 %.
- **Light without a pulse** is not given a rate: noise, mains at 50, 100 and 120 Hz, a lamp that steps, a full sensor,
  breathing, and the movement of these people alone put into the light, two hours of each. The one exception is noise
  that is stronger the slower it is (1/f): that gets one in 0.15 % of the seconds, for 3 s at most.
- **More light is better**, up to a point. Over a day of dalia it is sure in 48 % of the seconds at 1500 counts, in
  51 % at 3000, in 53 % at 12000 and in 54 % at 40000, and at rest in 78, 84, 86 and 86 %. The error stays. Where the
  missing readings are makes no difference.

### A weak pulse

An arm in an HK10 ULTRA3 gave 5400 to 7100 counts, of which the pulse moved 0.10 to 0.16 %, a sixth or less of what is
taken for usual above. The sensor's own noise was 0.009 % from reading to reading. So these recordings were judged with
`--level 6500 --depth 0.15 --noise 0.75` too, and the averaging of two changes, the third power in `believe()` in place
of the fourth, and `CHANCE` were chosen for that. It costs 1 to 4 points of the seconds in which the arm moves and the
pulse is strong.

| Set | Doing | Sure | Error | Within 5 | Before: sure, error |
| --- | --- | --- | --- | --- | --- |
| dalia | sitting | 59.3 % | 1.28 | 97.3 % | 35.2 %, 1.23 |
| dalia | walking | 51.7 % | 2.63 | 83.9 % | 43.5 %, 2.28 |
| dalia | everything | 38.0 % | 2.39 | 88.3 % | 26.7 %, 2.32 |
| galaxy | at rest | 67.9 % | 1.48 | 94.7 % | 49.1 %, 1.32 |
| galaxy | everything | 56.6 % | 1.50 | 94.7 % | 39.6 %, 1.44 |
| band | at rest | 85.5 % | 1.87 | 92.0 % | 78.7 %, 1.74 |
| band | everything | 74.4 % | 1.81 | 92.6 % | 66.8 %, 1.67 |

On that arm it was sure in 81 % of the seconds in which the arm shook by less than 25 mg, in 32 % below 40 mg, and in
11 to 27 % above. Before it was 70, 16 and 8 to 14 %. Nobody took an electrocardiogram along there, so this says
nothing of how right it was. A stronger amplifier made the pulse and the noise stronger alike and was of no use.

### Another way

`tools/pulse/autocorrelation.c` is the usual one: the light laid over itself, later and later, less what movement does
the same, and a rate followed as long as the next is near it. Its numbers were chosen with the same people. The same
report:

| Set | Doing | Sure | Error | Within 5 | For comparison: sure, error |
| --- | --- | --- | --- | --- | --- |
| dalia | sitting | 56.7 % | 10.15 | 77.4 % | 86.0 %, 1.46 |
| dalia | walking | 15.5 % | 35.61 | 18.9 % | 66.1 %, 3.13 |
| dalia | everything | 23.0 % | 27.73 | 45.1 % | 53.3 %, 2.74 |
| galaxy | at rest | 55.7 % | 4.64 | 89.4 % | 83.1 %, 1.70 |
| galaxy | running | 5.3 % | 54.19 | 9.9 % | 37.9 %, 1.52 |
| band | at rest | 63.6 % | 5.33 | 87.9 % | 89.0 %, 1.93 |

Once it follows a wrong rhythm it stays there, as each next one is near, and is sure of it. It is also sure of a lamp
on mains of 60 Hz for as long as that shines, and of the movement of a run alone in up to 16 % of the seconds. The one
taken keeps every rate in view at once, so that a wrong one loses as soon as the right one explains more.

## What it costs

`tests/pulse/` counts on QEMU, with the compiler and the options of the firmware, and fails above its limits:

| | |
| --- | --- |
| Instructions a call | about 230 000, always nearly the same. 240 000 are allowed |
| Stack | less than 400 bytes. 512 are allowed |
| Static memory | 9.4 KB |
| Code and tables | 5.7 KB, built for speed (`-O2`). Built for size it is 1.2 KB less and takes 271 000 instructions |

That is a number of instructions and not a time: QEMU knows nothing of cycles. 10 ms at 48 MHz are 480 000 cycles, so
an instruction may take 2.1 of them in the mean. Most take a Cortex-M33 one, multiplications among them; a load or a
jump takes two or three at times, and a division up to a dozen, of which there are some 1500. With an assumed mean of
1.5 a call takes 7 ms, if the code and the data are in fast memory. That is an estimate: only a watch can tell.

## The tests

[`tests/pulse/`](../../tests/pulse/) makes light and movement by rule, in integers (`made.c`): a pulse with its
harmonic and uneven beats, breathing, steps at any rate, an arm that waves, a loose strap, a lamp that changes, and
light with nothing in it. It tells whether the [rules](../architecture/heart-rate.md#the-pulse) are kept, and never
how good the module is.

```sh
west build -b mps2/an521/cpu0/janus -d build/pulse tests/pulse
ninja -C build/pulse run
python3 -I tests/scripts/test_pulse.py
```

The last one runs the same cases on the computer, where the compiler watches each access and each sum. One number
over ten minutes of everything is the same on both, so the watch answers what `judge.py` sees. Whoever changes
what the module answers puts the new number into `cases.c`, after `judge.py` has said that it is better.

It also puts faults into a copy of the module, one at a time, and fails if the cases do not notice: missing readings
taken for zero, movement ignored, harmonics not told apart, a rate never let go or never forgotten, a confidence that
is always the same, and others.

## What it cannot do

- **A pulse in the steps' rhythm**, or in that of every second step, cannot be told from them by anyone. What was known
  before is given for a few seconds, and then nothing until the two part.
- **A second wave as high as the first** in each beat is taken for a beat, and below about 100 beats twice the rate is
  given. Up to four fifths of the first one's height it is told apart.
- **Uneven beats** have a mean that jumps. With beats up to a third longer or shorter at random about a quarter of
  the seconds are more than 5 beats off, though it says 88 sure.
- **Noise in place of a pulse:** if the light turns into slow noise from one second to the next, a rate can come back at
  50 to 65 sure for some seconds now and then, up to 40 of the next 300 in the tests. Whether there is skin is for the
  sensor's driver to say.
- **Nearly all of this is of other watches' light.** How right it is with this sensor, this lamp and this strap has to
  be judged by [recordings of a watch](../architecture/heart-rate.md#the-recording).
