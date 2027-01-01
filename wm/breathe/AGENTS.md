# Breathe

Breathe is a [system surface](../../docs/architecture/system-surfaces.md): sessions of slow
breathing, with a flower on the screen and taps on the arm. Follow
[its design](../../docs/architecture/breathing.md).

- Work out what is shown and felt from the time since the start with `gui/breath.h`. Never count
  frames, breaths or pulses along the way.
- Leave the motion to the widget `Breath`, which needs the start of the session and its length
  alone. Publish `breathe/session` only as a word, a minute or a part of the page changes.
- Keep one timer for the next change, and none in the dark. The state is brought up to date as the
  screen lights, before the first frame. The kernel's timer for the last pulse is the one thing
  that runs in the dark, once a session. It touches neither LVGL nor the state.
- Send the rhythm as a whole at the start with `haptics/score`. Leaving, and End, send a score
  without pulses once the timer of the last pulse is gone. A session that is over by itself sends
  nothing more.
- Hold the display with `wm_display_watch()` from Start to the end, and let go on every way out.
- Keep one page, whose parts `session.state` switches: a session that is over in the dark cannot
  open another. Give both `Breath` elements the same `petal`, so that a session looks the same
  from either.

## Verification

Run `tests/wm/`: `test_breathe.c` moves the clock through whole sessions and looks at the topics,
the score, the display and the page. Run the `qemu_breathe` CTest for a session that goes dark
and lights again, one that is left and one that is over in the dark, and look at the pages it saves
in both languages; and `qemu_breathe_among` for what comes over a session, the last of the battery
and a restart. After a change to the picture run `tests/gui/` and compare the frames of a
whole breath in a build with `main/perf.conf` with the numbers in the design. On the watch run the
`daily_pages` step table, which times the taps, and `daily_speed`, which compares the frame rate
with the launcher's, and feel the taps.

Review the [repository instructions](../../AGENTS.md) when changing this contract.
