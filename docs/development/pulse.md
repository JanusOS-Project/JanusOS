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
2. **What is loud weighs less.** A hand that does something shakes the light for a second, and each of the eight
   windows that second is in would be lost. So a reading weighs the less the more the light changes within half a
   second of it, against the quieter part of the window. The fewer readings are left, the less is made of them. Once
   there are five still seconds since, only those are looked at. And of each change the mean of those around it is left
   out: an arm that turns a little lets the light drift by many times what a pulse moves it.
3. **A spectrum** of that and of the movement along three axes: two transforms of 512 points. What is faster than any
   pulse tells how much of the light the sensor makes up itself, if that is as little as a sensor can. Most of it does
   not count as change, and a line has to be above four times its mean. Each line of the light becomes its share of
   all the change.
4. **What the movement has too is left out**, line by line: its rhythms, its shocks, which are weak in the long run,
   and on a walk all multiples of the arm's swing, which is half as fast as the steps. The accelerometer shows little
   of the swing, and the light much.
5. **Each rate from 35 to 210 is rated** by its line and that of twice the rate, its harmonic, which a pulse has. If
   there is as much at half the rate, the rate is itself a harmonic. So the double and the half are told apart.
6. **How likely each rate is** is kept from second to second. It spreads by as much as a heart changes in a second,
   and each rate gains by what it explains. What movement hides does not gain, and does not lose at once either: it
   gets less sure while it spreads. The first look has several seconds in it that are all new, where each later one has
   a single new one, and counts as three.
7. **The likeliest rate is the answer**, and how likely the five beats to each side of it are is how sure it is. A
   table that was counted on recordings turns that into how often it was right.
