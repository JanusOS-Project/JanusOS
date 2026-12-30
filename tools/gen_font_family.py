#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/gen_font_family.py --out FAMILY.TXT [--coverage COVERAGE.TXT] DIR
#
# Describe the font family in DIR, a directory with a hand-written family.in and the .ttf files it
# names, as family.txt, the description the font catalog (gui/fonts/) reads on the watch, and
# optionally coverage.txt, the code points of each file, which only the build's font check reads.
# The build runs it for every family.in it puts on /sys (cmake/janus_sys.cmake): family.txt goes on
# /sys, coverage.txt stays in the build directory, and neither is written by hand nor kept in the
# tree. tools/check/fonts.py imports it to check coverage with the same code. Exits 2 with one
# line naming the file and the reason when it rejects the family.
#
# family.in, in the key = value format of the language packs:
#
#   family = Instrument Sans          the name people read
#   file.0 = InstrumentSans-w400.ttf  each file, numbered from 0
#   file.1 = InstrumentSans-w400-tnum.ttf
#   file.1.tnum = true                the file whose digits are tabular (default false)
#   scripts = Zsym                    an icon family: its files cover Zsym and nothing else
#
# For each file family.txt records its weight (OS/2 usWeightClass), tnum, the ISO 15924 scripts it
# covers and the vertical metrics TinyTTF lays lines out with (hhea ascender, descender, lineGap
# and head unitsPerEm): a few lines a file, whatever its number of glyphs, as the resource worker
# stages and parses it within the staging budget. A face finds its glyphs through cmap, so the
# exact code point ranges go to coverage.txt alone. Code points and metrics are read the way
# stb_truetype, which TinyTTF draws with, reads them; see cmap_ranges() and line_metrics().
#
# Only files TinyTTF can draw and staging can stream are accepted: static TrueType outlines (glyf
# and loca, no fvar, no CFF, not a .ttc collection) with a format 4 or 12 cmap, and, above
# STAGE_FONT_THRESHOLD, every layout table before glyf. Python's standard library only.

import argparse
import os
import struct
import sys

# The default of CONFIG_JANUS_STAGE_FONT_KB (gui/Kconfig, STAGE_FONT_THRESHOLD in
# gui/zephyr/preload.h): a file larger than this is staged as its tables before glyf, the outlines
# read on demand. A RAM image lowers it for its cut fonts, which
# tools/gen_font_subset.py checks are streamable itself.
STAGE_FONT_THRESHOLD = 384 * 1024
# stage_font_layout() in gui/zephyr/preload.c: what it reads of the table directory, and the
# tables that must precede glyf
STAGE_DIRECTORY_BYTES = 1024
STAGE_LAYOUT_TABLES = ('head', 'loca', 'cmap', 'hmtx', 'hhea', 'maxp')

WEIGHTS = range(100, 901)
FILES = 8  # files per family, FONTS_FILES in gui/fonts/fonts.h
TEXT_SCRIPTS = ('Latn', 'Grek', 'Cyrl', 'Hans', 'Hant', 'Jpan', 'Kore')
SYMBOL_SCRIPTS = ('Zsym',)
# A file covers a script when it maps at least 90% of the script's reference set
COVERAGE = 0.9


def _gb2312_level1():
    """The 3,755 level 1 hanzi of GB 2312 (rows 16 to 55), from Python's codec."""
    out = set()
    for hi in range(0xB0, 0xD8):
        for lo in range(0xA1, 0xFF):
            try:
                out.add(ord(bytes((hi, lo)).decode('gb2312')))
            except UnicodeDecodeError:
                pass
    return out


def _chars(text):
    return {ord(c) for c in text}


# The reference sets, one per text script:
#
#   Latn  A to Z and a to z
#   Grek  the 24 capital and 25 small letters of the basic alphabet, final sigma included
#   Cyrl  the 33 capital and 33 small letters of the Russian alphabet
#   Hans  the 3,755 level 1 hanzi of GB 2312
#   Hant  62 common traditional characters whose forms GB 2312 lacks
#   Jpan  the hiragana and katakana, and 49 common Japanese kanji forms GB 2312 lacks, so that
#         a Chinese font with kana does not count as Japanese
#   Kore  68 common Hangul syllables
REFERENCE = {
    'Latn': set(range(0x41, 0x5B)) | set(range(0x61, 0x7B)),
    'Grek': (set(range(0x391, 0x3AA)) - {0x3A2}) | set(range(0x3B1, 0x3CA)),
    'Cyrl': set(range(0x410, 0x450)) | {0x401, 0x451},
    'Hans': _gb2312_level1(),
    'Hant': _chars('這個們時會來說對國學過還發經與東長開門問間電話書見車馬鳥魚語讀寫聽愛買賣'
                   '親覺從頭體義應機關興實現點樂歡錢無雲氣廣場歲號區醫藥'),
    'Jpan': set(range(0x3041, 0x3094)) | set(range(0x30A1, 0x30F7)) |
            _chars('図駅様歳気広楽戦円売読済発県対帰転鉄薬経続総権観関闘黒検険験単収児両価伝'
                   '働込畑峠枠匂栃辻拡掲渋渓隣'),
    'Kore': _chars('가나다라마바사아자차카타파하고노도로모보소오조초코토포호구누두루무부수우주'
                   '추기니디리미비시이지치한국어은는을를에의요습했있없것들년월일분'),
}


