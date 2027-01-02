# Development tools

Keep setup, image generation, browser tooling and device operations separate.
Use pinned dependencies for reproducible outputs.

- Check the version of each production page during packaging, and that each `Repeat`'s source
  is in the image in the form the page reader takes (`repeat_source.py`). Leave widget
  validation to the Janus reader on the device.
- Validate malformed and incomplete input. Keep output ordering deterministic.
- Keep build and inspection paths independent of device programming.
- Keep checker rules, their tests and the corresponding development instructions aligned.
- Commit a generated source with its generator and pinned inputs under `tools/data/`, with
  their license and origin. The `generated` check runs the generator with `--check` and
  reports a file that does not match.
- Generate build outputs such as a font family's `family.txt` and `coverage.txt`
  (`gen_font_family.py`) or the list of the languages (`gen_lang_index.py`) at build time and
  keep them out of the tree. Put on `/sys` only what the firmware reads; data only a check needs
  stays in the build directory. Reject an input the firmware cannot use with its own message,
  and test each rejection on fixtures built at test time, not checked-in binaries.
- Keep one implementation of what the firmware and a check both decide: the `fonts` check
  builds `gui/fonts/` for the host (`check/fonts_tool.c`) instead of resolving in Python, and
  `repeat_source.py` builds the page reader's `gui/loader/source/repeat.c` (`repeat_tool.c`)
  instead of reading a `Repeat`'s source or expanding its items in Python. Both need a host C
  compiler and fail, saying so, without one.
- Compute the power diary's report in `webota/src/usage-report.js` alone: the page and
  `webota/usage.mjs` only show it. Keep every threshold there as a named constant at the top, with
  the reason for its value.
- Give the diary's times, counts and battery percentages for what they are. The watch cannot measure
  energy: never add a current or a share of the battery, nor weigh one consumer against another.
- Keep what is unknown unknown in that report. Name a cause only where the watch recorded one, say
  "not recorded by this version" for a missing column instead of 0, and tell two versions apart only
  under the same conditions and with enough records of both.
- Build the watch's own files for the host's replay of movement (`replay/`,
  `webota/src/replay-host.js`), with Zephyr's calls replaced by a few functions there. Never copy
  or rewrite a rule, the collector or what stands for the sensor. Keep recordings of people out of the
  tree: `webota/test/movement.mjs` makes movement up.
- Judge the pulse module by the watch's own file (`pulse/judge.py`), on recordings that stay out of the
  tree, and keep apart who it is tuned on and who it is reported on.
- Read the recorder's pages in `webota/src/motion-record.js` alone. Test it on pages that the watch's own
  packing has written (`replay/record_tool.c`), never on a second writer. So with the recorded light,
  `webota/src/pulse-record.js` and `replay/pulse_tool.c`.
- Read language packs and the other `key = value` files of the watch with `kv.py`, which reads
  them as `gui/text/kv.c` does.
- Keep Bumble out of the workspace's Python. `companion/phone.py` has the watch and the phone of the
  tests; put a dialogue of the protocol into the test that needs it, on `phone.py`'s classes, and
  what every one needs into `phone.py`. `tests/e2e/` stands on it too.
- Change the link's session in `link/session.py`, its vectors and
  [its document](../docs/architecture/link-session.md) together. Others write clients from those
  two alone. Keep `link/session.py` on the standard library and out of anything but tests.
- Send everything of the page over the link that `take()` in `webota/src/app.js` ends with. The session
  (`webota/src/session.js`) is below it: never ask above the link whether it is sealed, but to show it.
- Send a program without the gate nothing new. Make `webota/test/plain.json` again only in a change that is
  meant to. Give a new case of the page's at the stand-in watch both kinds of it (`webota/test/both.mjs`).
- Never let the page ask for a number by itself once one was shown.
- Keep what makes and checks a release in `release/`, with [its own instructions](release/AGENTS.md).
  It uses the browser tools' code to make and read packages instead of a second reader.
- Keep fontTools out of normal builds. Only a RAM image's font cut
  (`gen_font_subset.py`, `-DJANUS_RAM_IMAGE=ON`) runs it in a build; it takes the text from
  the `fonts` check's code, and its CTest recomputes what a cut must cover without it.

## Verification

Run checker self-tests for rule changes, `test_gen_font_family.py` for the font family
generator, `test_gen_font_subset.py` for the RAM image's font cut,
`tests/scripts/test_pulse.py` for the pulse module that `pulse/` builds,
`tests/scripts/test_mksys.py` for `mksys.py`, `repeat_source.py`, `repeat_tool.c` and
`gen_lang_index.py`, the CTests labelled `companion` for `companion/phone.py`, `release/test_release.py` for the
release scripts, and Node tests for browser changes.
Use isolated files and simulated peers for transfer or storage tools.

Review [Testing](../docs/development/testing.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
