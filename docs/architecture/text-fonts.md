# Fonts and text for every language

Status: stages A0 to A3 are implemented. System pages, watch faces,
applications and test pages are Janus XML version 2 and name text styles
and families; version 1, which named font files, is no longer read. The
work landed in four stages, A0 to A3, described at the end.

## Problem

Before stage A3, each `<Font>` entry in a Janus XML page (version 1) named
a `.ttf` file (`src`) and a pixel `size`. A sibling `<id>_fallback` entry
linked a second font (`gui/loader/plan.c`). The three system pages that
declared fonts (`battery.xml`, `face_picker.xml`, `power.xml`) named
fourteen font files, and the two watch faces named eleven more. Each page
handled languages its own way:

- `battery.xml` used `NotoSansSC-w500-gb2312.ttf` for all text because it is
  the one file covering both English and Chinese.
- `face_picker.xml` paired `InstrumentSans-w600.ttf` with a Noto Sans SC
  `_fallback` sibling.
- `power.xml` declared separate `small_zh` and `title_zh` fonts and
  duplicate `prompt_zh` and `back_zh` labels, and `wm/overlay/power.c` hid
  the unused pair by checking the language prefix in C.

English typography therefore varied between pages, and language policy
leaked into XML and C. The GB2312 subset of Noto Sans SC lacks most accented
Latin letters, Greek, Cyrillic, Hangul and traditional Han forms.
`settings/locale.language` already drove `gui/text/lang.c` to reload
language packs, but fonts ignored it.

Memory was the immediate failure. Adding a second font to a Settings page
failed staging with 91,669 bytes requested and 576,274 of the then 640 KB
(`CONFIG_JANUS_PRELOAD_KB`) budget in use. 91,669 bytes is exactly the
Noto Sans SC prefix before its `glyf` table (`cmap`, `hmtx`, `loca` and the
small tables) plus the terminator that `load()` in `gui/zephyr/preload.c`
reserves. Before stage A1, `load()` deduplicated files only within one
request, so every page that named the CJK font staged its own copy of that
index and of the outlines its text needed; stage A0 measured one copy per
page. The runtime side duplicates too: every page
`<Font>` creates its own TinyTTF instance with its own glyph, bitmap and
kerning caches in LVGL memory (`CONFIG_LV_MEM_SIZE`), plus a loader
pair-metrics cache. Two pages using the same file at the same size share
nothing. The two pools are separate, so both must be shared; fixing only
one leaves the other failure in place.

## Goals and scope

- Text in any supported language renders on every system page, face and
  app without page edits when a language is added.
- One copy of each font file's index and outlines, and one rasterizer and
  glyph cache per file and size, across the whole system.
- Pages describe text semantically (a text style), not by file.
- Line breaking follows the rules of the languages shown.
- Emoji are segmented correctly now and can be drawn in color later
  without touching pages or the text path.

Supported now: left-to-right scripts without complex shaping (Latin, Greek,
Cyrillic, Han, Kana, Hangul). Not supported now: right-to-left scripts
(Arabic, Hebrew), scripts that need OpenType shaping or dictionary line
breaking (Thai, Indic), and color emoji. The design keeps the place where
each of these would attach; see the last sections.

## Font families

Each family lives in `S:fonts/<family>/` with its files, its license and a
generated `family.txt` in the key-value format the language packs use:

```text
family = Instrument Sans
file.0 = InstrumentSans-w400.ttf
file.0.weight = 400
file.0.tnum = false
file.0.scripts = Latn
file.0.unitsPerEm = 1000
file.0.ascent = 1006
file.0.descent = -294
file.0.lineGap = 0
```

`family.txt` records the family name and, per file, the weight (100 to 900,
from `OS/2.usWeightClass`), whether it is the tabular-figures cut (`tnum`),
the ISO 15924 scripts it covers and the vertical metrics TinyTTF lays lines
out with. It stays under 1 KB whatever the number of glyphs, because the
resource worker stages and parses it within the staging budget. Each file's
exact codepoint ranges from `cmap` go to a separate `coverage.txt` in the
build directory, which only the build check reads; a face finds its glyphs
through `cmap` at run time. `tools/gen_font_family.py` generates both from a
hand-written `family.in` and the fonts at build time; neither is written by
hand or kept in the tree.