class FontError(Exception):
    """A family or file the tool rejects; the message names the file."""


def _u16(b, o):
    return struct.unpack_from('>H', b, o)[0]


def _s16(b, o):
    return struct.unpack_from('>h', b, o)[0]


def _u32(b, o):
    return struct.unpack_from('>I', b, o)[0]


def table_directory(data):
    """{tag: (offset, length)} of an sfnt's tables."""
    if len(data) < 12:
        raise ValueError('shorter than an sfnt header')
    count = _u16(data, 4)
    if 12 + 16 * count > len(data):
        raise ValueError('table directory beyond the end of the file')
    out = {}
    for i in range(count):
        rec = 12 + 16 * i
        tag = data[rec:rec + 4].decode('latin-1')
        offset, length = _u32(data, rec + 8), _u32(data, rec + 12)
        if offset + length > len(data):
            raise ValueError('table %s beyond the end of the file' % tag.strip())
        out[tag] = (offset, length)
    return out


def stage_font_layout(data):
    """stage_font_layout() of gui/zephyr/preload.c on the file's first 1,024 bytes: whether glyf
    starts at or after 1,024 and head, loca, cmap, hmtx, hhea and maxp all start before it."""
    p = data[:STAGE_DIRECTORY_BYTES]
    n = len(p)

    def table(name):
        # table() there: 0 for a directory that does not fit what was read
        if n < 12 or _u16(p, 4) > (n - 12) // 16:
            return 0
        for i in range(_u16(p, 4)):
            t = 12 + 16 * i
            if p[t:t + 4] == name.encode('latin-1'):
                return _u32(p, t + 8)
        return 0

    end = table('glyf')
    if end < 1024:
        return False
    for name in STAGE_LAYOUT_TABLES:
        offset = table(name)
        if not offset or offset >= end:
            return False
    return True


def cmap_subtable(data, cmap):
    """The offset of the cmap subtable stb_truetype uses: stbtt_InitFont_internal() takes the
    last encoding record that is Microsoft Unicode BMP (3, 1) or full (3, 10), or any Unicode
    platform (0, *) one. None when there is none."""
    count = _u16(data, cmap + 2)
    chosen = None
    for i in range(count):
        rec = cmap + 4 + 8 * i
        platform, encoding = _u16(data, rec), _u16(data, rec + 2)
        if (platform == 3 and encoding in (1, 10)) or platform == 0:
            chosen = cmap + _u32(data, rec + 4)
    return chosen


def cmap_ranges(data, sub):
    """The code points a format 4 or 12 subtable maps to a glyph other than 0, as sorted
    (first, last) runs, each glyph computed as stbtt_FindGlyphIndex() does: for format 4 the
    code point plus idDelta (mod 65536) where idRangeOffset is 0, the glyphIdArray entry as it is
    otherwise; for format 12 startGlyphID plus the offset in the group."""
    fmt = _u16(data, sub)
    cps = set()
    if fmt == 4:
        seg = _u16(data, sub + 6) // 2
        ends, starts = sub + 14, sub + 16 + 2 * seg
        deltas, offsets = starts + 2 * seg, starts + 4 * seg
        for i in range(seg):
            first, last = _u16(data, starts + 2 * i), _u16(data, ends + 2 * i)
            delta, ro = _s16(data, deltas + 2 * i), _u16(data, offsets + 2 * i)
            for cp in range(first, last + 1):
                if ro == 0:
                    glyph = (cp + delta) & 0xFFFF
                else:
                    at = offsets + 2 * i + ro + 2 * (cp - first)
                    glyph = _u16(data, at) if at + 2 <= len(data) else 0
                if glyph:
                    cps.add(cp)
    elif fmt == 12:
        groups = _u32(data, sub + 12)
        for g in range(groups):
            rec = sub + 16 + 12 * g
            first, last, glyph = _u32(data, rec), _u32(data, rec + 4), _u32(data, rec + 8)
            if last > 0x10FFFF or first > last:
                raise ValueError('cmap format 12 group %d is not a range of code points' % g)
            lo = first + 1 if glyph == 0 else first
            cps.update(range(lo, last + 1))
    else:
        return None
    return runs(sorted(cps))


