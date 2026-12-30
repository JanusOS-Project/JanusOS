#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/test_gen_font_subset.py
#
# Tests of tools/gen_font_subset.py on a tree of its own and synthetic fonts that fontTools
# builds here, in a directory under $TMPDIR removed after: the code points it collects from
# packs, face names, pages and a Repeat's items, the languages' list among them, and those it
# leaves out; the set it keeps besides; a family of two weights cut to them, compared with the originals glyph by glyph and
# table by table; the same bytes from runs with other hash seeds, and no file written again; the
# cuts it rejects (too small to stream, no family.in, a missing file, no fontTools); and the
# system's Chinese family cut to the system's text. tests/run.sh runs it. Prints a line for
# each test and exits 1 if any failed; fontTools missing fails them all (tools/setup.sh pins it).

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import gen_font_family as gen  # noqa: E402
import gen_font_subset as sub  # noqa: E402
import fonts  # noqa: E402  (tools/check/, where gen_font_subset.py looks for it)

try:
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.ttLib import TTFont
except ImportError as e:
    print('FAIL fontTools is not there (%s): run tools/setup.sh' % e)
    sys.exit(1)

TOOL = os.path.join(HERE, 'gen_font_subset.py')
ASCII = list(range(0x20, 0x7F))
HAN = list(range(0x4E00, 0x4E80))
# What the synthetic fonts map besides: kept out of the cut unless some text shows it
GREEK = list(range(0x3B1, 0x3CA))
EXTRA = [0x3001, 0x3002, 0xFF0C, 0x25A1, 0x2026, 0x2015]
# Bytes of head, hhea and OS/2 that a cut may change, as gen_font_subset.py says
GLYPH_SET = {'head': ((8, 12), (50, 52)), 'hhea': ((34, 36),), 'OS/2': ((64, 68),)}


def _name(cp):
    return 'u%04X' % cp


def ttf(path, cps, weight=400, order=True):
    """A TrueType font mapping cps, each glyph a polygon of its own and its own advance and side
    bearing, with OS/2 typo and win metrics apart from hhea's; order=False writes the tables in
    tag order."""
    names = ['.notdef'] + [_name(cp) for cp in cps]
    fb = FontBuilder(1000, isTTF=True)
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({cp: _name(cp) for cp in cps})
    glyphs, metrics = {}, {}
    for k, n in enumerate(names):
        pen = TTGlyphPen(None)
        pen.moveTo((40 + k % 7, -20 - k % 5))
        pen.lineTo((40 + k % 7, 600 + k % 11))
        pen.lineTo((300 + k % 13, 700))
        pen.lineTo((500 + k % 17, 10))
        pen.closePath()
        glyphs[n] = pen.glyph()
        metrics[n] = (520 + 3 * (k % 50), 40 + k % 7)
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=1160, descent=-288, lineGap=0)
    fb.setupNameTable({'familyName': 'Test Han', 'styleName': 'W%d' % weight,
                       'copyright': 'Test fixture', 'licenseDescription': 'Test licence'})
    fb.setupOS2(usWeightClass=weight, sTypoAscender=880, sTypoDescender=-120,
                sTypoLineGap=0, usWinAscent=1160, usWinDescent=288, xAvgCharWidth=901)
    fb.setupPost()
    fb.font.save(path, reorderTables=order)
    return path


def tree(root, *groups):
    """A tree of text at root: each group a {rel: text} of packs, pages or face files."""
    for files in groups:
        for rel, text in files.items():
            path = os.path.join(root, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w', encoding='utf-8') as fp:
                fp.write(text)
    return root


def family(folder, text, fonts):
    """A family directory: family.in with text, and each (name, maker) font made in it."""
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, 'family.in'), 'w', encoding='utf-8') as fp:
        fp.write(text)
    for name, make in fonts:
        make(os.path.join(folder, name))
    return folder


