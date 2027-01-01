# System assets

The resource image contains the files selected by `CMakeLists.txt`.
Application XML is collected separately under `apps/`.

- Package [Janus XML](../docs/architecture/ui-format.md) with the reader.
  Exercise root resource references and local actions on the target.
- Register every new font, language file, image and system page at its expected path.
- Lay a page out for screens of 410x494 and of 412x496: what is in the middle by `align`, what spans
  the screen in percent, never with the size of one of them
  ([how](../docs/architecture/ui-format.md#values-and-interactions)).
- Keep face metadata, XML, options and localized keys consistent.
- Check glyph coverage and fallback at watch resolution. Include only redistributable assets.
- Keep each font family in `fonts/<family>/`: its `.ttf` files, its licence, a hand-written
  `family.in` and an `export.md` that records where the files come from. Register `family.in`
  with the fonts; the build makes `family.txt` for `/sys` and the font check's `coverage.txt`
  from them (`tools/gen_font_family.py`). Never add either to the tree.
- Map scripts to families in `fonts/stack.txt` and tune the type scale only in
  `fonts/styles.txt`. Give each system pack its `lang.scripts`; a watch face's pack takes the
  system pack's scripts for its language and declares none.
- Give each system pack its `lang.name`, the name of the language in itself. The build lists the
  packs in `lang/index.txt` for `/sys` (`tools/gen_lang_index.py`). Never add that file.
- Keep every pack's text drawable: the `fonts` check (`tools/check/check.py`, the
  `font_coverage` CTest) resolves each style in each language and names a character no font
  of the list has.
- Give a text of a system page that is read or chosen 24 px at least, and a note 19 px, with a
  contrast of 4.5:1 at least. The `legible` check holds this over `system/`; a note is listed in
  `tools/check/legible.py` with the reason why it is no more than that.

## Verification

Rebuild the image. Inspect the packaged path and run face and page tests
with an absent override and with a valid replacement.

Review [Resources](../docs/architecture/resources.md) and the
[repository instructions](../AGENTS.md) when changing this contract.
