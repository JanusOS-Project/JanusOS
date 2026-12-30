# Noto Sans SC: how the files were made

The three files are static instances of the variable Noto Sans SC
(`NotoSansSC[wght].ttf`, OFL, on Google Fonts). Their name tables give the
upstream release: `Version 2.004-H2;hotconv 1.0.118;makeotfexe 2.5.65603`
(`2.004;ADBO;NotoSansSC-Thin;ADOBE`). A script made them that is not
in this tree. Its settings were these:

- **Axes**: `wght` 400, 500 or 600, one file each, with
  `fontTools.varLib.instancer`; `OS/2.usWeightClass` is the weight. The
  instancer left the name tables of the default instance (`Thin`) in every
  file.
- **Subset**: GB 2312 (every character Python's `gb2312` codec decodes from
  rows 0xA1–0xF7), U+0020–007E, U+3000–30FF (CJK punctuation and kana) and
  U+FF00–FFEF (full width forms), as far as the font has them; no layout
  features, no hinting, every name kept.
- **Dropped tables**: `GPOS`, `GSUB`, `BASE`, `vhea`, `vmtx`, `VORG`.
  stb_truetype applies every `GPOS` pair adjustment whatever its feature,
  and the vertical kerning would overlap characters in horizontal text.

The files are over `STAGE_FONT_THRESHOLD` and streamable: every layout table
precedes `glyf`, which starts at 91,668.

Regenerating them bit for bit has not been verified: it needs the same
upstream file and the same fontTools release, neither recorded. What can be
checked against the files in the tree:

| File | Weight | Glyphs | Code points | Ranges | Ranges sha256 (16) | File sha256 |
| --- | ---: | ---: | ---: | ---: | --- | --- |
| NotoSansSC-w400-gb2312.ttf | 400 | 7731 | 7731 | 3633 | `adcb005920ede6f1` | `1ebf8d4201651a5df87fc65d2d32ef8709015412fca24eedd9c2438d54cd6cab` |
| NotoSansSC-w500-gb2312.ttf | 500 | 7731 | 7731 | 3633 | `adcb005920ede6f1` | `25f24275bcaf093b160545a6a91c55c34e16000d6d18185d2e6bb911b65af3cc` |
| NotoSansSC-w600-gb2312.ttf | 600 | 7731 | 7731 | 3633 | `adcb005920ede6f1` | `47b6053b16b204f8805626116b9a368bd3533ae6df2f747db04fe37969c9ca83` |

"Ranges" are the `file.N.ranges` value `tools/gen_font_family.py` writes
into the build's `coverage.txt`; its sha256 is of that value as UTF-8. The subset has no
U+2014 (it has U+2015 instead), U+00B7 or U+2022; the next family in each
language's list covers them.