def run(*args, block_fonttools=False, hash_seed=None):
    """The tool's command line: (exit status, stdout, stderr). With hash_seed, Python runs with
    PYTHONHASHSEED set to it, which -I would leave out."""
    env = None
    if block_fonttools:
        code = ('import runpy, sys; sys.modules["fontTools"] = None; sys.argv = %r; '
                'runpy.run_path(%r, run_name="__main__")' % ([TOOL] + list(args), TOOL))
        cmd = [sys.executable, '-I', '-c', code]
    elif hash_seed is not None:
        cmd = [sys.executable, '-s', TOOL] + list(args)
        env = dict(os.environ, PYTHONHASHSEED=hash_seed)
    else:
        cmd = [sys.executable, '-I', TOOL] + list(args)
    p = subprocess.run(cmd, capture_output=True, text=True, env=env)
    return p.returncode, p.stdout, p.stderr


# A tree whose text shows U+4E00 to U+4E09, U+3001, U+3002 and U+FF0C, but neither Greek nor
# U+4E0A and later; lang.scripts, comments, template fields, references, a face's options, a
# pack of a language the system has not and emoji show nothing
TEXT = {
    'assets/lang/en.txt': 'lang.name = English\nlang.scripts = Latn\n# \u03b1 in a comment\n'
                          'weekday.0 = Sun\nago = {n|\u03b2} min\n',
    'assets/lang/zh.txt': 'lang.name = \u4e00\u4e01\nlang.scripts = Hans Latn\n'
                          'power.slide = \u4e02\u3001\u4e03\u3002\n'
                          'emoji = \U0001F44D\u200b\n',
}
PAGES = {
    'assets/system/p.xml': '<Page version="2"><!-- \u03b3 -->'
                           '<Label text="\u4e04&#xFF0C;"/><Label text="@power.slide"/>'
                           '<Label textStyle="title" text="{n}\u4e05"/></Page>\n',
    'apps/a/main.xml': '<Page version="2"><Label text="\u4e06"/></Page>\n',
}
FACES = {
    'assets/faces/f/face.txt': 'name = F\nname.zh = \u4e07\nauthor = A\n'
                               '[option.0]\nname = \u03b4\n',
    'assets/faces/f/face.xml': '<Page version="2"><Label text="\u4e08"/></Page>\n',
    'assets/faces/f/lang/zh.txt': 'face.x = \u4e09\n',
    'assets/faces/f/lang/de.txt': 'face.x = \u4e0a\n',
}
SHOWN = set(range(0x4E00, 0x4E0A)) | {0x3001, 0x3002, 0xFF0C} | set(ASCII) | set(sub.DRAWN)
# What the tool keeps whatever the text
KEPT = set(sub.kept_points())
# A Repeat whose rows take their text from the items of its source: U+4E2B only there
ITEM = 0x4E2B
REPEAT = {
    'apps/r/list.xml': '<Page version="2"><Repeat source="S:apps/r/items.tsv">'
                       '<Label text="{item.name}" data="{item.code}"/></Repeat></Page>\n',
    'apps/r/items.tsv': '# fields: code name\na\tA\nb\t\u4e2b\n',
}