A family accepted by the tool must be:

- **Static TrueType outlines**: `glyf` and `loca`, a format 4 or 12 `cmap`.
  The tool rejects a variable font (`fvar`), CFF outlines and collections
  (`.ttc`). TinyTTF (stb_truetype) has no variation support, so a weight
  such as Instrument Sans 550 must be exported as its own static file.
- **Streamable**: for files above the staging threshold
  (`CONFIG_JANUS_STAGE_FONT_KB`, 384 KiB by default) the tables the
  index needs (`head`, `loca`, `cmap`, `hmtx`, `hhea`, `maxp`) precede `glyf`,
  so staging can keep the index and read outlines on demand
  (`stage_font_layout()` in `gui/zephyr/preload.c`).
- **Reproducible**: each family records the upstream release, the subset
  ranges and, for a variable source, the axis values used, in an export
  script where the file can be regenerated (`tools/gen_icon_font.py`) and
  otherwise in `export.md` with the counts and SHA-256 of the files.

All nine font files in the repository already satisfy the first two rules.

For a page owned by a watch face, search its own `faces/<name>/fonts/`
first. All pages then search `/user/fonts/` followed by `/sys/fonts/`. A
build that does not read [overrides](resources.md), as a release, searches
nothing of `/user`, here and in all that follows.
A family replaces the entire directory of the same name below it. Every
user family must carry a `family.txt` from the same tool. Pages refer to
styles and families, never to a font file.

## Script fallback

Scripts use ISO 15924 codes: `Latn`, `Grek`, `Cyrl`, `Hans`, `Hant`, `Jpan`
and `Kore` for text, `Zsym` for icons and `Zsye` for emoji. `S:fonts/stack.txt`
maps each script to a family and gives the default script order:

```text
default = Latn Hans Hant Jpan Kore Grek Cyrl
script.Latn = instrument-sans
script.Hans = noto-sans-sc
script.Zsym = material-symbols
```

Each language pack declares its script order (`lang.scripts = Latn` in
`en.txt`, `lang.scripts = Hans Latn` in `zh.txt`). The family list for
language L is the families of L's scripts in order, then the families of the
remaining default scripts, with duplicates removed and scripts without a
family skipped. Han variants are separate scripts, so Japanese and
Traditional Chinese select their own Han forms. Adding a language means
adding a pack, plus a family and a `stack.txt` line only if its script is
new. `Zsye` may appear in the default order and in `lang.scripts`; until an
emoji face exists it has no family and is skipped like any other such script.

| Language | Text families | Tabular-figure families |
| --- | --- | --- |
| `en` | Instrument Sans, Noto Sans SC | Instrument Sans tnum, Instrument Sans, Noto Sans SC |
| `zh` | Noto Sans SC, Instrument Sans | Instrument Sans tnum, Noto Sans SC, Instrument Sans |

For a `tnum` style each family's `tnum` file comes first, in list order, then
the normal list. Numerals therefore use Instrument Sans tabular figures in
both languages and do not shift as digits change.

### Weights

In each family the resolver picks the file whose weight is nearest to the
request, and the lighter file on a tie.

| Request | Instrument Sans (400/550/600) | Noto Sans SC (400/500/600) | Only 400/600 |
| --- | ---: | ---: | ---: |
| 400 | 400 | 400 | 400 |
| 500 | 550 | 500 | 400 |
| 550 | 550 | 500 | 600 |
| 600 | 600 | 600 | 600 |

CSS Fonts Level 4 matching was considered and rejected: for 500 it searches
below 500 before above, so Instrument Sans would resolve 500 to 400 and an
English `headline` would render Regular next to a Medium Chinese one.

## Text styles

`S:fonts/styles.txt` defines the type scale. A style has a weight, a size,
an optional minimum line height, letter spacing and the `tnum` feature, with
optional per-language overrides:

```text
body.weight = 400
body.size = 24
numeral.weight = 600
numeral.size = 26
numeral.tnum = true
```

A key prefixed with a language code (`zh.body.lineHeight`) overrides that
setting for one language; letter spacing is `letterSpacing`.

