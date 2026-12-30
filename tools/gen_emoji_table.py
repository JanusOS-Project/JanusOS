#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/gen_emoji_table.py [--check] [--root DIR]
#
# Make gui/text/emoji_table.c, the table the text normalizer (gui/text/emoji.c) segments emoji
# sequences with, from Unicode's emoji-sequences.txt and emoji-zwj-sequences.txt (UTS #51) of
# one recorded version, kept in tools/data/unicode/emoji-<version>/. --check writes nothing and
# exits 1 if the file in the tree is not what the inputs make; tools/check/check.py runs it.
# --root takes the tree from another directory, as the check tool's tests do.
#
# Each RGI sequence gets an index; the normalizer turns it into U+F0000 + index. The order,
# stable within a version (gui/text/unicode.h):
#
#   basic emoji, by code point; the keycaps '#', '*', '0' to '9'; 676 slots for pairs of
#   regional indicators, 26 * first + second; each modifier base with the five skin tones in
#   order; the tag sequences, sorted; the ZWJ sequences, sorted with U+FE0F left out.
#
# Flags, keycaps, skin tones and tag sequences are matched by their structure, so they take
# no rows of their own beyond a bitmap of the RGI flags, the list of modifier bases and the tag
# letters. The script fails on input that breaks an assumption the table's encoding makes.

import argparse
import os
import sys

VERSION = '17.0'
DATA = os.path.join('tools', 'data', 'unicode', 'emoji-' + VERSION)
OUT = os.path.join('gui', 'text', 'emoji_table.c')
TOOL_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ZWJ = 0x200D
VS16 = 0xFE0F
KEYCAP = 0x20E3
RI_FIRST = 0x1F1E6
TONES = range(0x1F3FB, 0x1F400)
BLACK_FLAG = 0x1F3F4
TAG_END = 0xE007F
KEYCAP_BASES = [0x23, 0x2A] + list(range(0x30, 0x3A))


class InputError(Exception):
    pass


def parse(path):
    """(code points, type) of each data line of a UTS #51 file."""
    out = []
    with open(path, encoding='utf-8') as fp:
        for no, raw in enumerate(fp, 1):
            line = raw.split('#', 1)[0].strip()
            if not line:
                continue
            fields = [f.strip() for f in line.split(';')]
            if len(fields) < 2:
                raise InputError('%s:%d: no type field' % (path, no))
            cps = fields[0]
            if '..' in cps:
                lo, hi = (int(x, 16) for x in cps.split('..'))
                for cp in range(lo, hi + 1):
                    out.append(((cp,), fields[1]))
            else:
                out.append((tuple(int(x, 16) for x in cps.split()), fields[1]))
    return out


def unit(cp):
    """The 16 bit form of gui/text/unicode.h emoji_unit()."""
    if cp < 0xF000:
        return cp
    if 0x1F000 <= cp <= 0x1FFFF:
        return cp & 0xFFFF
    raise InputError('U+%04X has no 16 bit unit' % cp)