def test_code_points(tmp):
    """What the system shows: pack values, face names, face packs in the system's languages
    and page literals; not lang.scripts, comments, template fields, references, a face's
    options, a pack of another language or emoji. What is wanted: that and the kept set."""
    root = tree(os.path.join(tmp, 'text'), TEXT, PAGES, FACES)
    want, inputs = sub.shown_points(root)
    if set(want) != SHOWN:
        return 'extra %s, missing %s' % (
            ['%04X' % c for c in sorted(set(want) - SHOWN)],
            ['%04X' % c for c in sorted(SHOWN - set(want))])
    if want[0x4E02] != 'assets/lang/zh.txt:3':
        return 'U+4E02 is from %s' % want[0x4E02]
    for rel in list(TEXT) + list(PAGES) + ['assets/faces/f/face.txt', 'assets/faces/f/face.xml',
                                           'assets/faces/f/lang/zh.txt']:
        if os.path.join(root, rel) not in inputs:
            return '%s is not among the inputs' % rel
    if os.path.join(root, 'assets/faces/f/lang/de.txt') in inputs:
        return 'a pack of a language the system has not is an input'
    for path in (TOOL, os.path.join(HERE, 'check', 'fonts.py'),
                 os.path.join(HERE, 'repeat_source.py'),
                 os.path.join(os.path.dirname(HERE), 'gui', 'loader', 'source', 'ui.h')):
        if path not in inputs:
            return '%s is not among the inputs' % path
    every, inputs, shown = sub.code_points(root)
    if set(every) != SHOWN | KEPT or shown != len(SHOWN):
        return 'code_points() wants %d, %d shown, not %d, %d' % (
            len(every), shown, len(SHOWN | KEPT), len(SHOWN))
    if every[0x4E00] != 'assets/lang/zh.txt:1' or not every[0x3000].startswith('kept'):
        return 'U+4E00 is from %s and U+3000 from %s' % (every[0x4E00], every[0x3000])
    return None


def test_repeat(tmp):
    """A Repeat's item shows its text where the template puts it: U+4E2B, in no other text, is
    wanted from the item's line, the source is an input, and the cut maps it."""
    if ITEM in KEPT:
        return 'U+%04X is kept anyway: choose another' % ITEM
    root = tree(os.path.join(tmp, 'repeat'), TEXT, PAGES, FACES, REPEAT)
    want, inputs = sub.shown_points(root)
    if want.get(ITEM) != 'apps/r/items.tsv:3':
        return 'U+%04X is from %s' % (ITEM, want.get(ITEM))
    if os.path.join(root, 'apps', 'r', 'items.tsv') not in inputs:
        return 'the source is not among the inputs'
    src = _han_family(os.path.join(tmp, 'han-repeat'))
    out = os.path.join(tmp, 'cut-repeat')
    rc, _, se = run('--out', out, '--root', root, src)
    if rc:
        return 'exit %d: %s' % (rc, se)
    if ITEM not in sub.mapped(_read(os.path.join(out, 'a.ttf'))):
        return 'the cut does not map U+%04X' % ITEM
    return None


def test_languages(tmp):
    """A Repeat of the languages' list, which is in no tree, shows each pack's lang.name, from its
    line there; the packs and the list's generator are inputs, the list is not."""
    root = tree(os.path.join(tmp, 'languages'), TEXT, {
        'apps/r/list.xml': '<Page version="2"><Repeat source="S:lang/index.txt">'
                           '<Label text="{item.code}: {item.name}"/></Repeat></Page>\n'})
    texts, files = fonts.shown_text(root)
    for text in (('assets/lang/en.txt', 1, 'en: English'),
                 ('assets/lang/zh.txt', 1, 'zh: \u4e00\u4e01')):
        if text not in texts:
            return '%s is not shown' % (text,)
    for rel in files:
        if not os.path.isfile(os.path.join(root, rel)):
            return '%s is read but not in the tree' % rel
    _, inputs = sub.shown_points(root)
    for path in ('gen_lang_index.py', 'kv.py'):
        if os.path.join(HERE, path) not in inputs:
            return '%s is not among the inputs' % path
    return None


def test_kept(tmp):
    """The kept set: both blocks whole, and 100 Han characters of GB 2312, each once, the most
    frequent first and simplified forms only."""
    for first, last in ((0x3000, 0x303F), (0xFF01, 0xFF5E)):
        if not set(range(first, last + 1)) <= KEPT:
            return 'U+%04X to U+%04X not kept' % (first, last)
    top = [ord(ch) for ch in sub.FREQUENT_HAN]
    if len(top) != 100 or len(set(top)) != len(top) or not set(top) <= KEPT:
        return '%d frequent Han, %d different, %d of them kept' % (
            len(top), len(set(top)), len(set(top) & KEPT))
    for cp in top:
        try:
            chr(cp).encode('gb2312')
        except UnicodeEncodeError:
            return 'U+%04X is not in GB 2312' % cp
    # The most frequent five, and the simplified form of a pair kept, not the traditional
    if top[:5] != [0x7684, 0x4E00, 0x4E86, 0x662F, 0x4E0D] or 0x8FD9 not in top or \
            0x9019 in top:
        return 'the most frequent are %s' % ' '.join('U+%04X' % c for c in top[:5])
    return None


