# Do Not Disturb

Own whether anything may disturb the user, and the moments at which that changes. The
rules are in [the design](../../docs/architecture/quiet.md): change it first, or with the code.

- Keep `rules.c` pure: no clock, no storage, no log, no topic. It gets the state, the period and
  now, and has one function for each action and each change.
- Decide everything by the one rule, `on_at()`. An end or a beginning is where its answer
  changes, never worked out beside it.
- Keep a length of time apart from a moment on the wall's clock. Only the first moves when the
  clock is set. Turn a wall moment into one of the epoch as late as possible: the zone and summer
  time decide which that is.
- Change the state in `quiet.c` on the system work queue only. The query runs on its caller's
  thread and works on a copy.
- Have no timer, and never wake the watch: `time/clock` comes at every full minute, and all
  moments are at full minutes.
- Publish and store only what is different. Publish nothing until the stored state, the period
  and the time are all there.
- Leave texts to window management.

## Verification

Run `tests/quiet/`. Write a rule as a line of its table first, and see the line fail
without the code. The oracle there must stay ignorant: it knows the one rule and counts
minutes. Do not teach it a shortcut that `rules.c` has. After a change take the condition out again
and see a test fail. A random story that fails is printed as a line: put it into the table.
Run `tests/services/` for the service, its storage and a restart.

Review [Do Not Disturb](../../docs/architecture/quiet.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
