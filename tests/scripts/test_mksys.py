#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Check package boundaries independently of the target widget grammar, the sources of Repeats as
# the page reader takes them, and the list of the languages the build makes from the packs, on
# files made at test time.

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
from mksys import check_page, check_sources
from repeat_source import read


class PackagePages(unittest.TestCase):
    def test_current(self):
        pages = ('<!-- header --><Page version="2"><Label text="时间"/></Page>'.encode(),
                 b'<Page version="2" textStyle="body"><Label textStyle="body"/></Page>',
                 '<Page version="2"><Picker options="1" crown="true" caption="年"/></Page>'
                 .encode())
        for page in pages:
            with self.subTest(page=page):
                check_page(page)

    def test_incompatible(self):
        for page in (b"<component/>", b"<Page/>", b"<Page version='1'/>", b"<Page version='3'/>"):
            with self.subTest(page=page), \
                    self.assertRaisesRegex(ValueError, "^expected Janus Page version 2$"):
                check_page(page)

    def test_malformed(self):
        page = b"<Page version='2'/>"
        for data in (b"", b"\x00" + page, page + b"!", page + b" " * 65536,
                     b"<!DOCTYPE Page>" + page, b"<?x y?>" + page,
                     b"<?xml version='1.0' encoding='iso-8859-1'?>" + page,
                     b"<Page version='2'>\xff</Page>"):
            with self.subTest(length=len(data)), self.assertRaises(ValueError):
                check_page(data)


HEADER = b"# fields: code name\n"


class RepeatSources(unittest.TestCase):
    """A page's Repeat and the source it names, as mksys --check-pages takes them."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(prefix="mksys-test-")

    def tearDown(self):
        self.dir.cleanup()

    def check(self, data, source="S:lang/index.txt"):
        """check_sources() on a page whose Repeat, on line 3, names source, the image having
        data at lang/index.txt."""
        path = Path(self.dir.name) / "index.txt"
        path.write_bytes(data)
        page = ('<Page version="2">\n<List>\n<Repeat source="%s">\n<Label text="{item.name}"/>'
                '\n</Repeat>\n</List>\n</Page>' % source).encode()
        sources = check_page(page)
        self.assertEqual(sources, [(3, source)])
        check_sources([("system/language.xml", sources)], {"lang/index.txt": str(path)})

    def rejects(self, data, message, source="S:lang/index.txt"):
        with self.assertRaises(ValueError) as cm:
            self.check(data, source)
        self.assertEqual(str(cm.exception), message)

    def test_taken(self):
        items = b"".join(b"c%d\tname %d\n" % (i, i) for i in range(64))
        for data in (HEADER, HEADER + "en\tEnglish\nzh\t中文\n".encode(),
                     HEADER.replace(b"\n", b"\r\n") + b"en\tEnglish\r\nfr\t\r\n",
                     HEADER + b"en\tEnglish", b"# fields:   code  name\nen\tEnglish\n",
                     HEADER + items, (HEADER + items[:-1]).ljust(4096 - 1, b"x") + b"\n"):
            with self.subTest(data=data[:40], length=len(data)):
                self.check(data)

    def test_items(self):
        """What the reader takes of a source: each item's line, and a text with its values."""
        source = "# fields:  code   name \r\nen\tEnglish\r\nfr\t\nzh\t中\r文\n\t".encode()
        for text, want in (("", ("", "", "", "")),
                           ("字\t{item}\n", ("字\t{item}\n",) * 4),
                           ("{item.name}|{item.code}", ("English|en", "|fr", "中\r文|zh", "|")),
                           (" {item.code}{item.code}}", (" enen}", " frfr}", " zhzh}", " }"))):
            with self.subTest(text=text):
                self.assertEqual(read(source, text), list(zip((2, 3, 4, 5), want)))
        for text in ("{item.}", "{item.nam}", "{item.name }", "{item.Code}", "{item.code",
                     "{item.code} {item.x}"):
            for data in (source, b"# fields: code name\n"):
                with self.subTest(text=text), self.assertRaises(KeyError):
                    read(data, text)
        self.assertEqual(read(b"# fields: v\n", "{item.v}"), [])

    def test_limits(self):
        at = "lang/index.txt:%d: the source of system/language.xml:3: "
        limit = "page limit exceeded: a source has at most 64 items and 4096 bytes"
        items = b"".join(b"c%d\tname %d\n" % (i, i) for i in range(65))
        self.rejects(HEADER + items, at % 66 + limit)
        self.rejects((HEADER + b"en\tEnglish").ljust(4097, b"x"), at % 1 + limit)

    def test_malformed(self):
        """Each line the reader stops at: the header's, an item's, a NUL's or a sequence that is
        not UTF-8."""
        at = "lang/index.txt:%d: the source of system/language.xml:3: invalid Repeat source"
        for data, line in (
                # No header, or one without a name, a valid name or each name once
                (b"", 1), (b"en\tEnglish\n", 1), (b"# Fields: code\n", 1),
                (b"\n# fields: code\n", 1), (b"# fields:code name\n", 1), (b"# fields: \n", 1),
                (b"# fields: code 1st\n", 1), (b"# fields: code\tname\n", 1),
                (b"# fields: code name code\n", 1),
                # A blank line, or a value too few or too many
                (HEADER + b"en\tEnglish\n\nzh\tChinese\n", 3), (HEADER + b"en\tEnglish\n\n", 3),
                (HEADER + b"en\tEnglish\n\r\n", 3), (HEADER + b"en\n", 2),
                (HEADER + b"en\tEnglish\tx\n", 2), (HEADER + b"en\tEnglish\nzh", 3),
                # A NUL, or not UTF-8: a stray, an overlong, a surrogate, above U+10FFFF, cut
                (HEADER + b"en\tEng\0lish\n", 2), (HEADER + b"en\tEnglish\nzh\t\xff\n", 3),
                (HEADER + b"en\t\xc0\xafx\n", 2), (HEADER + b"en\t\xed\xa0\x80\n", 2),
                (HEADER + b"en\t\xf4\x90\x80\x80\n", 2),
                (HEADER + b"en\tEnglish\nzh\t\xe4\xb8", 3)):
            with self.subTest(data=data):
                self.rejects(data, at % line)

    def test_not_in_image(self):
        for source in ("S:lang/other.txt", "lang/index.txt", ""):
            with self.subTest(source=source):
                self.rejects(HEADER, f'system/language.xml:3: the Repeat\'s source "{source}" '
                             "is not in the image", source)

    def test_no_compiler(self):
        """Without a host C compiler, the image is not made, and mksys says why."""
        page = Path(self.dir.name) / "language.xml"
        page.write_text('<Page version="2"><List><Repeat source="S:lang/index.txt">'
                        '<Label text="{item.name}"/></Repeat></List></Page>')
        source = Path(self.dir.name) / "index.txt"
        source.write_bytes(HEADER)
        out = Path(self.dir.name) / "sys.img"
        env = {k: v for k, v in os.environ.items() if k != "CC"}
        env["PATH"] = self.dir.name
        p = subprocess.run([sys.executable, str(TOOLS / "mksys.py"), "--check-pages",
                            "--out", str(out), "--size", "0x10000", "--block", "0x1000",
                            "--read", "16", "--prog", "16", "--cache", "64", "--lookahead", "16",
                            "--block-cycles", "500", "system/language.xml=%s" % page,
                            "lang/index.txt=%s" % source], env=env, capture_output=True, text=True)
        self.assertEqual(p.returncode, 1)
        self.assertEqual(p.stderr, "mksys: no host C compiler ($CC, cc or gcc) to build the page "
                         "reader of Repeat sources with (tools/repeat_tool.c)\n")
        self.assertFalse(out.exists())


