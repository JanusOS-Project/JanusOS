#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: imported by rules.py for the fonts rule of check.py, which the main build's
# font_coverage CTest also runs; not run on its own.
#
# The font coverage check (docs/architecture/text-fonts.md, "Checks"). It resolves every text
# style for every language of every language pack, the system's and each watch face's, with the
# font catalog of gui/fonts/ itself, built for the host with its C compiler (fonts_tool.c), on
# the family descriptions tools/gen_font_family.py makes (family.txt, and the code points of
# coverage.txt, which stays off /sys), and reports:
#
#   - a character of a pack's text without a glyph in any font of a style's list, emoji
#     sequences (the RGI sequences of the A2 emoji data in tools/data/unicode/), default-
#     ignorable, private use and control code points aside;
#   - a script of a pack's lang.scripts without a family in stack.txt, or outside the supported
#     set, and any other failure of the catalog, with its file and line;
#   - a stack.txt family whose files do not cover the script it is given for;
#   - a style's lineHeight below the envelope of its fonts at its size, by TinyTTF's metrics;
#   - a font family the generator rejects;
#   - a page literal without a glyph in the fonts of its text style or family; in a Repeat's
#     child, a literal that refers to an item is checked with each item of the Repeat's source,
#     at the item's line, and one that cannot be, at the line that says why. The items of the
#     languages' list, lang/index.txt, are made from the packs as the build makes them
#     (tools/gen_lang_index.py) and checked at each pack's lang.name.
#
# A watch face's catalog is its own families (faces/<name>/fonts/<family>/family.in) over the
# system's; its packs take the system packs' lang.scripts. Each finding is (path, line, message)
# with the path from the root. With $JANUS_FONT_BUILD, a build directory, as the main build's
# font_coverage CTest sets it, the check reads the descriptions that build made instead of making
# its own, and reports a family.in the build did not describe.

import os
import re
import shutil
import subprocess
import sys
import tempfile
import xml.parsers.expat as expat

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL_ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(TOOL_ROOT, 'tools'))

import gen_emoji_table  # noqa: E402
import gen_font_family as gen  # noqa: E402
import gen_lang_index  # noqa: E402
import kv  # noqa: E402
import repeat_source  # noqa: E402

SYS_FONTS = 'assets/fonts'
SYS_PACKS = 'assets/lang'
FACES = 'assets/faces'
# Where pages are: the system's, apps', those of the tests' apps, and the faces' face.xml
PAGE_DIRS = ('assets/system', 'apps', 'tests/apps')
# The list of the system's languages, which the build makes from their packs
LANG_INDEX = 'S:lang/index.txt'
# The directory the catalog's paths start with, as S: has /sys
SYS_DIR = 'S:fonts'

TONES = range(0x1F3FB, 0x1F400)
RI = range(0x1F1E6, 0x1F200)
VS = (0xFE0E, 0xFE0F)
ZWJ = 0x200D
KEYCAP = 0x20E3
PRIVATE = ((0xE000, 0xF8FF), (0xF0000, 0xFFFFD), (0x100000, 0x10FFFD))


