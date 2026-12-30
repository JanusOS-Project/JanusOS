#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/test_gen_font_family.py
#
# Tests of tools/gen_font_family.py on synthetic fonts that fontTools builds here, in a directory
# of their own under $TMPDIR removed after: one family for each kind of file the tool rejects (a
# variable font, CFF outlines, a .ttc collection, no glyf and loca, no format 4 or 12 cmap, a large
# file that is not streamable, a weight out of range), the mistakes of family.in, and accepted
# families whose family.txt and coverage.txt are compared line by line. tests/run.sh runs it.
# Prints a line for each test and exits 1 if any failed; fontTools missing fails them all
# (tools/setup.sh pins it).

import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import gen_font_family as gen  # noqa: E402

try:
    from fontTools.fontBuilder import FontBuilder
    from fontTools.pens.t2CharStringPen import T2CharStringPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.ttLib import TTCollection, TTFont, newTable
    from fontTools.ttLib.tables._c_m_a_p import CmapSubtable
except ImportError as e:
    print('FAIL fontTools is not there (%s): run tools/setup.sh' % e)
    sys.exit(1)

LATIN = list(range(0x30, 0x3A)) + list(range(0x41, 0x5B)) + list(range(0x61, 0x7B))


def _name(cp):
    return 'u%04X' % cp


def ttf(path, cps=LATIN, weight=400, upem=1000, ascent=800, descent=-200, gap=0, pad=0,
        streamable=True, variable=False):
    """A TrueType font mapping cps, each glyph a square; pad bytes of a private table after the
    outlines make it large; streamable=False writes the tables in tag order, glyf before head,
    hhea, hmtx, loca and maxp."""
    names = ['.notdef'] + [_name(cp) for cp in cps]
    fb = FontBuilder(upem, isTTF=True)
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({cp: _name(cp) for cp in cps})
    pen = TTGlyphPen(None)
    pen.moveTo((50, 0))
    pen.lineTo((50, 500))
    pen.lineTo((450, 500))
    pen.lineTo((450, 0))
    pen.closePath()
    glyph = pen.glyph()
    fb.setupGlyf({n: glyph for n in names})
    fb.setupHorizontalMetrics({n: (500, 50) for n in names})
    fb.setupHorizontalHeader(ascent=ascent, descent=descent, lineGap=gap)
    fb.setupNameTable({'familyName': 'Test Sans', 'styleName': 'Regular'})
    fb.setupOS2(usWeightClass=weight, sTypoAscender=ascent, sTypoDescender=descent)
    fb.setupPost()
    if variable:
        fb.setupFvar(axes=[('wght', 100, 400, 900, 'Weight')], instances=[])
    if pad:
        t = newTable('zpad')
        t.data = bytes(pad)
        fb.font['zpad'] = t
    fb.font.save(path, reorderTables=streamable)
    return path


def otf(path, cps=LATIN):
    """A font with CFF outlines."""
    names = ['.notdef'] + [_name(cp) for cp in cps]
    fb = FontBuilder(1000, isTTF=False)
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({cp: _name(cp) for cp in cps})
    strings = {}
    for n in names:
        pen = T2CharStringPen(500, None)
        pen.moveTo((50, 0))
        pen.lineTo((50, 500))
        pen.lineTo((450, 500))
        pen.closePath()
        strings[n] = pen.getCharString()
    fb.setupCFF('TestSans-Regular', {'FullName': 'Test Sans'}, strings, {})
    fb.setupHorizontalMetrics({n: (500, 50) for n in names})
    fb.setupHorizontalHeader(ascent=800, descent=-200)
    fb.setupNameTable({'familyName': 'Test Sans', 'styleName': 'Regular'})
    fb.setupOS2(usWeightClass=400)
    fb.setupPost()
    fb.save(path)
    return path


def family(folder, text, fonts):
    """A family directory: family.in with text, and each (name, maker) font made in it."""
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, 'family.in'), 'w', encoding='utf-8') as fp:
        fp.write(text)
    for name, make in fonts:
        make(os.path.join(folder, name))
    return folder


def one(name):
    return 'family = Test Sans\nfile.0 = %s\n' % name


