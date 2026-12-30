# GUI infrastructure

The GUI thread owns live LVGL objects. Keep foreground decisions and app
lifetimes in WM. Keep filesystem access behind the resource adapter.

- Stage [Janus XML](../docs/architecture/ui-format.md) through the
  [page loader](loader/AGENTS.md). Construct widgets only from ready plans.
- Use public LVGL interfaces. Keep the pinned renderer exceptions in the
  [graphics pipeline](../docs/architecture/graphics.md) and test them with
  the `lvgl_boundaries` CTest. Do not include upstream implementation files.
- Separate staged bytes from object construction and release unused requests.
- Get TrueType fonts from the font manager (`loader/fonts.h`): one shared
  face per file, revision and size, and views for labels. Never set
  `fallback` or change a face's metrics. A font backing holds an entry
  lease on its staged file, never a request.
- Give every label's text to the text path (`gui/text/`): `gui_text_set()`,
  `gui_text_bind()` or the loader. Change a bound label with those, never
  with `lv_label_set_text()`. Keep `gui/text/unicode.h` free of LVGL and
  test it in `tests/text`. Break lines there, not in LVGL; leave text
  without CJK, Hangul or emoji to LVGL byte for byte.
- Regenerate `gui/text/emoji_table.c` with `tools/gen_emoji_table.py`;
  never edit it by hand.
- Keep the font catalog and resolver (`gui/fonts/`) pure, as the
  [font catalog](fonts/AGENTS.md) says; test it in `tests/fonts`.
- Create subjects through LVGL and delete page subjects with their owner.
  Attach the current and previous string buffers to the same subject.
  Use dedicated object setters to avoid runtime deprecation diagnostics.
- Give each interaction its own animation state and cancellation path.
- Use data center bindings for state. Remove listeners before destroying their targets.
- Budget temporary and retained memory separately. Keep a fallback for allocation failure.
- Key a cache of prepared work by every input it depends on, and bound it. Split work on
  this thread into steps of at most 8 ms and let them share a turn, as the
  [performance rules](../docs/architecture/performance.md#rules) say.

## Verification

Run `tests/gui/` and the relevant UI scripts. For crown targets, run
`test_crown.c`, `test_scroller.c` and `test_wheel.c` with turns shaped as the
port sends them: four phases a detent. Inspect first use, reversal,
replacement and teardown, including outstanding resources. For the text
path also run `tests/text/` and compare the main CTest screenshots with the
previous build.

Review [Graphics](../docs/architecture/graphics.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
