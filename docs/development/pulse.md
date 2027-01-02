# Judging the pulse

[`services/health/pulse.c`](../../services/health/pulse.c) finds the heart rate in the light from the skin and
the movement of the arm ([Heart rate](../architecture/heart-rate.md#the-pulse)). Whether it keeps its rules is
tested with light made by rule. How good it is, only recordings of people with an electrocardiogram can tell. This
is how both are done, and what came of it.

## How it works

Each second, over the last eight of them:

1. **The change from reading to reading**, as a part of the light itself. So neither the lamp's strength nor the
   skin's colour matters, and slow drift is small. If the lamp's strength steps between two seconds, what is from
   before is brought to the new one. Missing readings are put between their neighbours.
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

## What it cannot do

- **A pulse in the steps' rhythm**, or in that of every second step, cannot be told from them by anyone. What was known
  before is given for a few seconds, and then nothing until the two part.
- **A second wave as high as the first** in each beat is taken for a beat, and below about 100 beats twice the rate is
  given. Up to four fifths of the first one's height it is told apart.
- **Uneven beats** have a mean that jumps. With beats up to a third longer or shorter at random about a quarter of
  the seconds are more than 5 beats off, though it says 88 sure.
- **Noise in place of a pulse:** if the light turns into slow noise from one second to the next, a rate that was known
  can come back at 50 to 65 sure until it is forgotten, half a minute later at the latest. Whether there is skin is
  for the sensor's driver to say.
- **All of this is of other watches' light.** What this sensor, this lamp and this strap give has to be judged by
  [recordings of a watch](../architecture/heart-rate.md#the-recording).