def _masked(data, fields):
    out = bytearray(data)
    for a, b in fields:
        out[a:b] = bytes(b - a)
    return bytes(out)


def _table(data, tag):
    offset, length = gen.table_directory(data)[tag]
    return data[offset:offset + length]


def _read(path):
    with open(path, 'rb') as fp:
        return fp.read()


def _compare(whole_path, cut_path, shown):
    """None when the cut maps what of shown the whole file maps and no more, with the same
    outlines, horizontal metrics and names, and the same head, hhea and OS/2 but for the glyph
    set, and streams; else why not."""
    whole, cut = _read(whole_path), _read(cut_path)
    want = shown & sub.mapped(whole)
    if sub.mapped(cut) != want:
        return '%s maps %d code points, not %d' % (cut_path, len(sub.mapped(cut)), len(want))
    for tag, fields in GLYPH_SET.items():
        if _masked(_table(whole, tag), fields) != _masked(_table(cut, tag), fields):
            return '%s: %s differs' % (cut_path, tag)
    if not gen.stage_font_layout(cut):
        return '%s is not streamable' % cut_path
    fw, fc = TTFont(whole_path), TTFont(cut_path)
    cw, cc = fw.getBestCmap(), fc.getBestCmap()
    for cp in sorted(want):
        gw, gc = fw['glyf'][cw[cp]], fc['glyf'][cc[cp]]
        if gw.numberOfContours != gc.numberOfContours or (
                gw.numberOfContours > 0 and (
                    list(gw.coordinates) != list(gc.coordinates) or
                    list(gw.endPtsOfContours) != list(gc.endPtsOfContours))):
            return '%s: the outline of U+%04X differs' % (cut_path, cp)
        if fw['hmtx'][cw[cp]] != fc['hmtx'][cc[cp]]:
            return '%s: the metrics of U+%04X differ' % (cut_path, cp)
    if sorted(str(n) for n in fc['name'].names) != sorted(str(n) for n in fw['name'].names):
        return '%s: the names differ' % cut_path
    return None


def _han_family(folder):
    cps = ASCII + HAN + GREEK + EXTRA
    return family(folder, 'family = Test Han\nfile.0 = a.ttf\nfile.1 = b.ttf\n', [
        ('a.ttf', lambda p: ttf(p, cps, weight=400)),
        ('b.ttf', lambda p: ttf(p, cps, weight=600)),
    ])


