# System services

Services own system state independently of visible pages. Communicate through
typed data center topics. Keep presentation outside services.

- Put device access in a backend with private dependencies. Keep policy testable.
- Start each service after its prerequisites and bound any boot hold.
- Keep blocking work off shared dispatch paths. Handle late storage completion.
- Publish fixed identity once from `services_start()`, before the GUI starts.
  A fact the board cannot give is `DC_SYSTEM_UNKNOWN`, never an empty string.
- Measure `/user` only on the storage thread. `sto_kv_post()` never waits for
  a measurement, a write or room in the table.
- Keep data that grows in a log (`sto_log_*`), never in a setting. Append
  seldom and much at once: each append costs the flash a block's erase.
- Let nothing of Zephyr's write its settings to the flash itself. `CONFIG_JANUS_STORAGE_SETTINGS`
  turns its saves into posts. Have the storage thread load them, with `sto_settings_restore()`.
- Store what must outlive a restart from `svc_stopping()`, within its bound.
  It runs before every restart and power off that the system knows of. The link ends after all
  of it, for good: do nothing in there that needs a phone.
- Count steps into `health/activity.h` only. Today's total is the sum of its
  buckets, never a counter beside them.
- Leave to `wm/overlay/alert.c` whether and when the user hears of something. A service
  publishes an event, and knows nothing of a screen, a motor or Do Not Disturb.
- Look at what goes by the minute in `time/clock`, which wakes the watch anyway. Take the time
  that passed from the uptime: a minute may be late, missing or there twice.
- Check free text settings, such as the device name, as UTF-8 without control
  characters. A stored value that fails the check takes the default on load.

Keep coordinate conversion, sample timing and discontinuity handling in
the health adapters. Change the step filter through the [upstream patch
series](../docs/development/upstream-patches.md). Replay both independent
and interleaved streams with `tests/motion/` when updating a detector.
Keep whatever decides on movement in portable files of `health/`, which
[the host's build](../tools/replay/) takes along, and compare both with
[a replay](../docs/development/testing.md#replayed-movement).

When the heart rate's light is on is decided in `health/measure.c` and nowhere else, without a clock, a sensor
or a topic. A new reason for it, or against it, goes in there with its scene in `tests/services/test_measure.c`, and the
light is never on without one.

The rules of the reminder to get up are in `health/sit.c`, without a clock, a sensor or a topic.
`health/sitting.c` hands them what the motion stream has left. Neither may ask for samples, a
timer or a wake-up of its own.

Whether anything may disturb the user is `quiet/now`. Read it at that moment, and never
store or work it out a second time: the rules are [quiet/](quiet/AGENTS.md)'s.

Only the steps of a recognized walk count. `health/walk.c` decides that and is
JanusOS's own: change it directly, with the reason in how arms and feet move, and
[its description](../docs/architecture/services.md#steps) with it. Judge a change of its
numbers by recordings of people with marked steps, never by the made-up cases of
`tests/motion/test_steps.c`.

The [raise of the wrist](../docs/architecture/services.md#wrist-gestures) is a rule about how
arms move. Give each condition and number a reason there, not a recording it
fits. Add the movement it is for to `tests/motion/test_raise.c`, and see the case fail
without the condition. Only integers per sample. Judge rest by time stamps, as the
sensor pauses. Keep the promise that one answer follows each `WRIST_TURN`.

Ask for the heart rate's light through `health/heart_hw.h` alone. What a wearer's wrist gives never goes into a log, nor
onto the flash but for the history. A change to a recorded second (`health/pulse_row.c`) needs a new
`PULSE_ROW_FORMAT`, and its reader, `tools/webota/src/pulse-record.js`, with it.

`health/pulse.c` finds the [heart rate](../docs/architecture/heart-rate.md#the-pulse). Keep it pure: integers, no clock,
no topic, no sensor. Change a number in it only by recordings of people, as [its
description](../docs/development/pulse.md) says, on those that are for choosing and never on those of the report, and the
report with it. Give no rate and less confidence sooner than a wrong one.

`record/` is the only code that writes to the flash past the file system. Keep every write
behind `record_hw_check()` and inside the window that its overlay opens, and out of the check
build altogether. It never formats, marks or swaps, never erases what is not a recording's, and
never writes twice to a page. Test a change against [all chips it must leave
alone](../tests/motion_record/). The kinds in `health/outcome.h` are stored: a new one goes at the end.

## Verification

Run `tests/services/`. Include unavailable hardware, delayed settings, a
subscriber that disappears and state changes while the screen is blank.
Cover a missing device ID, the storage refresh window and an unattached
volume (`janus.services.user_later`), and with `janus.services.zephyr_settings*` what
Zephyr's own subsystems save.
The scenarios `janus.services.usage*` run the usage service over two restarts,
`janus.services.history` the history of steps.
Run `tests/quiet/` after a change to the rules of Do Not Disturb.
Run `tests/motion_record/` after a change to the recorder or to `trace/record.c`.
Run `tests/heart/`, `tests/heart_align/` and the CTest `qemu_pulse` after a change to the heart
rate's backend, to the collector or to the recorder of the light.
Run `tests/storage_log/` after a change to the logs. A change to their files
needs a new format number.

Review [Adding a service](../docs/guides/adding-a-service.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
