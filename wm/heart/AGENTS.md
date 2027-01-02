# Heart rate

The heart rate's page is a system surface: a launcher destination without application code, there
only on a watch with the sensor (`only_with`).
Navigation calls `prepare` before a launch builds its page. The app manager calls `enter` when it
becomes the foreground and `leave` when the foreground moves away.

- Leave when to measure besides the page, what a reading is and the history to the health service.
  Bind the rate to `health/hr` in the page; do not copy it through the controller.
- Never let an old reading pass for one of now. Only `DC_HR_LIVE` has the heart beat and the rate
  white; any other state has the age of the rate beside it.
- Ask for the sensor in `enter`, again with each light while in front, and give it back in
  `leave`. Ask for nothing in `prepare`: that launch may be given up without `leave`.
- Hold the screen for the first reading of a visit alone, for 45 s at most, and give it back on
  every way out: a reading, a failure, the dark and `leave`.
- Keep the way from buckets to hours and to the limits of a chart in `rates.c`, without a clock, a
  topic or a lock, and add a case to its table for each rule. What holds for any history is in
  `wm/history/`, which Steps has as well.
- Publish in `prepare` all that the page binds, and follow nothing yet.
- Never read the history for each reading, and never show what was read of two histories.
- No reading goes into a log.
- Give each new entry `heart.*` in every system language pack. Look at the page in each language:
  the weekdays and the line under the rate have little room.

## Verification

Run `tests/wm/` (`test_rates.c`, `test_heart.c`, `test_registry.c`) and `tests/gui/`
(`test_heart.c`, the heart that beats). Look at the page in each state of the sensor and in both
languages.

Review [Heart rate](../../docs/architecture/heart-rate.md),
[Launcher destinations and system surfaces](../../docs/architecture/system-surfaces.md)
and the [repository instructions](../../AGENTS.md) when changing this contract.