def rejected(folder, *words):
    """None when describe() rejects the family with a message holding every word; else why
    not."""
    try:
        gen.describe(folder)
    except gen.FontError as e:
        msg = str(e)
        missing = [w for w in words if w not in msg]
        return None if not missing else 'message %r lacks %r' % (msg, missing)
    return 'accepted'


def test_variable(tmp):
    f = family(os.path.join(tmp, 'var'), one('a.ttf'), [('a.ttf', lambda p: ttf(p, variable=True))])
    return rejected(f, 'a.ttf', 'variable font (fvar)')


def test_cff(tmp):
    f = family(os.path.join(tmp, 'cff'), one('a.ttf'), [('a.ttf', otf)])
    return rejected(f, 'a.ttf', 'CFF outlines')


def test_ttc(tmp):
    def make(p):
        a, b = ttf(p + '.1.ttf'), ttf(p + '.2.ttf', weight=700)
        c = TTCollection()
        c.fonts = [TTFont(a), TTFont(b)]
        c.save(p)
    f = family(os.path.join(tmp, 'ttc'), one('a.ttf'), [('a.ttf', make)])
    return rejected(f, 'a.ttf', 'font collection (.ttc)')


def test_no_glyf(tmp):
    def make(p):
        ttf(p)
        font = TTFont(p, recalcBBoxes=False)
        del font['glyf']
        del font['loca']
        font.save(p)
    f = family(os.path.join(tmp, 'noglyf'), one('a.ttf'), [('a.ttf', make)])
    return rejected(f, 'a.ttf', 'no glyf and loca')


def test_cmap_format(tmp):
    def make(p):
        ttf(p, cps=list(range(0x41, 0x5B)))
        font = TTFont(p)
        sub = CmapSubtable.newSubtable(6)
        sub.platformID, sub.platEncID, sub.language = 3, 1, 0
        sub.cmap = {cp: _name(cp) for cp in range(0x41, 0x5B)}
        font['cmap'].tables = [sub]
        font.save(p)
    f = family(os.path.join(tmp, 'cmap6'), one('a.ttf'), [('a.ttf', make)])
    return rejected(f, 'a.ttf', 'no format 4 or 12')


# Enough glyphs that the tables before glyf pass 1,024 bytes, as stage_font_layout() wants
MANY = LATIN + list(range(0x4E00, 0x4F00))
PAD = gen.STAGE_FONT_THRESHOLD + 4096


def test_not_streamable(tmp):
    def make(p):
        ttf(p, cps=MANY, pad=PAD, streamable=False)
        with open(p, 'rb') as fp:
            data = fp.read()
        # The fixture itself: large, and glyf before the tables staging keeps
        assert len(data) > gen.STAGE_FONT_THRESHOLD and not gen.stage_font_layout(data)
    f = family(os.path.join(tmp, 'stream'), one('a.ttf'), [('a.ttf', make)])
    return rejected(f, 'a.ttf', 'not streamable', 'STAGE_FONT_THRESHOLD')


def test_streamable_large(tmp):
    """The control: the same large font, its tables in the recommended order, is accepted."""
    def make(p):
        ttf(p, cps=MANY, pad=PAD, streamable=True)
    f = family(os.path.join(tmp, 'large'), one('a.ttf'), [('a.ttf', make)])
    try:
        gen.describe(f)
    except gen.FontError as e:
        return 'rejected: %s' % e
    with open(os.path.join(f, 'a.ttf'), 'rb') as fp:
        data = fp.read()
    if not (len(data) > gen.STAGE_FONT_THRESHOLD and gen.stage_font_layout(data)):
        return 'the fixture is not a large streamable file'
    return None


def test_small_not_streamable(tmp):
    """Below the threshold the order of the tables does not matter: staging reads it whole."""
    f = family(os.path.join(tmp, 'small'), one('a.ttf'),
               [('a.ttf', lambda p: ttf(p, streamable=False))])
    try:
        gen.describe(f)
    except gen.FontError as e:
        return 'rejected: %s' % e
    return None


def test_weight_range(tmp):
    f = family(os.path.join(tmp, 'w'), one('a.ttf'), [('a.ttf', lambda p: ttf(p, weight=950))])
    return rejected(f, 'a.ttf', 'usWeightClass 950')