class Emoji:
    """The RGI emoji sequences of the A2 emoji data, matched as gui/text/emoji.c matches them,
    and the default-ignorable code points it removes (its s_ignorable table)."""

    def __init__(self, root):
        data = os.path.join(root, gen_emoji_table.DATA)
        seqs = gen_emoji_table.parse(os.path.join(data, 'emoji-sequences.txt'))
        zwjs = gen_emoji_table.parse(os.path.join(data, 'emoji-zwj-sequences.txt'))
        self.basic, self.text_default, self.keycaps, self.flags = set(), set(), set(), set()
        self.bases, self.zwj = set(), set()
        for cps, kind in seqs:
            if kind == 'Basic_Emoji' and len(cps) == 1:
                self.basic.add(cps[0])
            elif kind == 'Basic_Emoji':
                self.text_default.add(cps[0])
            elif kind == 'Emoji_Keycap_Sequence':
                self.keycaps.add(cps[0])
            elif kind == 'RGI_Emoji_Flag_Sequence':
                self.flags.add(tuple(cps))
            elif kind == 'RGI_Emoji_Modifier_Sequence':
                self.bases.add(cps[0])
        for cps, _ in zwjs:
            self.zwj.add(tuple(c for c in cps if c not in VS))
        self.longest = max(len(s) for s in self.zwj)
        with open(os.path.join(root, 'gui', 'text', 'emoji.c'), encoding='utf-8') as fp:
            table = fp.read().split('s_ignorable[] = {', 1)[1].split('};', 1)[0]
        self.ignorable = [(int(a, 16), int(b, 16)) for a, b in
                          re.findall(r'\{\s*0x([0-9A-Fa-f]+),\s*0x([0-9A-Fa-f]+)\s*\}', table)]

    def _ignored(self, cp):
        return (cp < 0x20 or 0x7F <= cp < 0xA0 or
                any(a <= cp <= b for a, b in self.ignorable) or
                any(a <= cp <= b for a, b in PRIVATE))

    def visible(self, text):
        """The code points of text a font must draw: emoji sequences, default-ignorable,
        private use and control code points left out."""
        cps = [ord(c) for c in text]
        out, i = [], 0
        while i < len(cps):
            end = self._match(cps, i)
            if end:
                i = end
                continue
            if not self._ignored(cps[i]):
                out.append(cps[i])
            i += 1
        return out

    def _skip_vs(self, cps, i):
        while i < len(cps) and cps[i] in VS:
            i += 1
        return i

    def _match(self, cps, i):
        """The end of the emoji sequence at i, longest first, or 0."""
        c = cps[i]
        # ZWJ sequences, variation selectors between their parts skipped
        seq, ends, j = [], [], i
        while j < len(cps) and len(seq) < self.longest:
            j = self._skip_vs(cps, j)
            if j == len(cps):
                break
            seq.append(cps[j])
            j += 1
            ends.append(j)
        for n in range(len(seq), 1, -1):
            if tuple(seq[:n]) in self.zwj:
                return self._skip_vs(cps, ends[n - 1])
        nxt_at = self._skip_vs(cps, i + 1)
        nxt = cps[nxt_at] if nxt_at < len(cps) else None
        if c in RI and nxt in RI:
            return nxt_at + 1 if nxt_at == i + 1 and (c, nxt) in self.flags else 0
        if c in self.keycaps and nxt == KEYCAP:
            return self._skip_vs(cps, nxt_at + 1)
        if nxt in TONES and c in self.bases:
            return self._skip_vs(cps, nxt_at + 1)
        if c in self.basic:
            return nxt_at
        if c in self.text_default and i + 1 < len(cps) and cps[i + 1] == 0xFE0F:
            return nxt_at
        return 0


TEMPLATE = re.compile(r'\{[^{}]*\}')


def text_of(value):
    """What of a value is shown: template fields, filled in at run time, left out."""
    return TEMPLATE.sub('', value)


class Catalog:
    """The fonts of one catalog: its sources and what the generator found in their families."""

    def __init__(self, name):
        self.name = name
        # (dir as the catalog has it, folder from the root, {id: rel family.in})
        self.sources = []
        # path in the catalog -> FileInfo
        self.files = {}
        # id -> [FileInfo]
        self.families = {}


