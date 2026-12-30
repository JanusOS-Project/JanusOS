#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: imported by check.py, not run on its own.
#
# The parts of a source file the rules look at: its comments, its string literals, its code with
# both blanked out, the strings of its log calls, and a Kconfig file's entries and help texts.
# Every part keeps the line it starts on, and blanked text keeps every newline, so a match in it
# names the line it is on in the file.

import io
import re
import tokenize


class Piece:
    """A comment or a string literal: its text and the line it starts on."""

    def __init__(self, kind, line, text):
        self.kind = kind
        self.line = line
        self.text = text

    def lines(self):
        """(line, text) for each line of the piece."""
        for i, t in enumerate(self.text.split('\n')):
            yield self.line + i, t


def _blank(s):
    """s with every character but newlines turned into a space."""
    return re.sub(r'[^\n]', ' ', s)


def scan_c(text):
    """
    A C file (or devicetree, which has the same comments and strings) split up: the comments,
    the string and character literals, and the code with comments blanked (strings kept) and with
    both blanked. Preprocessor lines stay in the code.
    """
    pieces = []
    code_nc = []
    code_bare = []
    i = 0
    n = len(text)
    line = 1
    while i < n:
        c = text[i]
        if c == '/' and i + 1 < n and text[i + 1] == '/':
            j = text.find('\n', i)
            j = n if j < 0 else j
            # A line comment goes on past a backslash at its end
            while j < n and j > 0 and text[j - 1] == '\\':
                k = text.find('\n', j + 1)
                j = n if k < 0 else k
            pieces.append(Piece('comment', line, text[i:j]))
            code_nc.append(_blank(text[i:j]))
            code_bare.append(_blank(text[i:j]))
        elif c == '/' and i + 1 < n and text[i + 1] == '*':
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            pieces.append(Piece('comment', line, text[i:j]))
            code_nc.append(_blank(text[i:j]))
            code_bare.append(_blank(text[i:j]))
        elif c in '"\'':
            j = i + 1
            while j < n and text[j] != c and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j + 1, n)
            kind = 'string' if c == '"' else 'char'
            pieces.append(Piece(kind, line, text[i:j]))
            code_nc.append(text[i:j])
            code_bare.append(c + _blank(text[i + 1:j - 1]) + c if j - i >= 2 else _blank(text[i:j]))
        else:
            j = i + 1
            while j < n and text[j] not in '/"\'':
                j += 1
            code_nc.append(text[i:j])
            code_bare.append(text[i:j])
        line += text.count('\n', i, j)
        i = j
    return pieces, ''.join(code_nc), ''.join(code_bare)


# Comment syntax by file type, for the languages with # comments
_HASH_ANYWHERE = {'cmake', 'kconfig', 'yaml', 'conf'}


def _cmake_comments(text):
    pieces = []
    i, n, line = 0, len(text), 1
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == '\\' else 1
            j = min(j + 1, n)
        elif c == '#':
            m = re.match(r'#\[(=*)\[', text[i:])
            if m:
                end = text.find(']' + m.group(1) + ']', i)
                j = n if end < 0 else end + len(m.group(1)) + 2
            else:
                j = text.find('\n', i)
                j = n if j < 0 else j
            pieces.append(Piece('comment', line, text[i:j]))
        elif c == '[' and re.match(r'\[(=*)\[', text[i:]):
            m = re.match(r'\[(=*)\[', text[i:])
            end = text.find(']' + m.group(1) + ']', i)
            j = n if end < 0 else end + len(m.group(1)) + 2
        else:
            j = i + 1
        line += text.count('\n', i, j)
        i = j
    return pieces


def _shell_comments(text):
    pieces = []
    heredoc = None
    for no, raw in enumerate(text.split('\n'), 1):
        if heredoc is not None:
            if raw.strip() == heredoc:
                heredoc = None
            continue
        quote = None
        i = 0
        while i < len(raw):
            c = raw[i]
            if quote:
                if c == '\\' and quote == '"':
                    i += 2
                    continue
                if c == quote:
                    quote = None
            elif c in '"\'':
                quote = c
            elif c == '\\':
                i += 2
                continue
            elif c == '#' and (i == 0 or raw[i - 1] in ' \t;|&('):
                pieces.append(Piece('comment', no, raw[i:]))
                break
            i += 1
        m = re.search(r'<<-?\s*[\'"]?(\w+)[\'"]?', raw)
        if m and not raw.lstrip().startswith('#'):
            heredoc = m.group(1)
    return pieces


def _hash_line_comments(text, kind):
    """# comments of Kconfig, YAML, .conf, .options (outside quotes) and .bridge (whole lines)."""
    pieces = []
    for no, raw in enumerate(text.split('\n'), 1):
        if kind == 'bridge':
            if raw.lstrip().startswith('#'):
                pieces.append(Piece('comment', no, raw.lstrip()))
            continue
        quote = None
        for i, c in enumerate(raw):
            if quote:
                if c == quote:
                    quote = None
            elif c in '"\'' and kind != 'conf':
                quote = c
            elif c == '"':
                quote = c
            elif c == '#' and (i == 0 or kind != 'yaml' or raw[i - 1] in ' \t'):
                pieces.append(Piece('comment', no, raw[i:]))
                break
    return pieces


