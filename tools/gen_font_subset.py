#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/gen_font_subset.py --out DIR [--root ROOT] [--depends FILE] FAMILY
#
# Cut the font family in FAMILY, a directory with a family.in and the .ttf files it names, down
# to the code points the system's own text can show and a fixed set kept besides, for the
# /user of a RAM image, a volume in RAM (main/ram_image.cmake, docs/development/ram-image.md, "The
# volume"), which has no room for the whole family. Installed firmware never carries a subset.
#
# DIR gets each file of family.in under its own name, cut to the code points of
#
#   - every text the tree at ROOT (this tool's repository by default) gives the system to show:
#     the values of the language packs, the faces' packs and names, the literals of the pages
#     and the text of each Repeat's items, collected by the font coverage check's own code
#     (shown_text() and Emoji.visible() in tools/check/fonts.py);
#   - U+0020 to U+007E, which numbers, times and names drawn at run time are made of;
#   - DRAWN, what the text path draws by itself;
#   - KEEP, kept whatever the text: the CJK Symbols and Punctuation block, the full width forms
#     of ASCII and FREQUENT_HAN, 100 Han characters most frequent in modern Chinese,
#
# as far as the file maps them, and a copy of family.in, so that tools/gen_font_family.py can
# describe DIR as it describes FAMILY. What the text shows is what the shipped strings need;
# the kept set gives text received at run time its punctuation and its commonest characters,
# and makes each cut file larger than any font staged whole by a margin that does not depend
# on the shipped text (CONFIG_JANUS_STAGE_FONT_KB in main/ram_image.conf). Each file
# keeps its glyph outlines, its name and post tables and its head, hhea, OS/2 and horizontal
# metrics, so that a line is as high as with the whole file; only the fields that describe the
# glyph set change (head checkSumAdjustment and indexToLocFormat, hhea numberOfHMetrics, OS/2
# usFirstCharIndex and usLastCharIndex). Its tables are in the recommended order, the index
# before glyf, so that staging can keep the index and read outlines on demand
# (stage_font_layout() in gui/zephyr/preload.c); a file that would not be is rejected. The
# output is the same bytes for the same inputs and fontTools release (tools/setup.sh pins it),
# and a file is only written when it changes.
#
# --depends writes the files the cut depends on, the texts, the data and the tools that read
# them, one a line, for the build to configure again when one changes. Prints one line with the
# fontTools release, the counts and the sizes; exits 2 with one line naming the reason when it
# cannot cut the family, fontTools missing included.

import argparse
import io
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, 'check'))

import gen_font_family as gen  # noqa: E402

TOOL_ROOT = os.path.dirname(HERE)
# Drawn by the text path itself, whatever the text: the box an emoji without a face is drawn as
# (EMOJI_BOX, gui/loader/fonts.c), the ellipsis and the dash line breaking keeps together in
# pairs (gui/text/linebreak.c), the dash being also the value of a fact that cannot be read
# (docs/architecture/device-info.md)
DRAWN = (0x25A1, 0x2026, 0x2014)
ASCII = range(0x20, 0x7F)
# Kept whatever the text: CJK Symbols and Punctuation (U+3000 to U+303F), the full width forms
# of ASCII (U+FF01 to U+FF5E) and FREQUENT_HAN
KEEP = ((0x3000, 0x303F), (0xFF01, 0xFF5E))
# The 100 Han characters of GB 2312 most frequent by Unicode 17.0's kHanyuPinlu counts, simplified
# forms, most frequent first; a fixed list on purpose, which nothing recomputes
FREQUENT_HAN = ('的一了是不我在有人这他们来个上地大著着就你到说和要'
                '里么子也去那得主会时出下国过为好以看可还生都学没起'
                '能多年小把天工家发动对用中又作同民自样想面成她义后'
                '经产十什道进现只儿点头种从甚些很然前见老事方分于开')


class SubsetError(Exception):
    """A family the tool cannot cut; the message names the file."""