def describe_families(root, rel_dir, catalog_dir, catalog, out_dir, findings):
    """The manifest lines of the families under rel_dir, each with its family.txt and its
    code points from coverage.txt: the build's own, below $JANUS_FONT_BUILD, when the font_coverage
    CTest sets it, else made into out_dir by the same generator."""
    lines = ['source\t%s' % catalog_dir]
    folder = os.path.join(root, rel_dir)
    build = os.environ.get('JANUS_FONT_BUILD')
    if not os.path.isdir(folder):
        return lines
    for fid in sorted(os.listdir(folder)):
        fam = os.path.join(folder, fid)
        rel_in = os.path.join(rel_dir, fid, 'family.in')
        if not os.path.isfile(os.path.join(fam, 'family.in')):
            continue
        if build:
            # The path on /sys below assets/, as cmake/janus_sys.cmake puts it
            sys_rel = os.path.join(rel_dir[len('assets/'):], fid)
            family_txt = os.path.join(build, 'sys_files', sys_rel, 'family.txt')
            coverage_txt = os.path.join(build, 'font_coverage', sys_rel, 'coverage.txt')
            if not (os.path.isfile(family_txt) and os.path.isfile(coverage_txt)):
                findings.append((rel_in, 1, 'the build in %s made no family.txt and coverage.txt '
                                 'of it: put family.in on /sys with janus_sys_files()' % build))
                continue
        else:
            try:
                name, infos = _read_family(fam)
            except (gen.FontError, OSError, UnicodeDecodeError) as e:
                findings.append(_font_error(root, rel_in, e))
                continue
            family_txt = os.path.join(out_dir, '%s-%s-family.txt' % (catalog.name, fid))
            coverage_txt = os.path.join(out_dir, '%s-%s-coverage.txt' % (catalog.name, fid))
            for path, text in ((family_txt, gen.render(name, infos)),
                               (coverage_txt, gen.render_coverage(name, infos))):
                with open(path, 'w', encoding='utf-8') as fp:
                    fp.write(text)
        try:
            with open(family_txt, encoding='utf-8') as a, open(coverage_txt, encoding='utf-8') as b:
                _, infos = gen.read_description(a.read(), b.read())
        except (OSError, ValueError, KeyError) as e:
            findings.append((rel_in, 1, 'cannot read its family.txt and coverage.txt: %s' % e))
            continue
        lines.append('family\t%s\t%s\t%s' % (fid, rel_in, family_txt))
        catalog.families.setdefault(fid, infos)
        for f in infos:
            catalog.files.setdefault('%s/%s/%s' % (catalog_dir, fid, f.name), f)
    return lines


_described = {}


def _read_family(folder):
    """gen.read_family(folder), once per folder: each face's catalog has the system's too."""
    if folder not in _described:
        try:
            _described[folder] = gen.read_family(folder)
        except (gen.FontError, OSError, UnicodeDecodeError) as e:
            _described[folder] = e
    got = _described[folder]
    if isinstance(got, Exception):
        raise got
    return got


def _font_error(root, rel_in, e):
    """A rejected family as a finding: at the font file, or at family.in's line."""
    msg = str(e)
    m = re.match(r'(.+?):(\d+): (.*)$', msg)
    if m and os.path.isabs(m.group(1)):
        return (os.path.relpath(m.group(1), root), int(m.group(2)),
                'rejected by tools/gen_font_family.py: %s' % m.group(3))
    m = re.match(r'(/.+?\.(?:ttf|in)): (.*)$', msg)
    if m:
        return (os.path.relpath(m.group(1), root), 1,
                'rejected by tools/gen_font_family.py: %s' % m.group(2))
    return (rel_in, 1, 'rejected by tools/gen_font_family.py: %s' % msg)


def build_tool(root, out_dir):
    """fonts_tool built from root's gui/fonts/ (this tool's when root has none): (path, None) or
    (None, why)."""
    base = root if os.path.isfile(os.path.join(root, 'gui', 'fonts', 'fonts.h')) else TOOL_ROOT
    cc = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc')
    if not cc:
        return None, 'no host C compiler (cc) to build gui/fonts/ with'
    exe = os.path.join(out_dir, 'fonts_tool')
    srcs = [os.path.join(base, 'gui', 'fonts', n) for n in sorted(os.listdir(
        os.path.join(base, 'gui', 'fonts'))) if n.endswith('.c')]
    cmd = [cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
           '-I', os.path.join(base, 'gui'), '-o', exe] + srcs + [os.path.join(HERE,
                                                                             'fonts_tool.c')]
    p = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    if p.returncode:
        return None, 'cannot build gui/fonts/ for the host: %s' % (
            (p.stderr.strip().splitlines() or ['exit %d' % p.returncode])[0])
    return exe, None