def _python_comments(text):
    """# comments and docstrings, the strings that stand as statements of their own."""
    pieces = []
    try:
        prev = tokenize.NEWLINE
        for tok in tokenize.generate_tokens(io.StringIO(text).readline):
            if tok.type == tokenize.COMMENT:
                pieces.append(Piece('comment', tok.start[0], tok.string))
            elif tok.type == tokenize.STRING and prev in (tokenize.NEWLINE, tokenize.INDENT,
                                                          tokenize.DEDENT, tokenize.NL):
                pieces.append(Piece('comment', tok.start[0], tok.string))
            if tok.type not in (tokenize.COMMENT, tokenize.NL):
                prev = tok.type
    except (tokenize.TokenError, SyntaxError, IndentationError):
        return _hash_line_comments(text, 'kconfig')
    return pieces


def comments(text, kind):
    """The comments of a file of the given kind (see check.py's file kinds)."""
    if kind in ('c', 'h', 'dts', 'proto'):
        return [p for p in scan_c(text)[0] if p.kind == 'comment']
    if kind == 'cmake':
        return _cmake_comments(text)
    if kind == 'shell':
        return _shell_comments(text)
    if kind == 'python':
        return _python_comments(text)
    if kind == 'kconfig':
        # Help texts are prose, not code: a # in one is no comment
        helps = {no for e in kconfig_entries(text) for no, _ in e.help_lines}
        return [p for p in _hash_line_comments(text, kind) if p.line not in helps]
    if kind in ('yaml', 'conf', 'bridge', 'options'):
        return _hash_line_comments(text, kind)
    return []


LOG_CALL = re.compile(r'\bLOG_(?:ERR|WRN|INF|DBG|HEXDUMP_(?:ERR|WRN|INF|DBG))\s*\(')


def log_strings(text, pieces=None, code_nc=None):
    """The string literals passed to Zephyr's (or osal's) log macros in a C file."""
    if pieces is None:
        pieces, code_nc, _ = scan_c(text)
    strings = {}
    for p in pieces:
        if p.kind == 'string':
            strings.setdefault(p.line, []).append(p)
    out = []
    for m in LOG_CALL.finditer(code_nc):
        depth, j = 1, m.end()
        while j < len(code_nc) and depth:
            if code_nc[j] == '(':
                depth += 1
            elif code_nc[j] == ')':
                depth -= 1
            elif code_nc[j] == '"':
                k = j + 1
                while k < len(code_nc) and code_nc[k] != '"':
                    k += 2 if code_nc[k] == '\\' else 1
                out.append(Piece('log', code_nc.count('\n', 0, j) + 1, code_nc[j:k + 1]))
                j = k
            j += 1
    return out


class KconfigEntry:
    """A config or menuconfig entry: its symbol, line, type and prompt, and its help text."""

    def __init__(self, symbol, line):
        self.symbol = symbol
        self.line = line
        self.type = None
        self.prompt = None
        self.help_lines = []


_KCONFIG_TYPES = ('bool', 'tristate', 'int', 'hex', 'string')
_KCONFIG_KEYWORDS = ('config', 'menuconfig', 'choice', 'endchoice', 'menu', 'endmenu', 'if',
                     'endif', 'comment', 'source', 'rsource', 'osource', 'orsource', 'mainmenu')


def kconfig_entries(text):
    """Every config and menuconfig entry of a Kconfig file, in order."""
    entries = []
    cur = None
    lines = text.split('\n')
    i = 0
    while i < len(lines):
        raw = lines[i]
        words = raw.split()
        first = words[0] if words else ''
        if first in _KCONFIG_KEYWORDS:
            cur = None
            if first in ('config', 'menuconfig') and len(words) > 1:
                cur = KconfigEntry(words[1], i + 1)
                entries.append(cur)
        elif cur is not None and first in _KCONFIG_TYPES:
            cur.type = first
            m = re.search(r'"((?:[^"\\]|\\.)*)"', raw)
            if m:
                cur.prompt = m.group(1)
        elif cur is not None and first == 'prompt':
            m = re.search(r'"((?:[^"\\]|\\.)*)"', raw)
            if m:
                cur.prompt = m.group(1)
        elif cur is not None and first in ('help', '---help---'):
            indent = None
            j = i + 1
            while j < len(lines):
                t = lines[j]
                if t.strip():
                    width = len(t.expandtabs(8)) - len(t.expandtabs(8).lstrip())
                    if indent is None:
                        indent = width
                    if width < indent or indent == 0:
                        break
                cur.help_lines.append((j + 1, t))
                j += 1
            # Blank lines after the text are not part of it
            while cur.help_lines and not cur.help_lines[-1][1].strip():
                cur.help_lines.pop()
            i = j
            continue
        i += 1
    return entries