def shown_points(root):
    """({code point: where from}, [files read]) of what the system can show from the tree at
    root: the text the font check reads, as a font must draw it (Emoji.visible()), the printable
    ASCII and DRAWN. The files read are the texts' and this tool's own inputs."""
    import fonts
    emoji = fonts.Emoji(fonts.TOOL_ROOT)
    texts, files = fonts.shown_text(root)
    want = {}
    for rel, no, text in texts:
        for cp in emoji.visible(text):
            want.setdefault(cp, '%s:%d' % (rel, no))
    for cp in ASCII:
        want.setdefault(cp, 'U+0020 to U+007E')
    for cp in DRAWN:
        want.setdefault(cp, 'drawn by the text path')
    data = os.path.join(fonts.TOOL_ROOT, fonts.gen_emoji_table.DATA)
    inputs = [os.path.join(root, rel) for rel in files]
    inputs += [os.path.join(data, 'emoji-sequences.txt'),
               os.path.join(data, 'emoji-zwj-sequences.txt'),
               os.path.join(fonts.TOOL_ROOT, 'gui', 'text', 'emoji.c')]
    # What reads a Repeat's source: tools/repeat_source.py builds the page reader's own
    # gui/loader/source/repeat.c with tools/repeat_tool.c, as cmake/janus_sys.cmake lists them
    inputs += [os.path.join(fonts.TOOL_ROOT, rel) for rel in (
        'tools/repeat_tool.c', 'gui/loader/source/repeat.c', 'gui/loader/source/grammar.h',
        'gui/loader/source/ui.h')]
    inputs += [os.path.abspath(m.__file__) for m in (gen, fonts, fonts.gen_emoji_table,
                                                       fonts.gen_lang_index, fonts.kv,
                                                       fonts.repeat_source)]
    inputs.append(os.path.abspath(__file__))
    return want, sorted(set(os.path.normpath(p) for p in inputs))


def kept_points():
    """{code point: why} of KEEP and FREQUENT_HAN, whatever the text."""
    want = {}
    for first, last in KEEP:
        for cp in range(first, last + 1):
            want.setdefault(cp, 'kept, U+%04X to U+%04X' % (first, last))
    for rank, ch in enumerate(FREQUENT_HAN, 1):
        want.setdefault(ord(ch), 'kept, frequent Han %d of %d' % (rank, len(FREQUENT_HAN)))
    return want


def code_points(root):
    """({code point: where from}, [files read], how many of them the text shows): shown_points()
    of root and kept_points(), a code point in both from where the text shows it."""
    shown, inputs = shown_points(root)
    return {**kept_points(), **shown}, inputs, len(shown)


def options():
    """The subsetter's options: every glyph of the code points, and of the layout features
    that reach them, with its outline unchanged; .notdef, names, glyph names and the metric
    tables as they are, no timestamp, bounds or ranges recomputed; the tables in the recommended
    order. The tables fontTools drops by default are the ones a cut invalidates (DSIG) or it
    cannot cut."""
    from fontTools import subset
    o = subset.Options()
    o.layout_features = ['*']
    o.name_IDs = ['*']
    o.name_languages = ['*']
    o.name_legacy = True
    o.notdef_glyph = True
    o.notdef_outline = True
    o.glyph_names = True
    o.legacy_kern = True
    o.prune_unicode_ranges = False
    o.prune_codepage_ranges = False
    o.recalc_bounds = False
    o.recalc_timestamp = False
    o.recalc_average_width = False
    o.recalc_max_context = False
    o.canonical_order = True
    return o


def cut(path, cps):
    """The bytes of the font at path cut to cps."""
    from fontTools import subset
    from fontTools.ttLib import TTFont
    font = TTFont(path, recalcBBoxes=False, recalcTimestamp=False)
    s = subset.Subsetter(options())
    s.populate(unicodes=sorted(cps))
    s.subset(font)
    out = io.BytesIO()
    font.save(out, reorderTables=True)
    font.close()
    return out.getvalue()