def run_tool(exe, manifest_lines, out_dir, name):
    path = os.path.join(out_dir, name + '.manifest')
    with open(path, 'w', encoding='utf-8') as fp:
        fp.write('\n'.join(manifest_lines) + '\n')
    p = subprocess.run([exe, path], capture_output=True, text=True, errors='replace')
    if p.returncode == 2:
        raise RuntimeError(p.stderr.strip())
    lists, errors = [], []
    for line in p.stdout.splitlines():
        f = line.split('\t')
        if f[0] == 'list':
            faces = [(f[k], int(f[k + 1])) for k in range(5, len(f) - 1, 2)]
            lists.append((f[1], f[2], int(f[3]), [] if f[4] == '-' else f[4].split(), faces))
        elif f[0] == 'error':
            errors.append((f[1], int(f[2]), f[3]))
    return lists, errors


def family_of(path):
    """The family id of a path in the catalog."""
    return path.rsplit('/', 2)[-2]


def covered(catalog, faces, cp):
    return any(gen.covers(catalog.files[p].ranges, cp) for p, _ in faces
               if p in catalog.files)


def envelope(catalog, faces):
    """The line height of a view of these faces: the largest ascent above the baseline plus the
    largest baseline, by TinyTTF's metrics (docs/architecture/text-fonts.md, "Line metrics")."""
    above = base = 0
    for p, size in faces:
        f = catalog.files.get(p)
        if f:
            h, b = f.metrics(size)
            above, base = max(above, h - b), max(base, b)
    return above + base


def pack_strings(root, rel):
    """(line, key, text) of each value of a language pack that is shown."""
    out = []
    for no, _, key, value in kv.read(os.path.join(root, rel)):
        if key != 'lang.scripts':
            out.append((no, key, text_of(value)))
    return out


def face_names(root, rel):
    """(lang or None, line, key, text) of the names in a face.txt; a reference (@key) is a pack's
    word, checked there."""
    out = []
    for no, section, key, value in kv.read(os.path.join(root, rel)):
        if section or not (key == 'name' or key.startswith('name.')) or value.startswith('@'):
            continue
        out.append((key[5:] or None, no, key, text_of(value)))
    return out


def system_langs(root):
    """The codes of the system's language packs in the tree at root, sorted."""
    folder = os.path.join(root, SYS_PACKS)
    return sorted(n[:-4] for n in os.listdir(folder) if n.endswith('.txt')) \
        if os.path.isdir(folder) else []


def find_line(path, pattern):
    """The first line of a file whose key matches pattern, or 1."""
    try:
        with open(path, encoding='utf-8') as fp:
            for no, raw in enumerate(fp, 1):
                key = raw.split('=', 1)[0].strip()
                if re.fullmatch(pattern, key):
                    return no
    except OSError:
        pass
    return 1


def repeat_file(root, source):
    """(rel, bytes, origins) of the file a Repeat's source S:<path> names: on /sys as the build
    made it, below $JANUS_FONT_BUILD's sys_files/, else from the tree as cmake/janus_sys.cmake
    puts it there, apps/ as it is and the rest from assets/. LANG_INDEX is in no tree: it is made
    from the system's packs by the build's own generator, and origins is the (rel, line) of each
    item's name in its pack; any other file's is None. Raises OSError, saying why, without a file,
    and LangError for a pack the generator rejects."""
    path = source[2:] if source.startswith('S:') else ''
    if not path:
        raise OSError('"%s" is not an S: path' % source)
    rels = ['apps/' + path[5:] if path.startswith('apps/') else 'assets/' + path]
    langs = system_langs(root) if source == LANG_INDEX else []
    if langs:
        packs = gen_lang_index.read_packs([os.path.join(root, SYS_PACKS, '%s.txt' % lang)
                                           for lang in langs])
        return rels[0], gen_lang_index.render(packs).encode('utf-8'), [
            ('%s/%s.txt' % (SYS_PACKS, code), no) for code, _, no in packs]
    build = os.environ.get('JANUS_FONT_BUILD')
    if build:
        rels.insert(0, os.path.relpath(os.path.join(build, 'sys_files', path), root))
    for rel in rels:
        if os.path.isfile(os.path.join(root, rel)):
            with open(os.path.join(root, rel), 'rb') as fp:
                return rel, fp.read(), None
    raise OSError('%s is not in the tree (%s)%s' % (source, rels[-1], ', nor made by the build'
                                                    if build else ''))