| Style | Weight | Size | Feature | Use |
| --- | ---: | ---: | --- | --- |
| `title` | 600 | 30 | | Screen and dialog titles |
| `headline` | 500 | 28 | | Settings list rows, prominent labels |
| `body` | 400 | 24 | | Body text, About value rows |
| `button` | 600 | 25 | | Buttons |
| `footnote` | 400 | 19 | | Secondary notes |
| `caption` | 400 | 16 | | Hints, compact labels |
| `numeral` | 600 | 26 | `tnum` | Status clock, inline numbers, values beside the one in an editable field |
| `numeralSmall` | 400 | 18 | `tnum` | Small numbers of an application; no system page has any |
| `numeralMedium` | 600 | 36 | `tnum` | Editable fields, readouts |
| `numeralLarge` | 600 | 52 | `tnum` | Large readouts |

No style sets `lineHeight` yet; one may be added when the check shows it
above the envelope of every language it applies to. Values are tuned by
editing this table only. A future system text-size
setting scales this layer only.

### Page markup

Pages name text by style, never by file:

- `textStyle="<style>"` on a `Style`, or on any element that takes `font`,
  gives the element the style's font list for the page's language, the
  style's letter spacing and its line spacing,
  `max(0, lineHeight - the view's line height)`. Both spacings are always
  set, 0 when the style has none, so text under a style never inherits
  spacing from a parent. A `letterSpacing` or `lineSpacing` on the same element or
  `Style` wins over the style's whatever the attribute order, as a padding
  side wins over `padding`. `textStyle` and `font` on one element conflict.
- `<Font id="hero" textStyle="numeralLarge" size="84"/>` is the style's
  font list at another size, at the style's own size without `size`.
  `<Font id="face_time" family="instrument-sans" weight="600" size="136"/>`
  puts one family first; `weight` defaults to 400 and `tnum="true"` takes
  its tabular figures. A `Font` has exactly one of `textStyle` and
  `family`, `weight` and `tnum` go with `family` only, and `size` is
  required with `family`. A `Font` is a font only: `font="hero"` sets the
  element's font, never a style's spacing.
- A `family` declaration for text still gets the language's family list
  appended, so a face's display typeface never leaves other languages
  blank. Icons use `family="material-symbols"`; a `Zsym` family never gets
  text families appended and is never part of a text list.
- The page reader checks the form of a name: a style is a lower case
  letter then letters and digits, a family lower case letters, digits and
  `-` not starting with `-`, each under `FONTS_NAME` bytes, as the
  catalog's own parser has them. Whether the catalog has the name is
  decided where the catalog is, on the resource worker: an unknown style or
  family fails the page with the declaration's line.
- The root of a page has `textStyle="body"` unless it sets `textStyle` or
  `font` itself, so text that names no style is `body` and never LVGL's
  built-in font, which covers Latin only. The build check assumes the same.
  A component included with `Use` gets no default and inherits from where
  it is used. The default sits below everything the root says: a `Style`
  the root names (one with `textStyle` included) and the root's own
  attributes win over it, as a style LVGL adds first loses to later ones
  and to local properties.
  The built-in Montserrat sizes stay available by name
  (`font="montserrat_16"`) for the recovery screen and pages that ask for
  them.

Removing `src` is incompatible with version 1 pages. The page version is
`2` ([Janus XML](ui-format.md)); the reader and the package tool accept
only `2`, and the reader rejects a version 1 override or user face with the
incompatible-version diagnostic, `expected Janus Page version 2`, and no
fallback to the underlying page. Every in-tree page migrated to version 2
before version 1 was removed, so the runtime and the migration were each
reviewed on their own.

## Runtime structure

### Shared staging

Every dependency a request stages, fonts, images and language packs, is one
entry per file and revision for the whole system instead of one copy per
request. A request that names a file already staged takes a reference to
it, and the index is read once. A request's own document and a promoted
font keep a private entry. The worker stages the outlines a request's text
needs into a private list using only the immutable index. When the GUI
thread first sees the request ready, it merges them into the entry's fixed
set, where each outline is pinned by the requests that need it. The set is
the union of the live requests' outlines. An outline is freed on the GUI
thread when its last pin goes, and the entry is freed by the worker when
its last request or lease goes. A font face holds an entry-only lease, so
an idle face keeps its file staged without keeping any request or slot
alive. A request that fails only for lack of staging budget is retried
after outlines that others have brought too are merged, or idle faces are
released. Requests keep their own document, language
and cancellation. The staging budget then holds each font index once (about
92 KB for Noto Sans SC) however many pages use it; see
[resources](resources.md) for the implementation.

