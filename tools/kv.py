# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: imported by gen_lang_index.py and by the fonts rule of check.py (check/fonts.py); not run
# on its own.
#
# The key = value format of the language packs, face.txt and the font catalog's files, read as
# gui/text/kv.c reads it on the watch.


def unescape(s):
    """A value with its escapes turned into the characters they stand for."""
    out, i = [], 0
    while i < len(s):
        if s[i] == '\\' and i + 1 < len(s):
            out.append({'n': '\n', 't': '\t'}.get(s[i + 1], s[i + 1]))
            i += 2
        else:
            out.append(s[i])
            i += 1
    return ''.join(out)


def read(path):
    """(line, section, key, value) of each pair of the file at path, in order."""
    out, section = [], ''
    with open(path, encoding='utf-8') as fp:
        for no, raw in enumerate(fp, 1):
            line = raw.strip(' \t\r\n')
            if not line or line.startswith('#'):
                continue
            if line.startswith('['):
                section = line[1:].split(']', 1)[0].strip()
                continue
            key, eq, value = line.partition('=')
            if eq and key.strip():
                out.append((no, section, key.strip(), unescape(value.strip(' \t\r'))))
    return out