class LanguageIndex(unittest.TestCase):
    """lang/index.txt, as tools/gen_lang_index.py makes it from language packs."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory(prefix="lang-index-test-")
        self.out = Path(self.dir.name) / "made" / "index.txt"

    def tearDown(self):
        self.dir.cleanup()

    def pack(self, name, text):
        path = Path(self.dir.name) / name
        path.write_text(text, encoding="utf-8")
        return str(path)

    def run_tool(self, *packs):
        return subprocess.run([sys.executable, "-I", str(TOOLS / "gen_lang_index.py"), "--out",
                               str(self.out), *packs], capture_output=True, text=True)

    def test_list(self):
        """An item a pack, sorted by code whatever their order, with the name as the watch reads
        it: comments and other keys apart, trimmed, its escapes read, the last of two. The page
        reader takes the file."""
        packs = [self.pack("zh.txt", "# lang.name = no\nlang.name = 中文\nword = x\n"),
                 self.pack("en.txt", "lang.name = En\n\tlang.name\t=  Eng\\lish = 1 \r\n"),
                 self.pack("zh-hant.txt", "lang.scripts = Hant\nlang.name = 繁體中文")]
        want = HEADER + "en\tEnglish = 1\nzh\t中文\nzh-hant\t繁體中文\n".encode()
        for order in (packs, packs[::-1]):
            p = self.run_tool(*order)
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, "", ""))
            self.assertEqual(self.out.read_bytes(), want)
        self.assertEqual([text for _, text in read(want, "{item.code}: {item.name}")],
                         ["en: English = 1", "zh: 中文", "zh-hant: 繁體中文"])

    def test_rejected(self):
        """A pack the list cannot name: one line with it and the reason, and nothing written."""
        good = self.pack("en.txt", "lang.name = English\n")
        markup = "lang.name starts with @ or has a brace, which a page reads as a text key or a " \
                 "template"
        code = "its file name is no language code, 1 to 7 of a to z and -"
        for name, text, line, why in (
                ("fr.txt", "word = mot\n", 1, "no lang.name, the name of the language in itself"),
                ("fr.txt", "# A pack.\nlang.name = \n", 2, "lang.name is empty"),
                ("fr.txt", "lang.name = a\nlang.name =\n", 2, "lang.name is empty"),
                ("fr.txt", "lang.name = Fran\\tçais\n", 1, "lang.name has a control character"),
                ("fr.txt", "lang.name = Fran\\nçais\n", 1, "lang.name has a control character"),
                ("fr.txt", "lang.name = @lang.fr\n", 1, markup),
                ("fr.txt", "lang.name = {time.hm}\n", 1, markup),
                ("fr.txt", "lang.name = a}}b\n", 1, markup),
                ("fr_CA.txt", "lang.name = Français\n", 1, code),
                ("zh-hans-cn.txt", "lang.name = 中文\n", 1, code)):
            with self.subTest(name=name, text=text):
                bad = self.pack(name, text)
                p = self.run_tool(good, bad)
                self.assertEqual((p.returncode, p.stdout, p.stderr),
                                 (2, "", f"gen_lang_index: {bad}:{line}: {why}\n"))
                self.assertFalse(self.out.exists())
        p = self.run_tool(good, good)
        self.assertEqual((p.returncode, p.stderr),
                         (2, f"gen_lang_index: {good}:1: a second pack of en\n"))


if __name__ == "__main__":
    unittest.main()