def runs(cps):
    """Sorted code points as (first, last) runs."""
    out = []
    for cp in cps:
        if out and out[-1][1] + 1 == cp:
            out[-1][1] = cp
        else:
            out.append([cp, cp])
    return [tuple(r) for r in out]


def scripts_of(ranges):
    """The text scripts whose reference set the ranges cover to at least 90%, in TEXT_SCRIPTS
    order."""
    out = []
    for s in TEXT_SCRIPTS:
        ref = REFERENCE[s]
        have = sum(1 for cp in ref if covers(ranges, cp))
        if have >= COVERAGE * len(ref):
            out.append(s)
    return out


def covers(ranges, cp):
    """Whether sorted (first, last) runs contain cp."""
    lo, hi = 0, len(ranges)
    while lo < hi:
        mid = (lo + hi) // 2
        if ranges[mid][1] < cp:
            lo = mid + 1
        else:
            hi = mid
    return lo < len(ranges) and ranges[lo][0] <= cp


def _f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def line_metrics(units_per_em, ascent, descent, line_gap, size):
    """(line_height, base_line) in pixels of a TinyTTF font of this size, exactly as
    lv_tiny_ttf_set_size() computes them (third_party/modules/lib/gui/lvgl/src/font/tiny_ttf/
    lv_tiny_ttf.c, lines 166 to 170, LVGL 9.6):

        dsc->scale = stbtt_ScaleForMappingEmToPixels(&dsc->info, font_size);
        stbtt_GetFontVMetrics(&dsc->info, &dsc->ascent, &dsc->descent, &line_gap);
        font->line_height = (int32_t)(dsc->scale * (dsc->ascent - dsc->descent + line_gap));
        font->base_line = (int32_t)(dsc->scale * (line_gap - dsc->descent));

    The scale is the float pixels / unitsPerEm and the products are float too. Each is rounded to
    single precision here as C does; a double holds every exact intermediate, so rounding it once
    gives the float result. The casts truncate toward zero."""
    scale = _f32(float(size) / float(units_per_em))
    height = _f32(scale * float(ascent - descent + line_gap))
    base = _f32(scale * float(line_gap - descent))
    return int(height), int(base)


class FileInfo:
    """What family.txt says of one file."""

    def __init__(self, name, weight, tnum, scripts, ranges, units_per_em, ascent, descent,
                 line_gap):
        self.name = name
        self.weight = weight
        self.tnum = tnum
        self.scripts = scripts
        self.ranges = ranges
        self.units_per_em = units_per_em
        self.ascent = ascent
        self.descent = descent
        self.line_gap = line_gap

    def metrics(self, size):
        return line_metrics(self.units_per_em, self.ascent, self.descent, self.line_gap, size)


