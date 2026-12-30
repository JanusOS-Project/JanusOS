#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/gen_lang_index.py --out INDEX.TXT PACK...
#
# List the system's languages for the pages, as the source of a Repeat
# (docs/architecture/ui-format.md, "Repeated rows"): one item for each language pack,
# lang/<code>.txt, sorted by code, with its code and its own name, the pack's lang.name.
#
#   # fields: code name
#   de	Deutsch
#   en	English
#
# The build runs it on every system pack it puts on /sys (cmake/janus_sys.cmake) and puts its
# output there as lang/index.txt; it is never written by hand nor kept in the tree.
# tools/check/fonts.py imports it to check the names' glyphs with the same code. Exits 2 with one
# line naming the pack and the reason when it rejects one: a pack without lang.name, a name a
# page cannot show as it is, or a code that is no language's. Python's standard library only.

import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import kv  # noqa: E402

HEADER = '# fields: code name'
# What settings/locale takes for a language (services/settings/table.c)
CODE = re.compile(r'[a-z-]{1,7}')


class LangError(Exception):
    """A pack the index cannot list, at a line of it, 1 without one."""

    def __init__(self, path, line, message):
        super().__init__('%s:%d: %s' % (path, line, message))
        self.path = path
        self.line = line
        self.message = message


def read_pack(path):
    """(code, name, line of lang.name) of the pack at path; LangError when it has none a page
    can show."""
    code = os.path.splitext(os.path.basename(path))[0]
    if not CODE.fullmatch(code):
        raise LangError(path, 1, 'its file name is no language code, 1 to 7 of a to z and -')
    # The last of a key given twice counts, as in gui/text/lang.c
    names = [(no, value) for no, _, key, value in kv.read(path) if key == 'lang.name']
    if not names:
        raise LangError(path, 1, 'no lang.name, the name of the language in itself')
    no, name = names[-1]
    if not name.strip():
        raise LangError(path, no, 'lang.name is empty')
    if any(ord(c) < 0x20 or ord(c) == 0x7F for c in name):
        raise LangError(path, no, 'lang.name has a control character')
    # A Repeat puts a value into its template as it is, where these would be a key or a template
    if name.startswith('@') or '{' in name or '}' in name:
        raise LangError(path, no, 'lang.name starts with @ or has a brace, which a page reads as '
                                  'a text key or a template')
    return code, name, no


def read_packs(paths):
    """read_pack() of each path, sorted by code; LangError for two of one code."""
    packs = {}
    for path in paths:
        code, name, no = read_pack(path)
        if code in packs:
            raise LangError(path, no, 'a second pack of %s' % code)
        packs[code] = (code, name, no)
    return [packs[code] for code in sorted(packs)]


def render(packs):
    """The index of read_packs()'s packs, as the page reader takes it."""
    return ''.join('%s\n' % line for line in
                   [HEADER] + ['%s\t%s' % (code, name) for code, name, _ in packs])


def main():
    ap = argparse.ArgumentParser(description="List the system's languages for the pages.")
    ap.add_argument('--out', required=True, help='the index to write')
    ap.add_argument('packs', nargs='+', help="the system's language packs, <code>.txt")
    args = ap.parse_args()
    try:
        text = render(read_packs(args.packs))
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, 'w', encoding='utf-8') as fp:
            fp.write(text)
    except (LangError, OSError, UnicodeDecodeError) as e:
        print('gen_lang_index: %s' % e, file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
