# Now Playing

Now Playing is a system surface: a launcher destination without application code, and one the
sign on the watch face opens. The app manager calls `enter` when it becomes the foreground and
`leave` when the foreground moves away.

- Leave the phone to the companion. The surface reads `phone/music` and `phone/cover`, asks by
  `phone/music_ctl`, and says by `phone/music_follow` that somebody looks: in front and lit, never else.
- Bind the texts to `phone/music` in the page; do not copy them through the controller. `music/player`
  has only what the phone does not say: the position now, and what a press or a turn has changed already.
- Keep the position in `position.c`, a function of the phone's word and the uptime. Count nothing,
  and test each rule with a clock the test moves.
- Have one timer for the position, to the next whole second, and none in the dark, while the track
  stands or after `leave`. Publish only what differs.
- Publish in `prepare` what the page of a launch shows before `enter`, and start nothing there.
- Show a press at once and take it back when the phone refuses or does not follow. Send the last volume
  of a turn whatever ends the turn.
- Take the bytes of a cover for anything at all. Decode and draw them in `art.c`, which touches no object
  of LVGL's, on the thread of `cover.c`; hand over whole pictures and free them on the GUI thread.
- Give each new entry `music.*` in every system language pack. Look at the page in each language,
  with titles that are too long.

## Verification

Run `tests/wm/` (`test_music.c`, `test_visit.c`), `tests/gui/` for the decoder and the page's widgets,
and the `qemu_music` CTest. Look at its shots in both languages. On the watch, run the `music` step
table, which times the covers.

Review [Now Playing](../../docs/architecture/now-playing.md),
[Launcher destinations and system surfaces](../../docs/architecture/system-surfaces.md)
and the [repository instructions](../../AGENTS.md) when changing this contract.