def inspect(path, data=None):
    """FileInfo of one font file, name aside; FontError when the tool rejects it."""
    if data is None:
        with open(path, 'rb') as fp:
            data = fp.read()
    tag = data[:4]
    if tag == b'ttcf':
        raise FontError('%s: a font collection (.ttc); give each font as a file of its own'
                        % path)
    if tag == b'OTTO':
        raise FontError('%s: CFF outlines; TinyTTF draws TrueType (glyf) outlines only' % path)
    if tag not in (b'\x00\x01\x00\x00', b'true'):
        raise FontError('%s: not a TrueType font' % path)
    try:
        tables = table_directory(data)
    except ValueError as e:
        raise FontError('%s: %s' % (path, e)) from None
    if 'fvar' in tables:
        raise FontError('%s: a variable font (fvar); TinyTTF has no variations, so export each '
                        'weight as a static file' % path)
    if 'CFF ' in tables or 'CFF2' in tables:
        raise FontError('%s: CFF outlines; TinyTTF draws TrueType (glyf) outlines only' % path)
    if 'glyf' not in tables or 'loca' not in tables:
        raise FontError('%s: no glyf and loca tables; TinyTTF draws TrueType outlines only'
                        % path)
    for need in ('head', 'hhea', 'hmtx', 'maxp', 'cmap', 'OS/2'):
        if need not in tables:
            raise FontError('%s: no %s table' % (path, need))
    try:
        sub = cmap_subtable(data, tables['cmap'][0])
        ranges = None if sub is None else cmap_ranges(data, sub)
    except (ValueError, struct.error) as e:
        raise FontError('%s: %s' % (path, e)) from None
    if ranges is None:
        raise FontError('%s: no format 4 or 12 Unicode cmap where stb_truetype looks' % path)
    if not ranges:
        raise FontError('%s: its cmap maps no code point' % path)
    if len(data) > STAGE_FONT_THRESHOLD and not stage_font_layout(data):
        raise FontError('%s: %d bytes, over STAGE_FONT_THRESHOLD (%d), and not streamable: '
                        'head, loca, cmap, hmtx, hhea and maxp must all precede glyf, which must '
                        'start at 1024 or later (stage_font_layout())'
                        % (path, len(data), STAGE_FONT_THRESHOLD))
    head, hhea, os2 = tables['head'][0], tables['hhea'][0], tables['OS/2'][0]
    weight = _u16(data, os2 + 4)
    if weight not in WEIGHTS:
        raise FontError('%s: OS/2 usWeightClass %d is not 100 to 900' % (path, weight))
    upem = _u16(data, head + 18)
    if not 16 <= upem <= 16384:
        raise FontError('%s: head unitsPerEm %d is not 16 to 16384' % (path, upem))
    return FileInfo(os.path.basename(path), weight, False, scripts_of(ranges), ranges, upem,
                    _s16(data, hhea + 4), _s16(data, hhea + 6), _s16(data, hhea + 8))


def read_in(path):
    """(line, key, value) of each line of a key = value file, comments and blank lines left
    out; FontError for a line that is not key = value."""
    out = []
    with open(path, encoding='utf-8') as fp:
        for no, raw in enumerate(fp, 1):
            line = raw.strip()
            if not line or line.startswith('#'):
                continue
            key, eq, value = line.partition('=')
            if not eq or not key.strip():
                raise FontError('%s:%d: not key = value' % (path, no))
            out.append((no, key.strip(), value.strip()))
    return out


def read_family(folder):
    """(display name, [FileInfo]) of the family in folder, from its family.in and fonts."""
    src = os.path.join(folder, 'family.in')
    name, scripts, files, tnum, seen = None, None, {}, {}, set()
    for no, key, value in read_in(src):
        if key in seen:
            raise FontError('%s:%d: %s given twice' % (src, no, key))
        seen.add(key)
        parts = key.split('.')
        if key == 'family':
            name = value
        elif key == 'scripts':
            scripts = value.split()
            if not scripts or any(s not in SYMBOL_SCRIPTS for s in scripts):
                raise FontError('%s:%d: scripts may only name %s, for an icon family'
                                % (src, no, ' '.join(SYMBOL_SCRIPTS)))
        elif parts[0] == 'file' and len(parts) in (2, 3) and parts[1].isdigit():
            n = int(parts[1])
            if n >= FILES or str(n) != parts[1]:
                raise FontError('%s:%d: files are numbered 0 to %d' % (src, no, FILES - 1))
            if len(parts) == 2:
                if (value != os.path.basename(value) or not value.endswith('.ttf') or
                        value.startswith('.')):
                    raise FontError('%s:%d: %s is not a .ttf file next to family.in'
                                    % (src, no, value))
                if value in files.values():
                    raise FontError('%s:%d: %s given twice' % (src, no, value))
                files[n] = value
            elif parts[2] == 'tnum':
                if value not in ('true', 'false'):
                    raise FontError('%s:%d: %s is true or false' % (src, no, key))
                tnum[n] = (value == 'true', no)
            else:
                raise FontError('%s:%d: unknown key %s' % (src, no, key))
        else:
            raise FontError('%s:%d: unknown key %s' % (src, no, key))
    if not name:
        raise FontError('%s: no family name (family = ...)' % src)
    if not files:
        raise FontError('%s: no file (file.0 = ...)' % src)
    for n, (_, no) in tnum.items():
        if n not in files:
            raise FontError('%s:%d: file.%d.tnum for a file not given' % (src, no, n))
    infos, kinds = [], {}
    for n in sorted(files):
        info = inspect(os.path.join(folder, files[n]))
        info.tnum = tnum.get(n, (False, 0))[0]
        if scripts:
            info.scripts = list(scripts)
        kind = (info.weight, info.tnum)
        if kind in kinds:
            raise FontError('%s: %s and %s are both weight %d%s' % (
                src, kinds[kind], files[n], info.weight, ' tnum' if info.tnum else ''))
        kinds[kind] = files[n]
        infos.append(info)
    return name, infos