class Page:
    """The text literals of a Janus XML page and the fonts each is drawn with."""

    def __init__(self, path):
        self.fonts, self.styles, self.nodes = {}, {}, []
        stack = []
        parser = expat.ParserCreate('UTF-8')

        def start(tag, attrs):
            parent = stack[-1] if stack else None
            # The Repeat an element is in, whose items its literals take
            repeat = parent if parent is not None and parent['tag'] == 'Repeat' else \
                parent['repeat'] if parent is not None else None
            node = {'tag': tag, 'attrs': attrs, 'line': parser.CurrentLineNumber,
                    'parent': parent, 'repeat': repeat, 'items': {}}
            stack.append(node)
            self.nodes.append(node)
            if parent is not None and parent['tag'] == 'Resources' and 'id' in attrs:
                if tag == 'Font':
                    self.fonts[attrs['id']] = attrs
                elif tag == 'Style':
                    self.styles[attrs['id']] = attrs

        def end(tag):
            stack.pop()

        parser.StartElementHandler = start
        parser.EndElementHandler = end
        with open(path, 'rb') as fp:
            parser.Parse(fp.read(), True)

    def _request(self, attrs):
        """The font request an element's own attributes make: ('style', name, size) or
        ('family', id, weight, size, tnum), or None."""
        if 'textStyle' in attrs:
            return ('style', attrs['textStyle'])
        font = self.fonts.get(attrs.get('font') or '')
        if font:
            if 'textStyle' in font:
                return ('style', font['textStyle'])
            if 'family' in font:
                return ('family', font['family'], int(font.get('weight', '400')),
                        int(font.get('size', '0')), font.get('tnum') == 'true')
        style = self.styles.get(attrs.get('style') or '')
        if style:
            return self._request({k: v for k, v in style.items() if k != 'style'})
        return None

    @staticmethod
    def _texts(node):
        """(text, request) of each text attribute of an element, with the request an attribute of
        its own makes for that text, or None."""
        attrs = node['attrs']
        style = attrs.get('captionTextStyle')
        yield attrs.get('text') or '', None
        yield attrs.get('caption') or '', ('style', style) if style else None

    def read_sources(self, root, rel):
        """Read the source of each Repeat of the page at rel for literals(): (path, line,
        message) of each the items' text of cannot be checked with, and why."""
        findings = []
        for node in self.nodes:
            if node['tag'] == 'Repeat':
                try:
                    src, data, origins = repeat_file(root, node['attrs'].get('source', ''))
                    items = repeat_source.read(data)
                    if origins is None:
                        origins = [(src, no) for no, _ in items]
                        node['files'] = [src]
                    else:
                        node['files'] = [rel for rel, _ in origins]
                    node['source'] = (src, data, origins)
                except gen_lang_index.LangError as e:
                    findings.append((os.path.relpath(e.path, root), e.line,
                                     'rejected by tools/gen_lang_index.py: %s' % e.message))
                except OSError as e:
                    findings.append((rel, node['line'], 'the text of the items is not checked: '
                                     '%s' % e))
                except repeat_source.SourceError as e:
                    findings.append((src, e.line, 'the text of its items is not checked, as the '
                                     'page reader rejects it: %s' % e.message))
                continue
            source = node['repeat'] and node['repeat'].get('source')
            for text, _ in self._texts(node):
                if not source or repeat_source.MARK not in text:
                    continue
                try:
                    items = repeat_source.read(source[1], text)
                    node['items'][text] = [(t, where) for (_, t), where in zip(items, source[2])]
                except KeyError:
                    findings.append((rel, node['line'], '%s is not checked: %s has no such field, '
                                     'and the page reader rejects it' % (text, source[0])))
        return findings

    def literals(self):
        """(line, text, request, origin) of each literal: its element's request, else its
        ancestors', else the body style. One that refers to an item of a Repeat is one for each
        item of the Repeat's source, with origin the item's (path, line); any other's is None."""
        out = []
        for node, text, req in ((n, t, r) for n in self.nodes for t, r in self._texts(n)):
            if not text or text.startswith('@'):
                continue
            n = node
            while n is not None and req is None:
                req = self._request(n['attrs'])
                n = n['parent']
            texts = [(text, None)]
            if node['repeat'] is not None and repeat_source.MARK in text:
                texts = node['items'].get(text, [])  # Without it, read_sources() says why
            for t, origin in texts:
                # An item may make the text a key of the packs, which are checked there
                if not t.startswith('@'):
                    out.append((node['line'], text_of(t), req or ('style', 'body'), origin))
        return out


