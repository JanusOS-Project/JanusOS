# Do Not Disturb

While Do Not Disturb is on nothing comes to the user by itself. The user turns it on for
a time in the [control center](control-center.md), or it goes on and off by itself every
day. This document has the rules, which one pure function decides, and who asks it.

## What it holds back

What comes to the user is held back. What answers the user, what somebody asks for, and what cannot
wait are not:

| | Do Not Disturb on | Vibration off |
| --- | --- | --- |
| The [reminder](alerts.md) to get up, a goal reached, and later the phone's notifications | Held back, light and motor too | Shown, without the motor |
| A pairing that asks for an answer, by a phone or a web page | Shown and felt | Shown, without the motor |
| The phone that looks for its watch | Shown and felt | Shown **and felt** |
| The battery that is low or critical | Shown | Shown. It has no pulse |
| The power menu | Shown | Shown. It has no pulse |
| An alarm. JanusOS has none yet | Is not to be held back | To be decided with it |
| The crown's detents and ends | Felt | Not felt |
| A [breathing](breathing.md) session | Shown and felt | Shown, without the motor |
| A [notice](system-surfaces.md#system-notice) | Shown | Shown. It has no pulse |

Whoever is about to disturb reads `quiet/now` at that moment and gives up if it is on: that is
`wm/overlay/alert.c` alone. What was held back is gone: nothing is shown later. The switch for
vibration, `settings/haptics`, is something else. The [haptics service](input.md#haptics-service)
applies it to every pulse but `search`, the one for whoever looks for the watch.

## Three things that are stored

| | Values | Where |
| --- | --- | --- |
| The *period* | On or off, from, to. A local minute of the day each. Off, 22:00 and 7:00 by default | `settings/quiet` |
| The *manual* time | None, until a moment, or for good | The quiet service, by itself |
| The *skip* | None, or until the end of one period of the day | The quiet service, by itself |

The period begins at `from` and ends at `to`, which itself is no longer in it. With `to`
below `from` it goes over midnight. The two are never equal. A day's stretch of it is
called a *night* here, whenever it is.

**Do Not Disturb is on while the manual time lasts, or while now is in a night that is
not skipped.** Everything else follows from that.

There are two kinds of moments. The hour of "for an hour" is a length: it ends an hour
after it began, to the minute, also if the clock is set or the zone changes meanwhile.
9:00 and the end of a night are what a clock on the wall says: they stay at that local
date and time whatever happens to the clock.

A night is known by its end. The skip is of that one night: if the clock is set back to a time
before it, it is still skipped when it comes, and the night before it is not. The end of the
hour is counted in seconds while the clock is set by seconds, and is the nearest full minute.

## What the user does

| Action | What changes |
| --- | --- |
| Off, while it is on | The manual time ends. If now is in a night, that night is skipped, whatever turned it on |
| For an hour | The manual time is until an hour from now. The skip stays as it is |
| Until 9:00 | The manual time is until 9:00, today's from 0:00 until 8:00 and tomorrow's from 8:00 on, so always more than an hour |
| Until turned off | The manual time is for good |
| Until the period ends | In a night: the skip goes, and with it the manual time. In no night: the manual time is until the end of the next one by the calendar, and a period that changes later does not move it |

Which choices there are depends on the period alone. They are always the same three or
two, in this order, however close their ends are:

| Period | Choices |
| --- | --- |
| Off, or the clock was never set | For an hour, until 9:00, until turned off |
| On | For an hour, until the period ends |

A choice is never hidden. While the clock was never set, until 9:00 is in the list but cannot
be chosen, as nobody knows when that is: its `can` is 0, its end is `DC_QUIET_NEVER`, and
`quiet/set` with it is `DC_EINVAL`.

Each choice says when Do Not Disturb would then really end. For an hour at 21:30 with
nights from 22:00 to 7:00 that is 7:00: the night takes over at 22:00. What counts is what is so
when a choice is made, not when it was shown: one that has gone meanwhile is `DC_EINVAL`.

## What happens to the period

| Change | What follows |
| --- | --- |
| Turned on, now being in a night | It is on at once |
| Turned on while the manual time is for good | The manual time is until the end of this night or the next one |
| Turned off | The skip goes. The manual time stays |
| Another `from` or `to` | If now is in the skipped night, and in a night of the new times too, that one is skipped until its end. Else the skip goes |
| The clock was never set | The period does nothing. The manual time works |
| The clock is set for the first time | As if the period were turned on then: a manual time for good ends with this night or the next one |
| The clock is set or the zone changes | Now is in a night or not, by the new local time |
| A moment stored lies in the past, as after a restart, or more than 26 hours ahead, as after a clock that was far wrong | It goes |
| The watch starts and its clock has lost the time | The moments go, as nobody knows how far they are. For good stays |

26 hours is the longest a moment can be ahead when it is chosen: 9:00 tomorrow, chosen at
8:00 on the day before summer time ends. A clock that is set back, or a zone that is far to the
west, can make one longer than that, and it goes as well.

An hour that the end of summer time repeats is there twice, and the period holds in both. A
moment in it is the second one, unless the minute before it is there only once: until 1:00
is until the first 1:00. An hour that the beginning skips is not there. A night that would
end in it ends with the jump, one that would begin in it begins with the jump, and one that lies
in it is not there on that day.

## What a control shows

`quiet/now` has it. `look` is one of three:

| `look` | Means | `minute`, `day` |
| --- | --- | --- |
| `DC_QUIET_ON` | On | When it ends, a night that takes over included. `DC_QUIET_NEVER` for good |
| `DC_QUIET_LATER` | Off, and the period will turn it on | When. In a skipped night the next night's beginning |
| `DC_QUIET_OFF` | Off, and nothing will turn it on | `DC_QUIET_NEVER` |

A tap on a control that is on turns it off at once. A tap on one of the others opens the
choices, from `quiet/choices`. The numbers are local minutes and days counted from today;
window management makes the text, in the language and with the clock format of the watch.

Examples, with nights from 22:00 to 7:00:

| At | The user | Then |
| --- | --- | --- |
| 14:00 | For an hour | Off at 15:00, on at 22:00 |
| 21:30 | For an hour | On until 7:00 |
| 21:45, a manual time running | Off | Off, on at 22:00 |
| 23:00 | Off | Off, on tomorrow at 22:00 |
| 23:30, after that | For an hour | Off at 0:30, on at 22:00 |
| 23:30, after that | Until the period ends | Off at 7:00 |
| 6:30, a skipped night | For an hour | Off at 7:30 |

## Who owns what

| Part | Place |
| --- | --- |
| The rules: one function from the three things and now to on, look, moments and choices; one for each action and change | `services/quiet/rules.c`, pure C without a clock of its own |
| The state, its storage, the topics | `services/quiet/quiet.c`, on the system work queue |
| The period | The settings service, `settings/quiet` |
| Controls and texts | `wm/` |

The service publishes `quiet/now` when it changes. It looks at each `time/clock`, which
comes at every full minute anyway, at a change of its settings and with each command. It has
no timer and never wakes the watch. All its moments are at full minutes, so
that it is never late. A subscriber on the GUI thread that hears of the same minute
runs after the services have dealt with it.

The manual time and the skip are stored as they change, both under one key. A restart within
a night that was skipped does not turn it on: until they, the period and the time are all
there, a moment at boot, `quiet/now` has no value, and the query and the command are
`DC_ENODATA`.

## An older JanusOS

A watch that comes from a JanusOS without all this has nothing stored for it: the period is
off, nothing is quiet, and vibration is on, as before.

The way back does no harm either. The settings service of 0.0.1 deletes each key under `settings/`
that it has no field for as it loads them, which here are `settings/quiet` and `settings/haptics`.
The quiet service's own key, `quiet/state`, is under a prefix that nobody loads there: it stays as it
is, a few bytes, and is not read. After an update the period is off and vibration on once more,
and what is in `quiet/state` is taken as after any restart: a moment that has passed is gone, and
"until turned off" still holds.

## Verification

`tests/quiet/` has a table with a line for each rule above, at the minute before, at and
after each moment, and over midnight, a daytime period, a clock set forward and back, a
change of the zone and both changes of summer time. A line is a story in words, such as "14:00,
for an hour, 59 minutes later", which `replay.c` tells the rules. A second implementation, `oracle.c`,
knows only the first rule and goes minute by minute. It has to agree with the first after
every word, in the table and over thousands of random days of actions and changes from a
fixed seed. A random story that fails is printed as a line for the table. Each rule taken out
of the code has to fail a test.

`tests/services/test_quiet.c` has the service around them: what is published and when, nothing
twice, what is stored and what a restart makes of it, over midnight too. `tests/services` has the
defaults of a watch with nothing stored, a key that nobody has a field for, and what the motor does
with vibration off. `janus.wm.control` brings each panel that is not held back while Do Not Disturb is
on, and `tests/wm/test_alert.c` holds back the alerts. `tests/wm/test_preferences.c` has the page
in Settings.