def build(root):
    """The table's parts from the two input files under root."""
    data = os.path.join(root, DATA)
    seqs = parse(os.path.join(data, 'emoji-sequences.txt'))
    zwjs = parse(os.path.join(data, 'emoji-zwj-sequences.txt'))

    ep, td, keycaps, flags, tags = set(), set(), [], set(), []
    tones = {}
    for cps, kind in seqs:
        if kind == 'Basic_Emoji':
            if len(cps) == 1:
                ep.add(cps[0])
            elif len(cps) == 2 and cps[1] == VS16:
                td.add(cps[0])
            else:
                raise InputError('basic emoji %s' % ' '.join('%04X' % c for c in cps))
        elif kind == 'Emoji_Keycap_Sequence':
            if len(cps) != 3 or cps[1:] != (VS16, KEYCAP):
                raise InputError('keycap %s' % ' '.join('%04X' % c for c in cps))
            keycaps.append(cps[0])
        elif kind == 'RGI_Emoji_Flag_Sequence':
            if len(cps) != 2 or any(not RI_FIRST <= c < RI_FIRST + 26 for c in cps):
                raise InputError('flag %s' % ' '.join('%04X' % c for c in cps))
            flags.add((cps[0] - RI_FIRST) * 26 + cps[1] - RI_FIRST)
        elif kind == 'RGI_Emoji_Modifier_Sequence':
            if len(cps) != 2 or cps[1] not in TONES:
                raise InputError('modifier %s' % ' '.join('%04X' % c for c in cps))
            tones.setdefault(cps[0], set()).add(cps[1])
        elif kind == 'RGI_Emoji_Tag_Sequence':
            if (cps[0] != BLACK_FLAG or cps[-1] != TAG_END or
                    any(not 0xE0020 <= c < TAG_END for c in cps[1:-1]) or len(cps) > 9):
                raise InputError('tag %s' % ' '.join('%04X' % c for c in cps))
            tags.append(''.join(chr(c - 0xE0000) for c in cps[1:-1]))
        else:
            raise InputError('unknown type %s' % kind)
    if ep & td:
        raise InputError('basic emoji both with and without U+FE0F')
    if sorted(keycaps) != KEYCAP_BASES:
        raise InputError('keycaps are not # * 0-9')
    for base, got in tones.items():
        if got != set(TONES):
            raise InputError('U+%04X lacks a skin tone' % base)
    bases = sorted(tones)
    for b in bases:
        unit(b)
    tags.sort()

    zwj = []
    for cps, kind in zwjs:
        if kind != 'RGI_Emoji_ZWJ_Sequence':
            raise InputError('unknown ZWJ type %s' % kind)
        s = [c for c in cps if c != VS16]
        # Components joined by ZWJ, each a code point and at most one skin tone
        comps, cur = [], []
        for c in s:
            if c == ZWJ:
                if not cur:
                    raise InputError('ZWJ without a component')
                comps.append(cur)
                cur = []
            elif c in TONES:
                if len(cur) != 1:
                    raise InputError('skin tone out of place')
                cur.append(c)
            else:
                if cur:
                    raise InputError('components not joined')
                cur = [c]
        if not cur or len(comps) < 1:
            raise InputError('ZWJ sequence of one component')
        comps.append(cur)
        zwj.append(tuple(c for comp in comps for c in comp))
    if len(set(zwj)) != len(zwj):
        raise InputError('two ZWJ sequences differ only in U+FE0F')
    zwj.sort()
    units = sorted({c for s in zwj for c in s}, key=unit)
    if len(units) > 256 or max(len(s) for s in zwj) > 255:
        raise InputError('ZWJ units do not fit a byte')
    for u in units:
        unit(u)

    # Runs of basic emoji of one kind, with their first index
    basic = sorted([(c, 0) for c in ep] + [(c, 1) for c in td])
    runs = []
    for i, (c, vs) in enumerate(basic):
        if runs and runs[-1][0] + runs[-1][1] == c and runs[-1][2] == vs and runs[-1][1] < 16383:
            runs[-1][1] += 1
        else:
            runs.append([c, 1, vs, i])
    for r in runs:
        if r[0] >= 1 << 17:
            raise InputError('U+%04X does not fit 17 bits' % r[0])

    t = {'basic': runs, 'basic_count': len(basic), 'flags': flags, 'bases': bases,
         'tags': tags, 'units': units, 'zwj': zwj}
    t['keycap_first'] = len(basic)
    t['flag_first'] = t['keycap_first'] + len(KEYCAP_BASES)
    t['modifier_first'] = t['flag_first'] + 26 * 26
    t['tag_first'] = t['modifier_first'] + 5 * len(bases)
    t['zwj_first'] = t['tag_first'] + len(tags)
    t['count'] = t['zwj_first'] + len(zwj)
    if t['count'] > 0xFFFE:
        raise InputError('more sequences than Supplementary Private Use Area-A holds')
    return t


def rows(items, per, fmt):
    """Lines of a C initializer, per items a line."""
    out = []
    for i in range(0, len(items), per):
        out.append('\t' + ' '.join(fmt % x + ',' for x in items[i:i + per]))
    return out