### Font faces and font views

Two kinds of `lv_font_t` replace per-page fonts. Both live in a font
manager in `gui/` on the GUI thread.

- A **face** wraps one TinyTTF instance for one file, revision and size. It
  holds the glyph, bitmap and kerning caches and its natural metrics, and is
  shared by every view that uses that file at that size. Faces never get a
  `fallback` pointer and their metrics are never rewritten.
- A **view** is what a label uses. Its key is the ordered list of faces plus
  the style's line metrics. Its `fallback` is NULL. Its `get_glyph_dsc` asks
  each face in order and returns the first glyph found. It stores the index
  of the answering face in the top 8 bits of `gid.index` (TrueType glyph ids
  are 16 bits), and its `get_glyph_bitmap` and `release_glyph` forward to
  that face with the original index restored. This is needed because
  `lv_font_get_glyph_dsc()` sets `resolved_font` to the view, and TinyTTF's
  bitmap and release callbacks read `resolved_font->dsc`. The face that
  resolves a letter also receives the next letter for kerning, as LVGL's
  own chain does, so a next letter that face lacks kerns as zero.

LVGL's own `fallback` chain was considered and rejected: a font node has one
`fallback` pointer, so the same CJK file at the same size would need a
separate node, and a separate glyph cache, for each list it appears in (head
of the Chinese list, tail of the English list, inside the `tnum` list).

A view costs a small fixed structure and references its faces. Faces are
reference counted. An unreferenced face stays idle, up to
`CONFIG_JANUS_FONT_IDLE_FACES`, and the least recently used idle face is
destroyed first; idle faces of a replaced resource revision are destroyed
at once, and all idle faces are released when staging runs out of budget.
TinyTTF counts its cache in entries, not bytes, and a large CJK bitmap
costs far more than a Latin one, so each face's cache holds
`CONFIG_JANUS_FONT_FACE_CACHE_KB` divided by the square of its pixel size,
between 16 and `CONFIG_LV_TINY_TTF_CACHE_GLYPH_CNT` entries
(`lv_tiny_ttf_create_file_ex()`).

### Line metrics

LVGL lays out a label with the font it was given, here the view: line pitch,
line box and baseline come from the view's `line_height` and `base_line`,
and every glyph is placed on that baseline. A view takes the envelope of
its faces' natural metrics:
`ascent = max(line_height - base_line)`, `base_line = max(base_line)`,
`line_height = ascent + base_line`. A line keeps its height and baseline
when a fallback or `tnum` glyph appears, and Han glyphs are not clipped when
a Latin face comes first. At 24 px Instrument Sans alone is 29 px high and
Noto Sans SC 34 px, so `body` uses a 34 px box in both languages.

`lineHeight` in a style is a minimum. The manager sets
`LV_STYLE_TEXT_LINE_SPACE = max(0, lineHeight - view line_height)`. The
space is never negative, because `lv_text_get_size_attributes()` casts
`line_space` to `unsigned long` in its overflow check. The build check
reports a `lineHeight` below the envelope of any language it applies to.

### Resolution

Resolution from style to files has to happen on the resource worker, which
decides what to stage. A pure library in `gui/fonts/` (no LVGL, no Zephyr,
host-tested like `gui/loader/source/`) parses `family.txt`, `stack.txt`,
`styles.txt` and the active packs' `lang.scripts` into an immutable,
revisioned catalog. A page owned by a face resolves against a catalog
built from the face's sources over the system's. The resolver maps
(language, style or family/weight/size) to an ordered list of at most eight
files with their pixel sizes and a metrics request (minimum line height,
letter spacing and the envelope policy); the view computes the metrics from
its faces. The worker stages those files; the GUI thread turns the same
result into a view. A request records the catalog revision and language it
was resolved with; a change of either supersedes it through the existing
revision path, and the last complete view stays until its replacement is
ready.