def format_ranges(ranges):
    return ', '.join('%04X' % a if a == b else '%04X-%04X' % (a, b) for a, b in ranges)


FAMILY_HEADER = ('# Generated by tools/gen_font_family.py from family.in and the fonts. '
                 'Do not edit.')
COVERAGE_HEADER = ('# Generated by tools/gen_font_family.py: the code points of each file, for '
                   'the build\'s font check. Not on /sys.')


def render(name, infos):
    """family.txt: nothing in it grows with the number of glyphs."""
    lines = [FAMILY_HEADER, 'family = %s' % name]
    for n, f in enumerate(infos):
        p = 'file.%d' % n
        lines += ['%s = %s' % (p, f.name),
                  '%s.weight = %d' % (p, f.weight),
                  '%s.tnum = %s' % (p, 'true' if f.tnum else 'false'),
                  '%s.scripts = %s' % (p, ' '.join(f.scripts)),
                  '%s.unitsPerEm = %d' % (p, f.units_per_em),
                  '%s.ascent = %d' % (p, f.ascent),
                  '%s.descent = %d' % (p, f.descent),
                  '%s.lineGap = %d' % (p, f.line_gap)]
    return '\n'.join(lines) + '\n'


def render_coverage(name, infos):
    """coverage.txt: each file's exact code point ranges."""
    lines = [COVERAGE_HEADER]
    for n, f in enumerate(infos):
        lines += ['file.%d = %s' % (n, f.name),
                  'file.%d.ranges = %s' % (n, format_ranges(f.ranges))]
    return '\n'.join(lines) + '\n'


def parse_ranges(text):
    """The (first, last) runs of a ranges value; ValueError if it is not one."""
    out = []
    for part in text.split(','):
        lo, _, hi = part.strip().partition('-')
        a, b = int(lo, 16), int(hi or lo, 16)
        if b < a or b > 0x10FFFF or (out and a <= out[-1][1]):
            raise ValueError('ranges not ascending and apart: %s' % part.strip())
        out.append((a, b))
    return out


def read_description(family_txt, coverage_txt):
    """(display name, [FileInfo]) from the texts of a family.txt and its coverage.txt, as the
    font check takes them back from the build or from render(); ValueError if they disagree."""
    name, props, ranges = None, {}, {}
    for line in family_txt.splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        key, _, value = (x.strip() for x in line.partition('='))
        if key == 'family':
            name = value
            continue
        parts = key.split('.')
        props.setdefault(int(parts[1]), {})[parts[2] if len(parts) == 3 else 'name'] = value
    for line in coverage_txt.splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        key, _, value = (x.strip() for x in line.partition('='))
        parts = key.split('.')
        if len(parts) == 3 and parts[2] == 'ranges':
            ranges[int(parts[1])] = parse_ranges(value)
        elif len(parts) == 2 and props.get(int(parts[1]), {}).get('name') != value:
            raise ValueError('coverage.txt names %s as file %s' % (value, parts[1]))
    if name is None or sorted(props) != sorted(ranges):
        raise ValueError('family.txt and coverage.txt describe different files')
    infos = []
    for n in sorted(props):
        p = props[n]
        infos.append(FileInfo(p['name'], int(p['weight']), p['tnum'] == 'true',
                              p['scripts'].split(), ranges[n], int(p['unitsPerEm']),
                              int(p['ascent']), int(p['descent']), int(p['lineGap'])))
    return name, infos


def describe(folder):
    """family.txt of the family in folder."""
    return render(*read_family(folder))


def _write(path, text):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\n') as fp:
        fp.write(text)
    os.replace(tmp, path)


def main():
    ap = argparse.ArgumentParser(description='Describe a font family as family.txt.')
    ap.add_argument('--out', required=True, help='the family.txt to write')
    ap.add_argument('--coverage', help='the coverage.txt to write, for the font check')
    ap.add_argument('folder', help='the directory of family.in and its fonts')
    args = ap.parse_args()
    try:
        name, infos = read_family(args.folder)
    except (FontError, OSError, UnicodeDecodeError) as e:
        print('gen_font_family: %s' % e, file=sys.stderr)
        return 2
    _write(args.out, render(name, infos))
    if args.coverage:
        _write(args.coverage, render_coverage(name, infos))
    return 0


if __name__ == '__main__':
    sys.exit(main())
