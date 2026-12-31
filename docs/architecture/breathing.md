# Breathing

A session of slow breaths: a flower that opens while breathing in and closes while
breathing out, and a rhythm on the arm to follow with closed eyes.

## The session

| | |
| --- | --- |
| Length | 1 to 5 minutes, chosen with the crown. The last choice is kept until a restart |
| A breath | 60/7 s, so that 7 are exactly a minute: 4.000 s in, 4.571 s out |
| Before the first one | 2.6 s: "Be still and breathe", while the flower comes to the middle and closes |
| At the end | One long pulse, and what was done: the time and the breaths |

`wm/breathe/` is a [system surface](system-surfaces.md). It needs the motor and the time of
the display, neither of which an application gets.

**Everything is a function of the time since the start.** The picture of a frame, the word "in"
or "out", the minutes left and the pulses are each worked out from `now - start`, by
[gui/breath.h](../../gui/include/gui/breath.h). So a frame that comes late jumps to where it
belongs, and the picture and the pulses cannot drift apart, and a screen that went dark and
comes back shows the breath the arm feels.

A session keeps the display on: its owner says that it is
[being watched](power-management.md#what-counts-as-use). An arm that is put down makes it dark all
the same. The session goes on by its rhythm.

### What becomes of a session

| What happens | The session | The motor | The display |
| --- | --- | --- | --- |
| The arm goes down | Goes on to its end | Goes on | Dark, and nothing of the page runs |
| The page is left, or End | Is over | Silent at once | Times out as ever from then on |
| Its time is over, lit or dark | Is over | One long pulse, then silent | A dark one stays dark, a lit one times out |
| An alert, a phone's question, the control center, the power menu | Goes on under it | Goes on | As what is on top has it |
| The battery is low | Goes on | Goes on | Stays lit |
| The battery is critical | Goes on to its end | Silent at once, as for all feedback | Times out as ever |
| The watch restarts | Is gone, with the minutes chosen | Silent | – |

Whatever ended it, no pulse and no hold on the display are left behind, and at no time is there a
lock against sleep but while the motor runs.

### One page

The surface has one page with three parts, before, during and after a session, and
`breathe/session.state` says which of them is seen. So Start builds nothing, the flower goes
on from where it was, and a session that is over in the dark has no page to open.

- **Before:** the flower at rest, a `Picker` for the minutes, and Start.
- **During:** the flower, the word below it, and the minutes left at the top, one that has begun
  counted as whole. The words come with the first three breaths only; after that the flower and
  the arm say it all. A touch anywhere offers End for 3 s in the place of the word.
- **After:** a smaller flower, the time and the breaths, Again and OK. Again starts a session of
  the same length from the flower that is there. A session given up before nine tenths of a
  breath goes back to the beginning, as there is nothing to say of it.

The page publishes `minutes`, `start`, `offer`, `end` and `ready` to `breathe/ui`. The controller
brings `breathe/session` up to date at the next change there is, with a single timer, and only
while the screen is on. As it lights again, the state is worked out before the first frame.

## The flower

Six circles whose middles lie on a ring. Breathing in, the ring grows from nothing to 92 px, the
circles grow from 37 px to the same, and all turn by 75 degrees; breathing out goes the same way
back. How far the flower is open runs on 6t⁵ − 15t⁴ + 10t³ both ways, whose speed and
acceleration are 0 at both ends, so nothing jerks where one turns into the other. The colors go
from teal to green across the ring, and a circle is denser at its rim.

`Breath` is a [registered widget](ui-format.md#registered-widgets) with the start and the length
of the session as its subjects. It asks for frames only while a session runs and it is in sight,
and has only the box of the flower drawn, as it was and as it is. A frame in which nothing has
moved, as where a breath turns, draws nothing.

### Drawn in one pass

A circle looks the same however it is turned, so its picture is a table: how much light it lets
through at a distance from its center. Where circles lie over each other each weakens the light
by its part, whatever their order. So their logarithms are added up for a pixel, and the
pixel is written once, with its final color ([petals.c](../../gui/widgets/petals.c)).

Six scaled copies of one picture, blended by the chip's 2D engine, were the first idea. They do
not do here:

- The engine puts a picture at whole pixels. Around the turn of a breath the circles move by less
  than that from frame to frame, and they would jump one by one.
- The engine blends a source over a destination with an opacity. It has no blend that adds light.
- Six blends of 184 × 184 px read 203,000 px from the frame buffer and write them back, for the
  131,000 px that the open flower covers, and each has to wait for the one before.

The pass knows centers and radii to 1/256 px, and a circle's edge is a pixel wide and soft. It
works out a band of rows at a time in fast memory while the engine copies the one before to the
frame buffer, as [one pass over a scene](graphics.md#one-pass-over-a-scene) does. Neighboring
pixels round the 16 bits of a color differently, so that no steps show in it.

| Flower | Pixels written | Circles added to pixels | Instructions a frame | At 240 MHz, estimated |
| --- | --- | --- | --- | --- |
| Closed | 74 × 74 = 5,500 | 25,000 | 0.27 M | 2 ms |
| Half open | 222 × 214 = 47,500 | 72,000 | 0.86 M | 5 ms |
| Open | 362 × 362 = 131,000 | 160,000 | 1.79 M | 10 ms |
| The launcher's grid, dragged | 410 × 494 = 202,500 | – | – | [10 ms](graphics.md) |

The instructions were counted in QEMU. The time takes 1.4 clocks for one, and the copies of the
bands, 5 ms for the open flower, go on beside it. In QEMU with 4 ns an instruction a whole breath
had 528 frames in 8.56 s, 16.0 ms apart up to the 95th percentile and 16.1 ms at the 99th.
Drawing took 4.4 ms a frame on average and 8.4 ms at most, for 55,600 px on average. None of this
has been measured on the watch yet.

Trails behind the circles would be twelve more flowers, weaker ones, in each frame and about
three times the work. There are none.

A session moves for minutes, and work that waits until nothing moves must not wait that long.
While the flower moves by less than a pixel in 0.1 s its motion is [calm](graphics.md#motion),
and such work gets its turn.

## The rhythm

Breathing in is felt as 17 taps, at 1.1^i − 1 s for i from 0 to 16: 0.1 s apart at first, and
each gap a tenth longer than the one before. Breathing out is felt as nothing. The motor can only
be on or off, so the strength of a pulse is its length: 30 ms for a tap, 300 ms for the end.

`haptics/play` is a pulse at a time, asked for as something is touched, and it refuses while
the screen is dark. A rhythm is sent as a whole with `haptics/score`: the pulses of a
round, how many rounds, and when the first one begins, which may lie ahead. The
[haptics service](input.md#haptics-service) plays it from its own timer. It wakes the watch to
start a pulse and to stop it, and nothing else has to run.

| Rule | Why |
| --- | --- |
| A new score replaces the one that plays; one without pulses ends it | There is one motor |
| A pulse whose time has passed by 40 ms is left out | A late one would be felt as a wrong one |
| The battery's rule holds, the screen's does not | The arm is down with closed eyes |
| Feedback switched off silences it, and on again it goes on in time | It is the switch of every pulse |
| `haptics/play` during a score is refused while a pulse runs | As two of its own are |

A round is a whole number of ms, 8,571, and a breath is not. At the end of the longest session,
35 breaths, the taps are 15 ms ahead of the picture, less than a frame.

The pulse at the end is no part of a round, so it is a score of its own. The controller sends it
while the last breath goes out, when the taps are over, from a timer that needs neither the
screen nor the GUI. It starts at the end of the session and leaves a dark screen dark.

Between two pulses nothing holds the watch awake: the service takes no lock, and the CPU sleeps
as deep as the time until the next pulse allows. Only while the motor runs does its
[driver](../../drivers/haptics/haptics_gpio_erm.c) rule out the
[sleep](power-management.md#ownership-at-the-sleep-boundary) in which nothing says
that the pin keeps its level.

## Verification

The function from time to picture is tested at its corners and for being continuous, and the
pixels against six circles laid over each other one by one (`tests/gui/test_breath.c`). The score
is tested with a clock that the test moves: replaced, ended, silenced, late, wrapped
(`tests/services/test_score.c` and `test_haptics.c`). The controller runs on its real page with
such a clock too (`tests/wm/test_breathe.c`). In QEMU `qemu_breathe` darkens and lights the
screen in the middle of a session, has the motor go on in the dark, leaves one session with the
crown and lets another end in the dark. On the watch the
[step table](../development/testing.md#step-tables-on-the-watch) `daily_pages` times each pulse of two breaths and
a half, and `daily_speed` holds the frame rate against the launcher's, which it has to be. The
pulses have to be felt right, too: neither has been tried yet.