def test_cut(tmp):
    """A family of two weights cut to the text and the kept set: each file maps the code points
    wanted that it has, U+2014 aside as it has none, with its outlines, metrics and tables;
    family.in is copied; tools/gen_font_family.py describes the cut as it describes the family,
    but for the scripts the cut covers too little of."""
    root = tree(os.path.join(tmp, 'text'), TEXT, PAGES, FACES)
    src = _han_family(os.path.join(tmp, 'han'))
    out = os.path.join(tmp, 'cut')
    rc, so, se = run('--out', out, '--root', root, src)
    if rc:
        return 'exit %d: %s' % (rc, se)
    import fontTools
    if 'a.ttf' not in so or 'fontTools %s' % fontTools.version not in so or \
            '%d code points wanted, %d the text shows and %d kept besides' % (
                len(SHOWN | KEPT), len(SHOWN), len(KEPT - SHOWN)) not in so:
        return 'summary %r' % so
    for name in ('a.ttf', 'b.ttf'):
        why = _compare(os.path.join(src, name), os.path.join(out, name), SHOWN | KEPT)
        if why:
            return why
    # The kept Han the font has, and none it has that is neither kept nor shown
    kept_han = {cp for cp in HAN if cp in KEPT and cp not in SHOWN}
    left = {cp for cp in HAN if cp not in KEPT | SHOWN}
    got = sub.mapped(_read(os.path.join(out, 'a.ttf')))
    if not kept_han or not left or not kept_han <= got or left & got:
        return 'the cut maps %d of the %d kept Han of the font and %d others' % (
            len(kept_han & got), len(kept_han), len(left & got))
    if _read(os.path.join(src, 'family.in')) != _read(os.path.join(out, 'family.in')):
        return 'family.in not copied'
    if sorted(os.listdir(out)) != ['a.ttf', 'b.ttf', 'family.in']:
        return 'the cut holds %s' % sorted(os.listdir(out))
    whole, cut = gen.read_family(src)[1], gen.read_family(out)[1]
    for w, c in zip(whole, cut):
        if (w.name, w.weight, w.tnum, w.units_per_em, w.ascent, w.descent, w.line_gap) != \
                (c.name, c.weight, c.tnum, c.units_per_em, c.ascent, c.descent, c.line_gap):
            return '%s is described otherwise when cut' % w.name
    if 0x2014 in sub.mapped(_read(os.path.join(out, 'a.ttf'))):
        return 'U+2014 mapped'
    return None


def test_reproducible(tmp):
    """The same bytes from runs with three hash seeds into three directories, depends included;
    a fourth run into the first writes nothing."""
    root = tree(os.path.join(tmp, 'text'), TEXT, PAGES, FACES, REPEAT)
    src = _han_family(os.path.join(tmp, 'han2'))
    outs = [os.path.join(tmp, name) for name in ('one', 'two', 'three')]
    for out, seed in zip(outs, ('0', '1', '4242')):
        rc, _, se = run('--out', out, '--root', root, '--depends', out + '.depends', src,
                        hash_seed=seed)
        if rc:
            return 'exit %d: %s' % (rc, se)
    one = outs[0]
    for two in outs[1:]:
        for name in ('a.ttf', 'b.ttf', 'family.in'):
            if _read(os.path.join(one, name)) != _read(os.path.join(two, name)):
                return '%s differs between two hash seeds' % name
        if _read(one + '.depends') != _read(two + '.depends'):
            return 'the depends differ between two hash seeds'
    stamp = os.path.join(one, 'a.ttf')
    os.utime(stamp, (1000000000, 1000000000))
    rc, _, se = run('--out', one, '--root', root, src)
    if rc:
        return 'exit %d: %s' % (rc, se)
    if os.stat(stamp).st_mtime != 1000000000:
        return 'an unchanged file was written again'
    return None


def test_depends(tmp):
    """--depends lists the files read, one a line, in order."""
    root = tree(os.path.join(tmp, 'text'), TEXT, PAGES, FACES)
    src = _han_family(os.path.join(tmp, 'han3'))
    deps = os.path.join(tmp, 'deps.txt')
    rc, _, se = run('--out', os.path.join(tmp, 'cut3'), '--root', root, '--depends', deps, src)
    if rc:
        return 'exit %d: %s' % (rc, se)
    with open(deps, encoding='utf-8') as fp:
        lines = fp.read().splitlines()
    if os.path.join(root, 'assets', 'lang', 'zh.txt') not in lines or lines != sorted(lines):
        return 'depends %r' % lines
    return None


def rejected(rc, err, *words):
    if rc != 2:
        return 'exit %d' % rc
    missing = [w for w in words if w not in err]
    return None if not missing else 'message %r lacks %r' % (err, missing)


