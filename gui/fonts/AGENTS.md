# Font catalog

Keep the catalog and resolver of [fonts and text](../../docs/architecture/text-fonts.md)
pure: no LVGL, no Zephyr, no file I/O. Callers pass `family.txt`,
`stack.txt`, `styles.txt` and the system packs as buffers, as the [page
reader](../loader/source/AGENTS.md) takes pages, and get an immutable,
revisioned catalog. The resource worker's reader, `gui/zephyr/font_catalog.c`,
is its only caller in the firmware: it reads the descriptions from the
volumes through Zephyr's file system, by the rules of the design's "Reading
the catalog on the resource worker", and links this directory privately.

- Allocate only through the caller's `fonts_memory`, keep no input buffer
  and bound every input by the limits in `fonts.h`. Change a limit there
  with its comment and the test that crosses it.
- Reject unknown keys and malformed values with the error, path and line.
  Never fall back silently: an unknown style or family is an error, and an
  invalid `/user` file is not replaced by the system's. Only a build without
  overrides (`resource_overrides()`) reads none of `/user`.
- Follow the design's rules exactly: the family list of a language, nearest
  weight with the lighter file on a tie, `tnum` files first, a family
  replaced as a whole, and a `Zsym` family never part of a text list.
- `tools/gen_font_family.py` writes `family.txt`; extend its keys, this
  parser and the generator's tests together.

## Verification

Run `tests/fonts/` (Twister): fixtures for every list, weight and failure,
allocation failure at every step, the system catalog on `/sys`, and the
reader on `/sys` and on a `/user` of the test's own. The
font coverage check (`tools/check/fonts.py`, the `font_coverage` CTest)
builds this library for the host; run `tools/check/test_check.py` after
changing it.

Review [Fonts and text](../../docs/architecture/text-fonts.md) and the
[repository instructions](../../AGENTS.md) when changing this contract.