def check(root):
    """Every finding of the font coverage check on the tree at root."""
    findings = []
    if not os.path.isfile(os.path.join(root, SYS_FONTS, 'stack.txt')):
        return findings
    langs = system_langs(root)
    emoji = Emoji(TOOL_ROOT)
    _described.clear()
    out_dir = tempfile.mkdtemp(prefix='font-check-')
    try:
        exe, why = build_tool(root, out_dir)
        if not exe:
            return [('gui/fonts/fonts.h', 1, why)]
        _check_stack(root, findings)
        faces = sorted(d for d in os.listdir(os.path.join(root, FACES))) \
            if os.path.isdir(os.path.join(root, FACES)) else []
        # The system's catalog, then each face's
        catalogs = [(None, [])] + [(f, [os.path.join(FACES, f, 'fonts')]) for f in faces]
        sys_described = None
        for face, extra in catalogs:
            cat = Catalog(face or 'system')
            manifest = []
            for rel in extra:
                manifest += describe_families(root, rel, 'S:%s' % rel[len('assets/'):], cat,
                                              out_dir, findings if face else [])
            sys_findings = [] if sys_described else findings
            manifest += describe_families(root, SYS_FONTS, SYS_DIR, cat, out_dir, sys_findings)
            sys_described = True
            manifest += ['stack\t%s/stack.txt\t%s' % (SYS_FONTS, os.path.join(
                             root, SYS_FONTS, 'stack.txt')),
                         'styles\t%s/styles.txt\t%s' % (SYS_FONTS, os.path.join(
                             root, SYS_FONTS, 'styles.txt'))]
            for lang in langs:
                rel = '%s/%s.txt' % (SYS_PACKS, lang)
                manifest.append('pack\t%s\t%s\t%s' % (lang, rel, os.path.join(root, rel)))
            pages = _pages(root, face, findings)
            for lang in langs:
                manifest.append('all\t%s' % lang)
            for rel, page in pages:
                # A Repeat's literal once, for all its items
                for no, req in dict.fromkeys((no, req) for no, _, req, _ in page.literals()):
                    if req[0] == 'family':
                        for lang in langs:
                            manifest.append('resolve\t%s\t%s\t%d\t%d\t%d\t%s\t%d' % (
                                lang, req[1], req[2], req[3] or 1, 1 if req[4] else 0, rel,
                                no))
            lists, errors = run_tool(exe, manifest, out_dir, cat.name)
            for path, line, msg in errors:
                findings.append((path, line, 'font catalog: %s' % msg))
            # A style's list by (language, style); a family request's by (language, where)
            styles, family_lists = {}, {}
            for lang, what, line_height, unmapped, flist in lists:
                if ':' in what:
                    family_lists[(lang, what)] = flist
                else:
                    styles[(lang, what)] = (line_height, unmapped, flist)
            if errors and not lists:
                continue
            if face is None:
                _check_scripts(root, langs, styles, findings)
                _check_line_heights(root, cat, styles, findings)
                for lang in langs:
                    _check_pack(root, '%s/%s.txt' % (SYS_PACKS, lang), lang, cat, styles,
                                emoji, findings)
            else:
                for lang in langs:
                    rel = os.path.join(FACES, face, 'lang', '%s.txt' % lang)
                    if os.path.isfile(os.path.join(root, rel)):
                        _check_pack(root, rel, lang, cat, styles, emoji, findings)
                rel = os.path.join(FACES, face, 'face.txt')
                if os.path.isfile(os.path.join(root, rel)):
                    for lang, no, key, text in face_names(root, rel):
                        for lg in ([lang] if lang else langs):
                            _check_text(rel, no, key, text, lg, cat, styles, emoji, findings)
            _check_pages(pages, langs, cat, styles, family_lists, emoji, findings)
    finally:
        shutil.rmtree(out_dir)
    return sorted(set(findings))


