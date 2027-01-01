# Alerts and reminders

An alert comes to the user by itself: the watch lights, says one thing and vibrates once.
The reminder to get up and the step goal are the first two. The phone's notifications will
use the same way.

## From a service to the user

```mermaid
flowchart LR
    S["services/health<br/>decides that there is something to say"] -->|event| A["wm/overlay/alert<br/>decides whether to say it now"]
    Q[quiet/now] --> A
    A --> D[Lights the screen, shows the page]
    A -->|haptics/play alert| H[services/haptics]
```

A service publishes an event and knows nothing of a screen. The alert overlay has a
table with one line per kind: the event's topic, the page, and how its texts are made
from the event. Adding an alert adds a line and a page, and no code that knows one kind
from another.

The overlay is the one gate. In this order it

1. reads `quiet/now`: while [Do Not Disturb](quiet.md) is on, the event is gone;
2. waits while another panel holds the screen, such as a pairing, the power menu or the
   [flashlight](control-center.md#its-pages), for at most 60 s, and gives up then;
3. lights the screen if it is dark, shows the page and vibrates.

A newer alert of the same kind replaces the one shown or waiting. One of another kind
comes after the first has gone. An alert goes with a tap on its button, a swipe down, a
press of the crown or [the side key](control-center.md#the-side-key), when the screen goes dark, and
by itself after 10 s. What was under it is as it was. With vibration off, or without a motor, the
page shows all the same.

### While an alert waits

- The 60 s begin with the event, whatever the alert waits for: a panel, an alert of another
  kind, a finger, or a screen that does not light. A newer event of the same kind has 60 s of
  its own, and a newer one for the alert that is shown gives it 10 s more and another pulse.
- An event in the dark asks for light once. The alert comes with `system/screen`, and there
  is no timer while the watch sleeps: after 60 s it is given up when the screen is next on.
- Whoever darkens the screen while an alert waits wants no light. It is over then, and so
  is one that was lit for and had not come yet.
- Do Not Disturb is read again until the page is there. Turned on meanwhile, it ends an
  alert that waits, and one that is shown stays. As long as nobody publishes `quiet/now`
  nothing is quiet.
- The [phone's panels](system-surfaces.md#phone-panels) and the power menu do not wait for an
  alert. One that is shown is over with them, one that is not waits on. The battery's
  warning, which waits as long as it has to, comes before an alert that waits, and after one
  that is shown.
- An alert does not hold the screen lit. It starts the time to blank again as it comes, and
  a time-out shorter than 10 s ends it earlier.

### The page

A page in `assets/system/` is black, with a symbol on top, a title, one line, and one button
over the full width. The gate finds three parts by their names: `line`, whose text the kind
makes, the button `ok`, and `mark`, the symbol, which grows from half its size as the page
comes. A page without `mark` has no motion. Title and button are texts of the
[language packs](text-fonts.md), and all three follow a change of the language. The crown
turns nothing.

## The reminder to get up

The health service counts how long its wearer has not walked. When that reaches
`settings/sit.interval_min` it publishes `health/sat`, and again after each further interval.

It is off until somebody turns `settings/sit.on` on, on a new watch and on one that was updated
from a version without it. The interval is an hour then and the period 9:00 to 21:00, unless they
were chosen otherwise. A version without the reminder drops its settings from the storage, so
that it is off again after a way back. [Settings](system-surfaces.md#settings) has a page under Health
to turn it on and choose the rest, which says that it is off by default, and a phone can do the same
([protocol](companion-protocol.md#settings-0x0004)).

| What happens | The count |
| --- | --- |
| A minute of walking, altogether, within the last three minutes | Begins again |
| Less than that | Goes on |
| The watch lies still, as on a table, for 10 minutes | Is given up. It begins again when the watch moves |
| It is on a charger | Is given up at once. It begins again when the watch is off it |
| The day's period begins, or the switch is turned on | Begins again |
| Outside of the period, or with the switch off | There is none |
| The clock was never set | There is none |
| The interval is changed | Goes on. If it is over by now the reminder comes with the next minute |

The rules are a pure module, `services/health/sit.c`, that is given each minute what
happened in it. It needs no timer of its own: it looks at each `time/clock`. A reminder that
Do Not Disturb holds back, or the overlay gives up, is not repeated later. The count goes on, so
that the next one comes after the next interval.

What it is told comes from what is measured anyway, by `services/health/sitting.c`:

- **Walking** is what the [gate of the step counter](services.md#what-a-walk-is) has
  confirmed. The time runs from the walk's beginning, as far as the gate saw it, to its last
  sign. A pause the walk outlives, as at a door, belongs to it, as its steps do.
- **Still** means that gravity pulls at the watch from the same side as when it was last seen
  to move: the mean of the last half second of samples, within 20 mg or a degree on each axis,
  compared once a minute. The [parked accelerometer](services.md#motion-sampling) sends no
  samples and need not: the last ones say how the watch lies, and it wakes the watch for a
  movement in the dark as well. Whether samples came at all would be a worse sign: every knock
  at a table brings some, and leaves the watch where it was.
- **Minutes** are counted by the uptime, rounded to whole ones with the rest kept. A
  `time/clock` that is late, is skipped or comes twice changes nothing, and neither do a clock
  that is set and a wrap of the uptime. The clock only says whether it is in the period.

The period may go over midnight, and its last minute is the one before `to_min`. A clock
that lost its time with an empty battery counts as one that was never set, as it does for the
[history of steps](services.md#a-clock-that-is-set). Without anything that measures, or with
an accelerometer that has failed, nobody is reminded.

An arm that rests for ten minutes without turning by a degree is taken for a table. Its
wearer is then not reminded until an interval after the next movement. How often that
happens has not been measured on people. A sensor that only counts steps, as the
simulator's, cannot tell a table: its steps are the walk, at 100 a minute.

## The step goal

`health/goal` comes when a step makes the day's total reach the goal, once a day. It does
not come when the user lowers the goal below the total, when stored steps are read at a start,
or a second time after a restart on the same day: the day it came last is stored.

The day is the watch's local one, the same as that of `health/steps`. Its number is stored
under `health/goal/day` as the event goes out, apart from the
[history](services.md#what-is-stored): after a crash the steps since its last append are walked
again, and would reach the goal again. That is one small write for a day on which the goal is
reached, which the storage makes within its usual two seconds. Nothing of the reminder is stored
but its settings.

A goal that is raised after it was reached is not told of again on that day. A clock that is
set, or a journey, moves steps from one day to another without a step, and tells nobody.

There is no switch for it but Do Not Disturb. It comes while its wearer walks, as only a step brings
it, and at night only to somebody who has walked the whole goal since midnight. The day counts as
told when Do Not Disturb holds it back, too.

## Verification

The rules of the reminder are tested by table with made-up minutes: exactly a minute of
walking, 59 s of it, a table, a period's first and last minute, over midnight, a switch
turned off and on, and a changed interval. `tests/services` runs the service over them with a
made-up movement, first with a switch that nobody has touched, and the goal over a restart. The
overlay's tests in `tests/wm` run each line of the first section with a fake event: Do Not Disturb,
a panel in the way, a dark screen, two alerts. `qemu_alerts` shows the pages in both languages. On
the watch the [step table](../development/testing.md#step-tables-on-the-watch) `daily_pages` has each
of the two come in the dark with its pulse and go by itself.