def test_family_in(tmp):
    """The mistakes of family.in, each with its line."""
    cases = [
        ('family = A\nfile.0 = a.ttf\ncolour = red\n', 'family.in:3: unknown key colour'),
        ('family = A\nfile.0 = a.ttf\nfile.1 = a.ttf\n', 'family.in:3: a.ttf given twice'),
        ('family = A\nfile.0 = a.ttf\nfile.8 = b.ttf\n', 'family.in:3: files are numbered'),
        ('family = A\nfile.0 = ../a.ttf\n', 'family.in:2: ../a.ttf is not a .ttf file'),
        ('family = A\nfile.0 = a.ttf\nfile.0.tnum = yes\n', 'family.in:3: file.0.tnum is true or'),
        ('family = A\nfile.0 = a.ttf\nfile.0.weight = 400\n', 'family.in:3: unknown key'),
        ('family = A\nfile.0 = a.ttf\nfile.1.tnum = true\n', 'family.in:3: file.1.tnum'),
        ('family = A\nfile.0 = a.ttf\nscripts = Latn\n', 'family.in:3: scripts may only name'),
        ('file.0 = a.ttf\n', 'no family name'),
        ('family = A\n', 'no file'),
        ('family = A\nfile.0 a.ttf\n', 'family.in:2: not key = value'),
        ('family = A\nfile.0 = a.ttf\nfile.1 = b.ttf\n', 'a.ttf and b.ttf are both weight 400'),
        ('family = A\nfile.0 = gone.ttf\n', 'gone.ttf'),
    ]
    for k, (text, want) in enumerate(cases):
        f = family(os.path.join(tmp, 'in%d' % k), text,
                   [('a.ttf', ttf), ('b.ttf', ttf)])
        try:
            gen.describe(f)
            return 'accepted %r' % text
        except gen.FontError as e:
            if want not in str(e):
                return '%r: %r lacks %r' % (text, str(e), want)
        except OSError as e:
            if want not in str(e):
                return '%r: %r lacks %r' % (text, str(e), want)
    return None


def _same(what, got, want):
    """None when the text got is the lines want and a final newline; else where they differ."""
    lines = got.split('\n')
    if lines[-1] != '':
        return '%s: no final newline' % what
    for k, (g, w) in enumerate(zip(lines[:-1], want)):
        if g != w:
            return '%s line %d: %r, wanted %r' % (what, k + 1, g, w)
    if len(lines) - 1 != len(want):
        return '%s: %d lines, wanted %d' % (what, len(lines) - 1, len(want))
    return None


def test_accepted(tmp):
    """A family of two files: family.txt and coverage.txt line by line, and the check's reading
    of them back."""
    greek = list(range(0x391, 0x3A2)) + list(range(0x3A3, 0x3AA)) + list(range(0x3B1, 0x3CA))
    text = ('# A comment\nfamily = Test Sans\nfile.0 = a.ttf\n'
            'file.1 = b.ttf\nfile.1.tnum = true\n')
    f = family(os.path.join(tmp, 'ok'), text, [
        ('a.ttf', lambda p: ttf(p, weight=500, upem=2048, ascent=1900, descent=-500, gap=67)),
        ('b.ttf', lambda p: ttf(p, cps=LATIN + greek + [0x20000], weight=600)),
    ])
    family_txt = [
        '# Generated by tools/gen_font_family.py from family.in and the fonts. Do not edit.',
        'family = Test Sans',
        'file.0 = a.ttf',
        'file.0.weight = 500',
        'file.0.tnum = false',
        'file.0.scripts = Latn',
        'file.0.unitsPerEm = 2048',
        'file.0.ascent = 1900',
        'file.0.descent = -500',
        'file.0.lineGap = 67',
        'file.1 = b.ttf',
        'file.1.weight = 600',
        'file.1.tnum = true',
        'file.1.scripts = Latn Grek',
        'file.1.unitsPerEm = 1000',
        'file.1.ascent = 800',
        'file.1.descent = -200',
        'file.1.lineGap = 0',
    ]
    coverage_txt = [
        '# Generated by tools/gen_font_family.py: the code points of each file, for the build\'s '
        'font check. Not on /sys.',
        'file.0 = a.ttf',
        'file.0.ranges = 0030-0039, 0041-005A, 0061-007A',
        'file.1 = b.ttf',
        # U+20000 needs a format 12 subtable, the (3, 10) record stb_truetype takes last
        'file.1.ranges = 0030-0039, 0041-005A, 0061-007A, 0391-03A1, 03A3-03A9, 03B1-03C9, '
        '20000',
    ]
    name, infos = gen.read_family(f)
    got_family, got_coverage = gen.render(name, infos), gen.render_coverage(name, infos)
    why = _same('family.txt', got_family, family_txt) or \
        _same('coverage.txt', got_coverage, coverage_txt)
    if why:
        return why
    if gen.describe(f) != got_family:
        return 'describe() is not render()'
    # What the font check reads back is what the fonts say
    back_name, back = gen.read_description(got_family, got_coverage)
    if back_name != name or [vars(x) for x in back] != [vars(x) for x in infos]:
        return 'read_description() does not give back the family'
    # The command line writes both, family.txt with no code point in it
    out, cov = os.path.join(tmp, 'out', 'family.txt'), os.path.join(tmp, 'cov', 'coverage.txt')
    p = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'gen_font_family.py'), '--out',
                        out, '--coverage', cov, f], capture_output=True, text=True)
    if p.returncode:
        return 'the command failed: %s' % p.stderr
    with open(out, encoding='utf-8') as a, open(cov, encoding='utf-8') as b:
        if a.read() != got_family or b.read() != got_coverage:
            return 'the command wrote other texts'
    if 'ranges' in got_family:
        return 'family.txt has ranges'
    return None