def shown_text(root):
    """([(rel, line, text)], [rel]): every text the tree at root gives the system to show, read
    as check() reads it, and the files it is in: each value of the system's packs and of each
    face's packs in the system's languages, the faces' names and the literals of the system's,
    the apps' and the faces' pages, template fields left out, a Repeat's once for each item of
    its source, at the item's line, for LANG_INDEX that of the name in its pack. Emoji.visible()
    of a text is what a font must draw of it. tools/gen_font_subset.py cuts a RAM image's
    fonts to it."""
    out, files = [], []
    langs = system_langs(root)
    faces = sorted(os.listdir(os.path.join(root, FACES))) \
        if os.path.isdir(os.path.join(root, FACES)) else []
    packs = ['%s/%s.txt' % (SYS_PACKS, lang) for lang in langs]
    for face in faces:
        packs += [os.path.join(FACES, face, 'lang', '%s.txt' % lang) for lang in langs]
    for rel in packs:
        if os.path.isfile(os.path.join(root, rel)):
            files.append(rel)
            out += [(rel, no, text) for no, _, text in pack_strings(root, rel)]
    for face in faces:
        rel = os.path.join(FACES, face, 'face.txt')
        if os.path.isfile(os.path.join(root, rel)):
            files.append(rel)
            out += [(rel, no, text) for _, no, _, text in face_names(root, rel)]
    for face in [None] + faces:
        # What cannot be read of a Repeat's source is the check's to report
        for rel, page in _pages(root, face, []):
            files.append(rel)
            files += [f for node in page.nodes for f in node.get('files', ())]
            for no, text, _, origin in page.literals():
                out.append(origin + (text,) if origin else (rel, no, text))
    return out, files


def _pages(root, face, findings):
    """(rel, Page) of the pages of the system (face None) or of a face, with the sources of their
    Repeats read; what of those cannot be checked goes to findings."""
    rels = []
    if face is None:
        for d in PAGE_DIRS:
            for dirpath, dirs, names in os.walk(os.path.join(root, d)):
                dirs.sort()
                rels += [os.path.relpath(os.path.join(dirpath, n), root) for n in sorted(names)
                         if n.endswith('.xml')]
    else:
        rel = os.path.join(FACES, face, 'face.xml')
        if os.path.isfile(os.path.join(root, rel)):
            rels.append(rel)
    out = []
    for rel in rels:
        try:
            page = Page(os.path.join(root, rel))
        except (expat.ExpatError, OSError):
            continue  # the page reader's to report
        findings += page.read_sources(root, rel)
        out.append((rel, page))
    return out