8. **Which one it is now** is looked up in the last five seconds. What is believed is the rate of about four seconds
   ago, as most of the light it comes from is from then. So the strongest rate up to 14 beats to each side of it is
   taken from the newest light, in which the last second weighs most, and the less likely the further away it is. With
   a movement in those seconds the believed one stays.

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
and for each second the mean heart rate of the eight that end with it, and of the last four. In GalaxyPPG that is
counted anew from the electrocardiogram, as the list of beats in the set runs away from it by up to two minutes for
some people.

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
python3 -I tools/pulse/judge.py recordings --late
python3 -I tools/pulse/judge.py recordings --no-pulse
python3 -I tools/pulse/judge.py recordings --module tools/pulse/autocorrelation.c
python3 -I tools/pulse/judge.py recordings --people tune --set CHANCE=30U
```

**People with an odd number are for choosing the numbers in `pulse.c`, people with an even one only for the report.**
Without `--people` only the latter are judged. Whoever changes a number looks at `--people tune`, and at the others
once, when all is done. The more often they are looked at, the less they say.

## Results

All of this is of people with an even number. They were looked at six times: when the numbers were fixed, after a
made-up walk with little movement had shown a fault, whose cure changed one number (`QUIET`), twice after a watch
had shown how [weak a pulse](#a-weak-pulse) its light gives, and twice after its wearer had found it
[late](#how-late-it-is). "Sure" is the part of the seconds with a confidence of at
least 50, the others are about those: the mean error in beats a minute,
the error that 95 % stay below, and how many are within 5 beats.

| Set | Doing | Seconds | Sure | Error | 95 % | Within 5 |
| --- | --- | --- | --- | --- | --- | --- |
| dalia | sitting | 4096 | 91.5 % | 1.14 | 4.2 | 96.2 % |
| dalia | walking | 3618 | 65.8 % | 2.87 | 11.9 | 82.4 % |
| dalia | cycling | 3266 | 70.9 % | 3.93 | 26.9 | 90.6 % |
| dalia | everything | 56772 | 58.9 % | 2.33 | 8.6 | 88.9 % |
| galaxy | at rest | 19292 | 88.6 % | 2.17 | 6.7 | 90.9 % |
| galaxy | walking | 1400 | 51.8 % | 5.61 | 52.0 | 84.4 % |
| galaxy | running | 2298 | 37.2 % | 1.99 | 6.7 | 91.8 % |
| galaxy | everything | 43761 | 77.1 % | 2.18 | 6.4 | 91.6 % |
| band | at rest | 19292 | 91.1 % | 1.89 | 5.9 | 93.3 % |
| band | walking | 1400 | 29.5 % | 2.35 | 6.9 | 87.7 % |
| band | running | 2298 | 21.1 % | 2.03 | 7.1 | 90.9 % |
| band | everything | 43761 | 81.5 % | 1.93 | 6.2 | 92.8 % |
| wrist | walking, running | 1745 | 0 % | | | |
| wrist | cycling | 979 | 46.8 % | 1.90 | 5.2 | 94.5 % |

- **The error is where it has to be but for one set of walks, how often there is a rate is not always.** At rest it is
  sure in 89 to 92 % of the seconds, over a day in 59 % and not in 60 %. On a walk it goes by the
  person: whose heart beats near the rhythm of the steps or of half of them gets none. In the wrist set the steps
  drown the pulse, and there is none. Movement may hide less (`WEAK`, `QUIET`), and there is a rate more often: then it
  is the steps' now and then.
- **In one of twelve walks of GalaxyPPG it gave the steps for the heart**, for 47 s. That is most of the error of 5.61
  there. Over all seconds in which it is sure, the rate given is wrong and a rhythm of the steps in 0.4 to 1.0 %.
- **People differ more than these means show** (`--persons`). At rest the error is 0.7 to 3.5 from person to person.
  Of the six who walked in dalia two were 1.1 and 1.3 off, and four 4.0 to 9.2, with 28 to 70 % of their seconds
  within 5 beats though it said 59 to 66 sure. On GalaxyPPG's walks three of twelve had no rate at all on one wrist,
  and three on the other.
- **First rate:** of 605 starts at rest 86 % were sure within 10 s and 97 % within 30 s, half of them after 4 s. The
  first one is 3.0 beats off in the mean.
- **Confidence** promises no more than it keeps, over all people of a set: of the seconds with 50 to 59 sure 68 to
  82 % are within 5 beats, with 60 to 69 71 to 86 %, with 70 to 79 77 to 91 %, with 80 to 89 88 to 99 %, and from 90
  on 97 to 99 %.
- **Light without a pulse** is not given a rate: noise, mains at 50, 100 and 120 Hz, a lamp that steps, a full sensor,
  breathing, and the movement of these people alone put into the light, two hours of each. The one exception is noise
  that is stronger the slower it is (1/f): that gets one in 0.12 % of the seconds, for 2 s at most, and the
  movement of one kind of work in 0.06 %.
- **More light is better**, up to a point. Before the rate was made to come sooner, over a day of dalia it was sure in
  52 % of the seconds at 1500 counts, in 55 % at 3000, in 57 % at 12000 and in 58 % at 40000, and at rest in 85, 88, 90
  and 90 %. The error stays. Where the missing readings are makes no difference.

### How late it is

Who sees two watches side by side sees which one follows the heart. `--late` compares the rate with that of the last
four seconds, and with the same of each of the ten seconds before. At rest, where it is sure:

| Light | | Off the rate of now | Within 3 | Most like the rate |
| --- | --- | --- | --- | --- |
| Usual | The believed rate alone | 3.09 | 67 % | 3 s ago, 1.94 off |
| Usual | Looked up in the newest light | 2.22 | 80 % | of now |
| [Weak](#a-weak-pulse) | The believed rate alone | 3.02 | 67 % | 3 s ago, 1.84 off |
| Weak | Looked up in the newest light | 2.12 | 81 % | of now |

With the people for choosing, the true mean of the last eight seconds was 2.0 off the rate of now: a heart beats faster
and slower with each breath.

### A weak pulse

An arm in an HK10 ULTRA3 gave 5400 to 7100 counts, of which the pulse moved 0.10 to 0.16 % on one occasion and 0.02 to
0.04 % on another, a sixth to a fiftieth of what is taken for usual above. The sensor's own noise was 0.009 % from
reading to reading. So these recordings were judged with `--level 5600 --depth 0.05 --noise 0.3` too. The averaging of
two changes, the third power in `believe()` in place of the fourth, `CHANCE`, the weighing of what is loud and the
leaving out of the sensor's noise came from that, first the one half of them and then the other, and after them what
makes the rate come sooner:

| Set | Doing | Sure | Error | Within 5 | With the first half alone: sure, error |
| --- | --- | --- | --- | --- | --- |
| dalia | sitting | 60.2 % | 1.12 | 97.6 % | 41.3 %, 1.25 |
| dalia | walking | 49.4 % | 2.69 | 84.6 % | 45.5 %, 2.27 |
| dalia | everything | 38.0 % | 2.05 | 91.2 % | 27.8 %, 2.27 |
| galaxy | at rest | 66.7 % | 1.93 | 93.2 % | 57.4 %, 1.38 |
| galaxy | everything | 55.5 % | 1.98 | 93.4 % | 45.4 %, 1.44 |
| band | at rest | 86.0 % | 1.86 | 93.5 % | 80.8 %, 1.79 |
| band | everything | 74.3 % | 1.86 | 93.4 % | 68.1 %, 1.72 |

Of the starts at rest 73 % are sure within 10 s and 85 % within 30 s, where it was 52 and 72 %. Light without a pulse
gets a rate in at most 0.22 % of the seconds.

On that arm the first recording of 20 minutes had a rate for 490 s in place of 326 s with the noise left out and the
loud weighing less. The second one, with the weaker pulse and a hand that seldom lay still, went from 15 s of 930 to
39 s with that, and to 118 s with what makes the rate come sooner. In a third one, of 6 minutes at a keyboard, half
the starts on a hand that lay still had a rate after 5 s in place of 9.5 s. Typing leaves next to none: it moves the
light by 5 to 20 times what this pulse does. Nobody took an electrocardiogram along there, so this says nothing of how
right it was. A stronger amplifier made the pulse and the noise stronger alike and was of no use, and a longer window
than eight seconds made it worse.

### Another way

`tools/pulse/autocorrelation.c` is the usual one: the light laid over itself, later and later, less what movement does
the same, and a rate followed as long as the next is near it. Its numbers were chosen with the same people. The same
report:

| Set | Doing | Sure | Error | Within 5 | For comparison: sure, error |
| --- | --- | --- | --- | --- | --- |
| dalia | sitting | 56.7 % | 10.15 | 77.4 % | 91.5 %, 1.14 |
| dalia | walking | 15.5 % | 35.61 | 18.9 % | 65.8 %, 2.87 |
| dalia | everything | 23.0 % | 27.73 | 45.1 % | 58.9 %, 2.33 |
| galaxy | at rest | 55.7 % | 4.64 | 89.4 % | 88.6 %, 2.17 |
| galaxy | running | 5.3 % | 54.19 | 9.9 % | 37.2 %, 1.99 |
| band | at rest | 63.6 % | 5.33 | 87.9 % | 91.1 %, 1.89 |

Once it follows a wrong rhythm it stays there, as each next one is near, and is sure of it. It is also sure of a lamp
on mains of 60 Hz for as long as that shines, and of the movement of a run alone in up to 16 % of the seconds. The one
taken keeps every rate in view at once, so that a wrong one loses as soon as the right one explains more.

## What it costs

`tests/pulse/` counts on QEMU, with the compiler and the options of the firmware, and fails above its limits:

| | |
| --- | --- |
| Instructions a call | about 320 000, always nearly the same, which are allowed |
| Stack | 500 bytes. 512 are allowed |
| Static memory | 9.7 KB |
| Code and tables | 8.4 KB, built for speed (`-O2`) |

That is a number of instructions and not a time: QEMU knows nothing of cycles. 10 ms at 48 MHz are 480 000 cycles, so
an instruction may take 1.5 of them in the mean. Most take a Cortex-M33 one, multiplications among them; a load or a
jump takes two or three at times, and a division up to a dozen, of which there are some 1500. With that mean
a call takes 10 ms, if the code and the data are in fast memory. That is an estimate: only a watch can tell.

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
  50 to 65 sure for some seconds now and then, up to 50 of the next 300 in the tests. Whether there is skin is for the
  sensor's driver to say.
- **Nearly all of this is of other watches' light.** How right it is with this sensor, this lamp and this strap has to
  be judged by [recordings of a watch](../architecture/heart-rate.md#the-recording).
