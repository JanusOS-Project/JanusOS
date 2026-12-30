# Material Symbols Rounded: how the file was made

`tools/gen_icon_font.py` makes `MaterialSymbolsRounded-janus.ttf` and
`icons.txt` here from `MaterialSymbolsRounded[FILL,GRAD,opsz,wght].ttf` of
google/material-design-icons (Apache-2.0) at commit
`10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7`. The file's name table gives the
upstream release: `Version 2.978` (`2.978;GOOG;MaterialSymbolsRounded-Regular`).

- **Axes**: `FILL` 1, `GRAD` 0, `opsz` 24, `wght` 500, with
  `fontTools.varLib.instancer`.
- **Subset**: the icons listed in the script, every private use code point
  of each; no layout features, every name kept.

```sh
tools/gen_icon_font.py "MaterialSymbolsRounded[FILL,GRAD,opsz,wght].ttf"
```

Bit for bit regeneration also depends on the fontTools release, which is not
recorded, and has not been verified. What can be checked against the file in
the tree:

| File | Weight | Glyphs | Code points | Ranges | Ranges sha256 (16) | File sha256 |
| --- | ---: | ---: | ---: | ---: | --- | --- |
| MaterialSymbolsRounded-janus.ttf | 500 | 159 | 241 | 176 | `5e1e7d51b07150f2` | `bce7115d7cf3a66a23beb961c9858834f7f9bbaf8fa491fc0d7d166a96b8a10d` |

"Ranges" are the `file.N.ranges` value `tools/gen_font_family.py` writes
into the build's `coverage.txt`; its sha256 is of that value as UTF-8. `family.in` gives the
family the script `Zsym`, so it is never part of a list of text fonts.
