# Instrument Sans: how the files were made

The five files are static instances of the variable Instrument Sans
(`InstrumentSans[wdth,wght].ttf`, OFL, on Google Fonts). Their name tables
give the upstream release: `Version 1.000;gftools[0.9.28]`. A script made them that is not
in this tree. Its settings were these:

- **Axes**: `wdth` 100 and `wght` 400, 550 or 600, one file each, with
  `fontTools.varLib.instancer`. TinyTTF has no variation support, so 550
  is its own static file; its `OS/2.usWeightClass` is 550. The instancer
  left the name tables of the default instance (`Regular`) in every file.
- **Subset**: U+0020–007E, U+00A0–017F, U+2010–202F, U+2032–2033 and
  U+00D7, U+2026, U+20AC, U+2190–2193, U+2212, as far as the font has them;
  layout features `kern` only, `GSUB` dropped, no hinting, every name kept.
- **Tabular digits** (`-tnum`): before subsetting, the `cmap` entries of
  `0`–`9` (and `:`, `.`, `,` where `tnum` substitutes them) point at the
  glyphs the `tnum` feature substitutes, so the default digits are tabular.

Regenerating them bit for bit has not been verified: it needs the same
upstream file and the same fontTools release, neither recorded. What can be
checked against the files in the tree:

| File | Weight | Glyphs | Code points | Ranges | Ranges sha256 (16) | File sha256 |
| --- | ---: | ---: | ---: | ---: | --- | --- |
| InstrumentSans-w400.ttf | 400 | 313 | 294 | 31 | `022c206b78d874ae` | `a0f75ddb8f57082403f7467f653c1b53d7cce458f801feeaaaef4c6e41f83b22` |
| InstrumentSans-w550.ttf | 550 | 313 | 294 | 31 | `022c206b78d874ae` | `15e019255204a9e51623a19d9e27a801f625ac04f09d3f648250f5be47ec3d75` |
| InstrumentSans-w600.ttf | 600 | 313 | 294 | 31 | `022c206b78d874ae` | `19de0fc277d914304655ead007b912eb9c23ff284aa43cb96fa5db1c4ccf2875` |
| InstrumentSans-w400-tnum.ttf | 400 | 313 | 294 | 31 | `022c206b78d874ae` | `5af6e9ddafd8a85ae2682e85cbd2a9ac85e07c7ad868e981301329d6bdb9ab18` |
| InstrumentSans-w600-tnum.ttf | 600 | 313 | 294 | 31 | `022c206b78d874ae` | `1792ea0346a8a1e9bab7f9caa06619028f0386802a5152e293cc22fa7f99bd98` |

"Ranges" are the `file.N.ranges` value `tools/gen_font_family.py` writes
into the build's `coverage.txt`; its sha256 is of that value as UTF-8. All five map the
same code points: `0020-007E, 00A0-00A3, 00A5, 00A7-00AB, 00AE-00B0, 00B4,
00B6-00B8, 00BA-00BB, 00BF-0107, 010A-0113, 0116-011B, 011E-0123,
0126-0127, 012A-012B, 012E-0133, 0136-0137, 0139-013E, 0141-0148,
014A-014D, 0150-015B, 015E-0161, 0164-0165, 016A-017E, 2013-2014,
2018-201A, 201C-201E, 2022, 2026, 20AC, 2190-2193, 2212`.