def test_icon_family(tmp):
    """scripts = Zsym replaces the scripts the code points would give."""
    f = family(os.path.join(tmp, 'icons'), 'family = Icons\nscripts = Zsym\nfile.0 = a.ttf\n',
               [('a.ttf', lambda p: ttf(p, cps=LATIN + list(range(0xE000, 0xE010))))])
    got = gen.describe(f)
    if 'file.0.scripts = Zsym\n' not in got:
        return 'scripts not Zsym:\n%s' % got
    return None


def _f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def test_line_metrics(tmp):
    """TinyTTF's line height and baseline: the design's numbers, and float arithmetic checked
    against numpy's float32 where numpy is there."""
    if gen.line_metrics(1000, 970, -250, 0, 24) != (29, 6):
        return 'Instrument Sans at 24 px: %r' % (gen.line_metrics(1000, 970, -250, 0, 24),)
    if gen.line_metrics(1000, 1160, -288, 0, 24) != (34, 6):
        return 'Noto Sans SC at 24 px: %r' % (gen.line_metrics(1000, 1160, -288, 0, 24),)
    try:
        import numpy as np
    except ImportError:
        return None
    for upem in (960, 1000, 1024, 2048, 2816):
        for asc, desc, gap in ((970, -250, 0), (1900, -500, 67), (1056, -96, 0), (2189, -600, 0)):
            for size in range(8, 160):
                s = np.float32(size) / np.float32(upem)
                h = int(s * np.float32(asc - desc + gap))
                b = int(s * np.float32(gap - desc))
                if gen.line_metrics(upem, asc, desc, gap, size) != (h, b):
                    return 'upem %d %d/%d/%d at %d: %r, numpy %r' % (
                        upem, asc, desc, gap, size,
                        gen.line_metrics(upem, asc, desc, gap, size), (h, b))
    return None


def test_tree(tmp):
    """The families in the tree are accepted, Noto Sans SC as a large streamable file, each
    family.txt under 1 KiB however many glyphs its fonts have."""
    fonts = os.path.join(os.path.dirname(HERE), 'assets', 'fonts')
    for name in sorted(os.listdir(fonts)):
        folder = os.path.join(fonts, name)
        if os.path.isfile(os.path.join(folder, 'family.in')):
            try:
                size = len(gen.describe(folder).encode('utf-8'))
            except gen.FontError as e:
                return str(e)
            print('     %s/family.txt: %d bytes' % (name, size))
            if size >= 1024:
                return '%s/family.txt is %d bytes' % (name, size)
    return None


TESTS = [test_variable, test_cff, test_ttc, test_no_glyf, test_cmap_format, test_not_streamable,
         test_streamable_large, test_small_not_streamable, test_weight_range, test_family_in,
         test_accepted, test_icon_family, test_line_metrics, test_tree]


def main():
    failed = 0
    tmp = tempfile.mkdtemp(prefix='gen-font-family-')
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