def _check_stack(root, findings):
    """Each script of stack.txt given a family whose files cover it."""
    rel = os.path.join(SYS_FONTS, 'stack.txt')
    for no, _, key, value in kv.read(os.path.join(root, rel)):
        if not key.startswith('script.'):
            continue
        script = key[len('script.'):]
        folder = os.path.join(root, SYS_FONTS, value)
        if script not in gen.TEXT_SCRIPTS or not os.path.isfile(
                os.path.join(folder, 'family.in')):
            continue  # the catalog reports it
        try:
            _, infos = _read_family(folder)
        except (gen.FontError, OSError, UnicodeDecodeError):
            continue  # reported with the family
        if not any(script in f.scripts for f in infos):
            findings.append((rel, no, '%s is given %s, none of whose files covers it' %
                             (script, value)))


def _check_scripts(root, langs, styles, findings):
    """A script of a pack's lang.scripts without a family."""
    for lang in langs:
        unmapped = set()
        for (lg, _), (_, um, _) in styles.items():
            if lg == lang:
                unmapped.update(um)
        if not unmapped:
            continue
        rel = '%s/%s.txt' % (SYS_PACKS, lang)
        no = find_line(os.path.join(root, rel), r'lang\.scripts')
        findings.append((rel, no, 'lang.scripts names %s, which %s/stack.txt gives no family'
                         % (' '.join(sorted(unmapped)), SYS_FONTS)))


def _check_line_heights(root, cat, styles, findings):
    """A style's lineHeight below the envelope of its fonts, in each language."""
    rel = os.path.join(SYS_FONTS, 'styles.txt')
    for (lang, style), (line_height, _, faces) in sorted(styles.items()):
        if not line_height:
            continue
        need = envelope(cat, faces)
        if line_height < need:
            no = find_line(os.path.join(root, rel), r'%s\.%s\.lineHeight' % (lang, style))
            if no == 1:
                no = find_line(os.path.join(root, rel), r'%s\.lineHeight' % style)
            findings.append((rel, no, 'lineHeight %d of %s is below %d, the line height of '
                             'its fonts in %s' % (line_height, style, need, lang)))


def _check_text(rel, no, key, text, lang, cat, styles, emoji, findings):
    missing = {}
    for (lg, style), (_, _, faces) in styles.items():
        if lg != lang:
            continue
        for cp in emoji.visible(text):
            if not covered(cat, faces, cp):
                missing.setdefault(cp, (set(), faces))[0].add(style)
    for cp, (names, faces) in sorted(missing.items()):
        fams = []
        for p, _ in faces:
            if family_of(p) not in fams:
                fams.append(family_of(p))
        findings.append((rel, no, 'U+%04X of %s has no glyph in %s (%s), style %s' % (
            cp, key, lang, ', '.join(fams), ', '.join(sorted(names)))))


def _check_pack(root, rel, lang, cat, styles, emoji, findings):
    for no, key, text in pack_strings(root, rel):
        _check_text(rel, no, key, text, lang, cat, styles, emoji, findings)


def _check_pages(pages, langs, cat, styles, family_lists, emoji, findings):
    """Each literal of a page in every language, with its style's or family's fonts."""
    for rel, page in pages:
        for no, text, req, origin in page.literals():
            # An item's character at the item, with the element it is the text of
            where, of = (rel, no), ''
            if origin:
                where, of = origin, ', the text of %s:%d' % (rel, no)
            for lang in langs:
                if req[0] == 'style':
                    faces = styles.get((lang, req[1]), (0, [], None))[2]
                else:
                    faces = family_lists.get((lang, '%s:%d' % (rel, no)))
                if faces is None:
                    continue  # an unknown style or a failed request: reported already
                for cp in emoji.visible(text):
                    if not covered(cat, faces, cp):
                        findings.append(where + ('U+%04X has no glyph in %s (%s)%s' % (
                            cp, lang, ', '.join(dict.fromkeys(family_of(p) for p, _ in
                                                              faces)), of),))