def render(t):
    """The C file."""
    index = {u: i for i, u in enumerate(t['units'])}
    stream, buckets = [], []
    for k, s in enumerate(t['zwj']):
        first = index[s[0]]
        if not buckets or buckets[-1][3] != first:
            buckets.append([len(stream), k, 0, first])
        buckets[-1][2] += 1
        stream.append(len(s))
        stream.extend(index[c] for c in s)
    if len(stream) > 0xFFFF:
        raise InputError('ZWJ sequences exceed 16 bit offsets')
    bitmap = [0] * ((26 * 26 + 7) // 8)
    for f in t['flags']:
        bitmap[f // 8] |= 1 << (f % 8)

    lines = [
        '// SPDX-License-Identifier: GPL-3.0-only',
        '/*',
        ' * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>',
        ' *',
        ' * The emoji sequences of Unicode %s (UTS #51), generated by tools/gen_emoji_table.py'
        % VERSION,
        ' * from %s/. Do not edit: run the script.' % DATA.replace(os.sep, '/'),
        ' * The encoding is described in gui/text/unicode.h.',
        ' */',
        '#include "text/unicode.h"',
        '',
        '/* clang-format off */',
        '',
        '/* %d runs of %d basic emoji: start << 15 | count << 1 | vs16 */'
        % (len(t['basic']), t['basic_count']),
        'static const uint32_t s_basic[] = {',
    ]
    lines += rows([r[0] << 15 | r[1] << 1 | r[2] for r in t['basic']], 6, '0x%08x')
    lines += ['};', '', 'static const uint16_t s_basic_index[] = {']
    lines += rows([r[3] for r in t['basic']], 10, '%d')
    lines += ['};', '', '/* %d RGI flags of 676 pairs */' % len(t['flags']),
              'static const uint8_t s_flags[] = {']
    lines += rows(bitmap, 12, '0x%02x')
    lines += ['};', '', 'static const uint16_t s_modifier_bases[] = {']
    lines += rows([unit(b) for b in t['bases']], 10, '0x%04x')
    lines += ['};', '', 'static const char s_tags[][8] = {']
    lines += rows(t['tags'], 4, '"%s"')
    lines += ['};', '', 'static const uint16_t s_zwj_units[] = {']
    lines += rows([unit(u) for u in t['units']], 10, '0x%04x')
    lines += ['};', '', '/* %d ZWJ sequences: a length, then indexes into s_zwj_units */'
              % len(t['zwj']), 'static const uint8_t s_zwj[] = {']
    lines += rows(stream, 16, '%d')
    lines += ['};', '', '/* offset, index, count, unit */',
              'static const struct emoji_zwj_bucket s_zwj_buckets[] = {']
    lines += ['\t{ %d, %d, %d, %d },' % tuple(b) for b in buckets]
    lines += [
        '};',
        '',
        'const struct emoji_table emoji_table = {',
        '\t.version = "%s",' % VERSION,
        '\t.basic = s_basic,',
        '\t.basic_index = s_basic_index,',
        '\t.basic_runs = %d,' % len(t['basic']),
        '\t.basic_count = %d,' % t['basic_count'],
        '\t.flags = s_flags,',
        '\t.modifier_bases = s_modifier_bases,',
        '\t.modifier_base_count = %d,' % len(t['bases']),
        '\t.tags = s_tags,',
        '\t.tag_count = %d,' % len(t['tags']),
        '\t.zwj_units = s_zwj_units,',
        '\t.zwj_unit_count = %d,' % len(t['units']),
        '\t.zwj = s_zwj,',
        '\t.zwj_buckets = s_zwj_buckets,',
        '\t.zwj_bucket_count = %d,' % len(buckets),
        '\t.zwj_count = %d,' % len(t['zwj']),
        '\t.keycap_first = %d,' % t['keycap_first'],
        '\t.flag_first = %d,' % t['flag_first'],
        '\t.modifier_first = %d,' % t['modifier_first'],
        '\t.tag_first = %d,' % t['tag_first'],
        '\t.zwj_first = %d,' % t['zwj_first'],
        '\t.count = %d,' % t['count'],
        '};',
        '',
        '/* clang-format on */',
    ]
    return '\n'.join(lines) + '\n'


def main():
    ap = argparse.ArgumentParser(description='Generate gui/text/emoji_table.c.')
    ap.add_argument('--check', action='store_true',
                    help='compare with the file in the tree instead of writing it')
    ap.add_argument('--root', default=TOOL_ROOT, help='the tree to read and write')
    args = ap.parse_args()

    try:
        text = render(build(args.root))
    except (InputError, OSError, ValueError) as e:
        print('gen_emoji_table: %s' % e, file=sys.stderr)
        return 2
    path = os.path.join(args.root, OUT)
    if args.check:
        try:
            with open(path, encoding='utf-8') as fp:
                old = fp.read()
        except OSError as e:
            print('gen_emoji_table: %s' % e, file=sys.stderr)
            return 1
        if old != text:
            print('gen_emoji_table: %s does not match %s; run tools/gen_emoji_table.py'
                  % (OUT, DATA), file=sys.stderr)
            return 1
        return 0
    with open(path, 'w', encoding='utf-8', newline='\n') as fp:
        fp.write(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