def mapped(data):
    """The code points data maps where stb_truetype looks (tools/gen_font_family.py)."""
    tables = gen.table_directory(data)
    sub = gen.cmap_subtable(data, tables['cmap'][0])
    ranges = gen.cmap_ranges(data, sub) if sub is not None else None
    if ranges is None:
        return None
    return {cp for a, b in ranges for cp in range(a, b + 1)}


def subset_family(folder, out_dir, want):
    """[(name, bytes, code points)] of each file of the family in folder cut to want, written to
    out_dir with family.in; SubsetError when a file cannot be."""
    src = os.path.join(folder, 'family.in')
    names = {}
    for no, key, value in gen.read_in(src):
        parts = key.split('.')
        if parts[0] == 'file' and len(parts) == 2:
            names[no] = value
    if not names:
        raise SubsetError('%s: no file (file.0 = ...)' % src)
    files = []
    for _, name in sorted(names.items()):
        path = os.path.join(folder, name)
        if name != os.path.basename(name) or not os.path.isfile(path):
            raise SubsetError('%s: %s is not a file next to family.in' % (src, name))
        with open(path, 'rb') as fp:
            whole = fp.read()
        try:
            have = mapped(whole)
        except (KeyError, ValueError) as e:
            raise SubsetError('%s: %s' % (path, e)) from None
        if have is None:
            raise SubsetError('%s: no format 4 or 12 Unicode cmap' % path)
        try:
            data = cut(path, set(want) & have)
        except Exception as e:  # fontTools raises its own and the standard exceptions
            raise SubsetError('%s: fontTools cannot cut it: %s' % (path, e)) from None
        got = mapped(data)
        lost = sorted(set(want) & have - (got or set()))
        if lost:
            raise SubsetError('%s: the cut lost U+%04X' % (path, lost[0]))
        if not gen.stage_font_layout(data):
            raise SubsetError('%s: the cut is not streamable: head, loca, cmap, hmtx, hhea and '
                              'maxp must precede glyf, which must start at 1024 or later '
                              '(stage_font_layout())' % path)
        files.append((name, data, len(got)))
    os.makedirs(out_dir, exist_ok=True)
    with open(src, 'rb') as fp:
        _write(os.path.join(out_dir, 'family.in'), fp.read())
    for name, data, _ in files:
        _write(os.path.join(out_dir, name), data)
    return files


def _write(path, data):
    """data to path, unless path holds it already: an unchanged output keeps its time."""
    try:
        with open(path, 'rb') as fp:
            if fp.read() == data:
                return
    except OSError:
        pass
    tmp = path + '.tmp'
    with open(tmp, 'wb') as fp:
        fp.write(data)
    os.replace(tmp, path)


def main():
    ap = argparse.ArgumentParser(description='Cut a font family to the text the system shows.')
    ap.add_argument('--out', required=True, help='the directory of the cut family')
    ap.add_argument('--root', default=TOOL_ROOT,
                    help='the tree whose text is shown (default: this repository)')
    ap.add_argument('--depends', help='where to write the files the cut was made from')
    ap.add_argument('folder', help='the directory of family.in and its fonts')
    args = ap.parse_args()
    try:
        import fontTools
        import fontTools.subset  # noqa: F401
    except ImportError as e:
        print('gen_font_subset: fontTools is not there (%s): run tools/setup.sh' % e,
              file=sys.stderr)
        return 2
    try:
        want, inputs, shown = code_points(args.root)
        files = subset_family(args.folder, args.out, want)
    except (SubsetError, gen.FontError, OSError, UnicodeDecodeError) as e:
        print('gen_font_subset: %s' % e, file=sys.stderr)
        return 2
    if args.depends:
        _write(args.depends, ''.join('%s\n' % p for p in inputs).encode('utf-8'))
    print('gen_font_subset: %s, fontTools %s: %d code points wanted, %d the text shows and %d '
          'kept besides; %s' % (
              os.path.basename(os.path.normpath(args.folder)), fontTools.version, len(want),
              shown, len(want) - shown,
              ', '.join('%s %d bytes, %d code points' % (n, len(d), c) for n, d, c in files)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
