# Steps

Steps is a system surface: a launcher destination without application code.
Navigation calls `prepare` before a launch builds its page. The app manager calls `enter` when it
becomes the foreground and `leave` when the foreground moves away.

- Leave counting, the goal and the history to the health service. Bind the count and the goal to
  `health/steps` in the page; do not copy them through the controller.
- Keep the way from buckets to hours and days in `buckets.c`, without a clock, a topic or a lock,
  and add a case to its table for each rule of the calendar. What holds for any history, the local
  day of a bucket and reading page by page, is in `wm/history/`, which the heart rate has as well.
- Put a bucket into the hour and the day of its own offset, never of the offset there is now.
- Publish in `prepare` all that the page binds, and follow nothing yet: the launch shows the page
  before `enter`, or is given up without `leave`.
- Read the history on `prepare` and `enter`, with a new quarter of an hour and with what can take
  steps away or move days. Never read it for each step, and never show what was read of two
  histories.
- Do nothing while the surface is not in front: no timer, and no subscription after `leave`.
- Tell the page by `state` whether there is no history, one without steps or one with some. Every
  part of the page that needs steps has a `When` for the other two.
- Give each new entry `steps.*` in every system language pack, a mark of the hours in both clocks.
  Look at the page in each language: the marks and the weekdays have little room.

## Verification

Run `tests/wm/` (`test_buckets.c`, `test_steps.c`) and the `qemu_steps` CTests with the comparisons
that follow it. Look at the frames in both languages. On the watch, run the `daily_pages` and
`daily_speed` step tables.

Review [Steps](../../docs/architecture/steps.md),
[Launcher destinations and system surfaces](../../docs/architecture/system-surfaces.md)
and the [repository instructions](../../AGENTS.md) when changing this contract.
