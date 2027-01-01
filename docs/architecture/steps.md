# Steps

The page for the day's steps, a [system surface](system-surfaces.md) in `wm/steps/`: how many,
how much of the goal, and when.

| Part of the scroll | Content | From |
| --- | --- | --- |
| Today | One ring for the goal with the count in it, and the goal below | `health/steps` |
| The hours | A bar for each hour of today, and the way walked | `health/history`, 15-minute buckets |
| The days | A bar for each of the last seven days with its weekday, a line at the goal, and the mean | The same |

The three are one below the other in one content, which the crown and a finger move
[as any other](input.md#how-content-moves): a detent is 56 px and one pulse, and the content rests
wherever it is left. A part is seven detents high, and the heading of the next one shows below it, so
that the page says that there is more. At the end the days have their heading at the top. The title
and the time stay where they are above all that, and the
[scroll indicator](ui-format.md#the-scroll-indicator) says how far down it is. The content moves
[as one picture](graphics.md#lists-on-a-picture).

The ring fills as the page opens, and closes with a mark once the goal is reached: a check mark and
"Goal Reached" take the place of the goal. The [alert](alerts.md#the-step-goal) says so once wherever
the user is.

The surface asks for the history before a launch builds its page, so that the ring, the hours and
the days are right [from the first frame on](system-surfaces.md#app-manager), as it comes to the
front and with each new quarter of an hour while it is there, and puts it into its own topics as a
[series](datacenter.md#series). Days and hours are local ones, by the offset in each bucket, so that
a journey does not move what was walked. A day of which the watch has no buckets is a bar of 0.
Before the clock was ever set there is no history: the two other parts say so.

Without steps the ring is empty and the count is 0. Above the goal the ring stays full and the
count goes on. A watch that cannot count, as with an accelerometer that does not work, has a dash in
place of the count, as on its faces, and no goal.

## What the topics hold

The page binds the count, the goal and the way walked to `health/steps`. The
[controller](../../wm/steps/steps.c) publishes the rest on topics of the surface:

| Topic | Content |
| --- | --- |
| `steps/today` | Whether the goal is reached, whether the count has five digits, for which the page has a smaller font, and whether there is a count at all |
| `steps/hours` | 24 values, what a full bar and half of one stand for, the hour with the most steps and the one after it |
| `steps/days` | Seven values up to yesterday and seven with today's alone, what a full bar stands for, the goal, the mean, and seven weekdays |

Both histories have a `state`: 0 without a history, 1 without steps in it, 2 with some. The page
shows its parts by that value.

- The history is read again also with each minute as long as there is none, with another offset from
  UTC, and when the count goes down: a day has begun, or a clock set back has taken steps away.
  Between two quarters the bars may be behind the count.
- It is read a page of 32 buckets at a time ([wm/history/](../../wm/history/), which the page of the
  [heart rate](heart-rate.md) uses too). If it is another one before the last page, or an answer
  does not go on, none of it is shown until the next minute.
- Steps of a local day that is still to come, as after a flight to the west, wait for that day. So
  does the count.
- The chart of the hours goes up to a round number, at least 1000, with a line at half of it: a
  few steps are a low bar. That of the days goes up to the goal, or the best day above it.
- The mean is that of the days from the first one with steps to today. The first days of a watch do
  not have a mean of seven.
- The way walked is not there while `health/steps` has none. Nothing measures it yet.

## Verification

The function from buckets to hours and days is pure and has tests for midnight, a change of the zone
between two buckets, summer time, an hour that is there twice, and a history that begins today
([test_buckets.c](../../tests/wm/test_buckets.c)). The controller and the page have theirs against a
history of the test's own, in each state, language and clock, and as it moves
([test_steps.c](../../tests/wm/test_steps.c)). The watch script `qemu_steps` goes through the three
parts, forward and back, with the crown and with a finger
([testing](../development/testing.md#script-time)). On the watch the
[step table](../development/testing.md#step-tables-on-the-watch) `daily_pages` opens them, and `daily_speed`
holds their pace against the launcher's.