def test_too_small(tmp):
    """A cut whose index ends before 1,024 bytes cannot be streamed: rejected."""
    root = tree(os.path.join(tmp, 'text'), TEXT, PAGES, FACES)
    src = family(os.path.join(tmp, 'small'), 'family = S\nfile.0 = s.ttf\n',
                 [('s.ttf', lambda p: ttf(p, list(range(0x30, 0x3A))))])
    rc, _, se = run('--out', os.path.join(tmp, 'small-cut'), '--root', root, src)
    return rejected(rc, se, 's.ttf', 'not streamable')


def test_rejects(tmp):
    """No family.in, a file family.in names that is not there, a file that is no font."""
    root = tree(os.path.join(tmp, 'text'), TEXT, PAGES, FACES)
    empty = os.path.join(tmp, 'empty')
    os.makedirs(empty)
    rc, _, se = run('--out', os.path.join(tmp, 'x'), '--root', root, empty)
    why = rejected(rc, se, 'family.in')
    if why:
        return 'no family.in: %s' % why
    gone = family(os.path.join(tmp, 'gone'), 'family = G\nfile.0 = gone.ttf\n', [])
    rc, _, se = run('--out', os.path.join(tmp, 'x'), '--root', root, gone)
    why = rejected(rc, se, 'gone.ttf', 'not a file')
    if why:
        return 'missing file: %s' % why

    def junk(p):
        with open(p, 'wb') as fp:
            fp.write(b'\0\1\0\0' + bytes(64))
    bad = family(os.path.join(tmp, 'bad'), 'family = B\nfile.0 = b.ttf\n', [('b.ttf', junk)])
    rc, _, se = run('--out', os.path.join(tmp, 'x'), '--root', root, bad)
    why = rejected(rc, se, 'b.ttf')
    if why:
        return 'not a font: %s' % why
    if os.path.exists(os.path.join(tmp, 'x')):
        return 'a rejected family left files'
    return None


def test_no_fonttools(tmp):
    """Without fontTools the tool says so and exits 2."""
    src = _han_family(os.path.join(tmp, 'han4'))
    rc, _, se = run('--out', os.path.join(tmp, 'y'), src, block_fonttools=True)
    return rejected(rc, se, 'fontTools is not there', 'tools/setup.sh')


def test_tree(tmp):
    """The system's Chinese family cut to the system's text and the kept set: every file maps
    each Han the text shows, keeps its metrics, names and outlines and streams."""
    root = os.path.dirname(HERE)
    src = os.path.join(root, 'assets', 'fonts', 'noto-sans-sc')
    out = os.path.join(tmp, 'noto')
    rc, so, se = run('--out', out, src)
    if rc:
        return 'exit %d: %s' % (rc, se)
    print('     %s' % so.strip())
    want, _, _ = sub.code_points(root)
    han = {cp for cp in want if 0x4E00 <= cp <= 0x9FFF}
    if not han:
        return 'the system shows no Han'
    for name in sorted(os.listdir(out)):
        if name.endswith('.ttf'):
            why = _compare(os.path.join(src, name), os.path.join(out, name), set(want))
            if why:
                return why
            if not han <= sub.mapped(_read(os.path.join(out, name))):
                return '%s lacks some Han the text shows' % name
    return None


TESTS = [test_code_points, test_repeat, test_languages, test_kept, test_cut, test_reproducible,
         test_depends, test_too_small, test_rejects, test_no_fonttools, test_tree]


def main():
    failed = 0
    tmp = tempfile.mkdtemp(prefix='gen-font-subset-')
    try:
        for t in TESTS:
            try:
                why = t(tmp)
            except Exception as e:  # a fixture that cannot be built fails its test
                why = '%s: %s' % (type(e).__name__, e)
            print('%s %s' % ('ok  ' if why is None else 'FAIL', t.__name__[5:]))
            if why is not None:
                print('  %s' % why)
                failed += 1
    finally:
        shutil.rmtree(tmp)
    print('%d of %d tests failed' % (failed, len(TESTS)))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