After parsing a page the worker takes the catalog of the request's
revision with the system packs of the request's language and English; a
face's `face.xml` takes one with the face's own families first. It reads a
catalog only when it has not [kept](#keeping-the-catalog) it.
It resolves every declaration once, in document order: each `Font`, each
distinct `textStyle` value and, when the root names neither a text style
nor a font, the default `body`. A list has a kind: a `Font` list goes by
the `Font`'s id and a text style list by the style, so `<Font id="title">`
and `textStyle="title"` are two lists, and a `<Font id="body">` does not
stand in for the default. A page whose root names a built-in font and
nothing else resolves no list. Each file of each list is loaded as a
shared dependency of the request, so a font that cannot be staged fails
the page, and the page's and the packs' text is staged into those files as
before. A list keeps its files' paths, copied from the catalog, with its
size and metrics request (`struct stage_font_list` in
`gui/zephyr/preload.h`). The lists belong to the request, are immutable
once it is ready and are freed with it; the GUI reads them only through a
lease on the request's document (`stage_fonts()`), which keeps the
request. The lists hold copies, so no pointer into a catalog leaves the
worker. The catalog's revision is the resource revision, since every input
is a staged resource.

#### Keeping the catalog

Reading a catalog opens the description of every family on every volume.
On the watch that was most of the time between a tap on a row and the page
it opens. The worker therefore keeps the catalog it read last for the
system's pages and the one it read last for a face's: two at most, a few
kilobytes each, bounded by the limits in `gui/fonts/fonts.h`. A kept
catalog serves every page of its resource revision, language and face, and
is freed when a page needs another of its kind. Only the worker reads or
frees one. Whether `/user` has a font directory at all is looked up with
it: without one no file of a page's lists is asked for there.

While it is read, a catalog and its buffers are charged to the staging
budget and to the request, and a cancelled request keeps none of it. Once
kept it belongs to neither: `gui_preload_stats` reports it apart
(`catalog_bytes`) and counts the readings (`catalog_reads`). Tests assert
that opening a page again reads none.

A page built before a language change keeps its views until it is built
again. Every text list holds every text family, so it still draws the new
language, only in the old language's order and with its line metrics; a
page built after the change is staged and resolved in the new language
(`stage_document()` matches the language). How long that lasts depends on
who keeps the page:

- The home pages on the root's strip are never reopened, so the root
  [builds them again](window-management.md#the-strip-in-another-language).
- An open page, Settings' own among them, changes when it is next opened.
- The watch face changes when it is next put on in place of another, or
  after a restart. This shows only on a face that uses `textStyle`. A
  `family` declaration puts that family first in every language, and the
  system's faces declare all their text that way. The face picker stages
  the faces it shows as it opens, so they are in the language in use; the
  card of the face in use is built from the same component as the face and
  looks as the face does.

A view counts missing code points in `gui_font_stats` and logs the first
eight distinct ones. QEMU tests assert the count stays zero.

#### Reading the catalog on the resource worker

The private adapter in `gui/zephyr/` reads the descriptions for one
resource revision. The caller supplies the optional face ID, the staged
system language packs, a cancellation check and the staging allocator.
This keeps file I/O out of the pure resolver and lets a face use the
system's script order even when it has its own translations.

Use Zephyr directory and file operations here. The merged listing from
`sys_folders()` loses the mount that supplied a name, and ordinary `S:`
lookup can fall back one file at a time. For each family ID, select the
first directory in precedence order, checking `/user` before `/sys` within
the face as well. Read only its description. On the system image,
`family.txt` identifies a family among directories of loose assets.
On the user volume a family directory without its description is an error.
When staging a resolved path under `S:fonts/` or `S:faces/<name>/fonts/`,
the same directory rule applies to the font file. A missing member fails
the request.

The global files `fonts/stack.txt` and `fonts/styles.txt` each have their
own whole-file override. An absent optional directory or override permits
the next lookup. A malformed selection or a read error fails the load.

Bound the input by the catalog limits. Charge temporary buffers and the
catalog to the caller's allocator. Close files and directories on every
exit and copy a diagnostic's path and line before releasing the inputs.
The caller owns the immutable catalog on success. Paths returned by
`fonts_resolve()` live until `fonts_catalog_destroy()`, so a request must
copy its results before passing them to the GUI.

## Line breaking

LVGL breaks at spaces and `LV_TXT_BREAK_CHARS`, and treats U+4E00–9FFF,
Kana, U+3000–303F, full-width forms and a few CJK blocks as one-character
words (`lv_text_is_a_word()`), so it may break before or after any of them,
including before a closing mark. Before stage A2 only labels bound through
`gui_text_set()` corrected this, and only for closing marks.

Text in Janus uses one breaking rule for every wrapping label, applied by
inserting line breaks before LVGL lays the text out:

- A pure function in `gui/text/` implements the CJK subset of Unicode line
  breaking (UAX #14) with CSS `line-break: normal` semantics: closing
  punctuation, full stops and commas never start a line (`、。，．：；！？）」』】〕〉》”’` and their ASCII forms); opening brackets and quotes
  never end one (`（「『【〔〈《“‘`); `——` and `……` are not split; small
  Kana and the prolonged sound mark may start a line, as in `normal`.
- Han in CJK Extension A (U+3400–4DBF) and compatibility ideographs are
  treated like other Han, which LVGL's table misses.
- Hangul and Latin break at spaces; a word wider than the line is broken
  anywhere.
- Every label with wrapping takes this path: page literals, translations and
  bound values alike, recomputed when the width or text changes. The
  inserted line feeds are part of the label's text.
- Text with no CJK, Hangul or emoji is handed to LVGL unchanged, apart from
  removed default-ignorable code points, and LVGL breaks it as before.
- The first 640 bytes and 48 inserted breaks are laid out by these rules;
  LVGL wraps anything beyond that with its own rules.

Labels that only show ASCII digits, and the value over a `Picker`'s
caption, which is drawn as the roller draws its options, are set directly
and skip this path. The title of the watch face picker shows as a picture of
its label. It is taken once `gui_text_settled()` says that the outlines are
there, and those of all names are asked for as the picker is built.

Breaking stays in Janus rather than in a patched LVGL because LVGL offers no
hook for language rules and a patch would grow with every rule.

## Emoji

The repository fonts contain no emoji. TinyTTF draws only monochrome `glyf`
outlines, so color emoji fonts (`COLR`, `CBDT`, `sbix`) cannot be drawn by
it at all. An emoji is often several codepoints (a family is five, a flag
two, a skin tone adds one, a keycap three), and LVGL's glyph lookup sees one
letter and the next only, so it cannot recognize a sequence.

Now:

- The text normalizer in `gui/text/` segments text into emoji sequences with
  a table generated from Unicode's `emoji-sequences.txt` and
  `emoji-zwj-sequences.txt` (UTS #51). The table is data with a recorded
  Unicode version, regenerated when that version changes.
- Each recognized sequence becomes one private-use codepoint from a range
  reserved for emoji. Layout, width and line breaking then treat it as one
  character. Variation selectors, zero-width joiners outside a sequence and
  other default-ignorable codepoints, including U+200B, are removed; the
  list is in `gui/text/unicode.h`. An emoji with U+FE0E is still drawn as
  an emoji, because no system font has a text form for it.
- The private index is ordered by kind (basic emoji in code point order,
  keycaps, one slot per regional-indicator pair, modifier, tag and ZWJ
  sequences) and is stable within one Unicode emoji version. Pairs of
  regional indicators that are not a flag stay two characters.
- Until an emoji source exists the private codepoint renders as one
  placeholder (U+25A1, present in Noto Sans SC). Placeholders are counted
  separately from missing glyphs.

Later, color emoji attach without page or text-path changes:

- `Zsye` is mapped in `stack.txt` to an emoji image pack.
- A view may contain an image face that maps the private codepoints to
  images, using LVGL's image font (`LV_USE_IMGFONT`) or an equivalent face.
- A build tool converts an emoji set to images at the sizes the styles use.
  Apple's emoji artwork is proprietary; Noto Color Emoji (OFL) or Twemoji
  (CC BY 4.0) are the candidates. Storage is roughly 6–10 MB per size for
  about 3,800 sequences, to be checked against the `/sys` partition.

## Checks

A build-time check in `tools/check/` and CTest resolves every style for
every language of every pack (system and faces; applications have no packs
yet) and reports characters
without a glyph, page literals included, a `lang.scripts` entry without a
family, a script outside the supported set, and a `lineHeight` below the
envelope. A literal in a [`Repeat`](ui-format.md#repeated-rows) child that
refers to an item is checked with each item of the source, and a missing
character is reported at the item's line. A source the check cannot find
in the tree or the build, or one the reader rejects, is reported with the
reason, as is a reference to a field the source does not name. The list of
the languages, [`S:lang/index.txt`](resources.md#languages), is made from
the packs as the build makes it, and a language's name is checked in every
language at its pack's `lang.name`. Fonts are not subset per pack: names,
messages and other dynamic text need whole-script coverage. On-demand
outline staging already bounds RAM independently of how many glyphs a file
stores.

Installed firmware never carries a font cut to its text. Only a
[RAM image](../development/ram-image.md#the-volume) does: it brings every
system file along on a `/user` of 1 MiB in RAM, for a watch whose `/sys` is
older, foreign or missing, which has no room for the 6.7 MB of Noto Sans SC. `tools/gen_font_subset.py` cuts
each of its files to the code points the shipped text can show, collected
by this check's own code, and a fixed set besides (CJK punctuation, full
width forms and the 100 most frequent Han characters of GB 2312), keeping
the outlines and the vertical and horizontal metrics, so Chinese and the
line heights of every language match the whole family; the volume
carries the cut under the family's own ID, and lowers the staging
threshold so it is staged like the whole file. Other text shows missing
glyphs there.

## Native facilities considered

- **TinyTTF**: kept. It fits the footprint and the `S:` streaming, but has no
  shaping, variations or color.
- **LVGL `fallback` chain**: replaced by views, for the cache duplication
  described above.
- **`LV_USE_BIDI`, `LV_USE_ARABIC_PERSIAN_CHARS`**: partial reordering and
  presentation forms without real shaping; enabling them would ship broken
  Arabic. Not used until a shaper is pinned.
- **FreeType and HarfBuzz**: would add shaping and color bitmaps, at a large
  flash and RAM cost; HarfBuzz is not pinned. Revisit with RTL or complex
  scripts.
- **`LV_USE_IMGFONT`**: the intended base for color emoji.

## Failure behavior

- A script in the default order without a family is skipped.
- A script in a pack's `lang.scripts` without a family fails the build check
  and is logged and skipped at run time.
- A missing or invalid system catalog fails the page load with a diagnostic;
  the recovery screen keeps its built-in Montserrat.
- An invalid `/user` family, stack or style file is a load error with path
  and line, never silently replaced by the system file.
- A font that cannot be staged fails its page like any missing resource.

## Stages

Each stage is its own branch and can be merged or reverted alone. Pages kept
their markup until A3.

| Stage | Content | Done when |
| --- | --- | --- |
| A0 | Measure staged bytes per file and per request with two Settings pages present | The duplication above is confirmed or replaced by the measured cause |
| A1 | Shared staging across requests; faces and views; existing `src` and `_fallback` mapped onto views | Two Settings pages load without raising `CONFIG_JANUS_PRELOAD_KB`; one face per file and size system-wide; screenshots unchanged |
| A2 | Shared line breaking for all wrapping labels; emoji segmentation and placeholder | Chinese, mixed and emoji layout tests pass |
| A3 | Families, generated descriptions, stack, styles, page version 2, build check, migration of system pages and both faces, removal of version 1 | Every system page in `en` and `zh` without missing glyphs |

Documents to update as the stages land: [Janus XML](ui-format.md),
[resources](resources.md), [graphics](graphics.md),
[system assets](../../assets/AGENTS.md),
[adding a page](../guides/adding-a-page.md) and
[creating a watch face](../guides/creating-a-watchface.md).

## Verification

- A0: a QEMU test that opens two Settings-sized pages and records
  `gui_preload_stats` with a per-file breakdown.
- A1: staging the same file from two requests keeps one copy and the union of
  outlines; release order and cancellation; face sharing across views and
  pages; view forwarding of bitmap and release; kerning only within one face;
  eviction under the face budget; envelope metrics; screenshots unchanged.
- A2: break tests with Chinese punctuation at line starts and ends, `——` and
  `……`, Extension A Han, Hangul, mixed Latin; emoji sequences (ZWJ family,
  flag, skin tone, keycap) become one placeholder; ignorable codepoints
  removed.
- A3: host tests of the catalog and resolver (lists per language, weight
  table above, `tnum` order, face and `/user` precedence, every failure
  case); reader tests for version 2, `textStyle`, `family`, `weight` and
  rejected `src`; build check cases; QEMU screenshots of every system page
  in both languages with a zero missing-glyph count.
