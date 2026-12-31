#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: imported by check.py, not run on its own.
#
# The rules check.py runs, one class each. A rule looks at the files of the kinds it names, one
# at a time (file()), and may look at what it gathered from all of them at the end (finish()).
# Each yields (path, line, message); check.py adds the rule's name and its AGENTS.md.

import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import lex

# The one person every file names, in its header; the words of the name are what no-people
# looks for everywhere else
COPYRIGHT = 'Copyright (c) 2026 Troy Mitchell <me@troy-y.org>'
SPDX = 'SPDX-License-Identifier: GPL-3.0-only'

# Kinds whose comments the comment rules read
COMMENTED = ('c', 'h', 'dts', 'cmake', 'kconfig', 'conf', 'bridge', 'python', 'shell', 'proto',
             'options')
C_KINDS = ('c', 'h')


def _ascii(s):
    """s as the tool prints it: ASCII, anything else as an escape."""
    return s.encode('ascii', 'backslashreplace').decode('ascii')


def _under(path, dirs):
    return any(path == d.rstrip('/') or path.startswith(d) for d in dirs)


class Rule:
    name = ''
    kinds = ()
    # The AGENTS.md that states the rule: a directory, '.' for the root one
    agents = '.'
    # Whether a file's breaks depend on other files: such a rule reads the whole tree even when
    # check.py is given paths, and only what it finds in those is printed
    whole_tree = False

    def agents_for(self, path):
        return self.agents

    def file(self, f):
        return ()

    def finish(self, tree):
        return ()


def _prose(f):
    """(line, text, what) of everything a file says in words: comments, help texts, log lines."""
    if f.kind in COMMENTED:
        for p in f.comments():
            for no, t in p.lines():
                yield no, t, 'comment'
    if f.kind == 'kconfig':
        for e in f.kconfig():
            for no, t in e.help_lines:
                yield no, t, 'help text'
    if f.kind in C_KINDS:
        for p in f.log_strings():
            for no, t in p.lines():
                yield no, t, 'log line'
    if f.kind == 'agents':
        for no, t in enumerate(f.text.split('\n'), 1):
            yield no, t, 'line'


class CommentAscii(Rule):
    name = 'comment-ascii'
    kinds = COMMENTED

    def file(self, f):
        for p in f.comments():
            for no, t in p.lines():
                bad = sorted({c for c in t if ord(c) > 127})
                if bad:
                    chars = ', '.join('U+%04X' % ord(c) for c in bad)
                    yield no, 'non-ASCII character in a comment (%s)' % chars
        if f.kind == 'kconfig':
            for e in f.kconfig():
                for no, t in e.help_lines:
                    bad = sorted({c for c in t if ord(c) > 127})
                    if bad:
                        chars = ', '.join('U+%04X' % ord(c) for c in bad)
                        yield no, 'non-ASCII character in help text (%s)' % chars


class HowFound(Rule):
    """Words that tell how a fact was learnt rather than the fact itself."""

    name = 'how-found'
    kinds = COMMENTED
    # (pattern, why it is in the list, whether a match in double quotes is let through). A
    # quoted one is text the user sees, the watch's menu item "Restore vendor firmware", quoted
    # by the comments about it: the name of the thing, not a source
    WORDS = [
        (r'disassembl', 'reading machine code is how a fact was learnt, not the fact', False),
        (r'decompil', 'decompiling is how a fact was learnt, not the fact', False),
        (r'reverse[- ]?engineer', 'names how a fact was learnt', False),
        (r'\bghidra\b', 'a disassembler: names how a fact was learnt', False),
        (r'\bdump(?:ed)? (?:of|from) the (?:vendor|stock|original)',
         'a copy of the vendor\'s flash is where a fact was read, not the fact', False),
        (r'\b(?:vendor|stock|firmware)(?:\'s)? dumps?\b',
         'a copy of the vendor\'s flash is where a fact was read, not the fact', False),
        (r'原厂', 'the term for the vendor\'s firmware as a source of facts', False),
        (r'\bvendor(?:\'s)? (?:own )?firmware\b',
         'the vendor\'s firmware given as a source or a reason; the tree says '
         '"the watch\'s own firmware" for the thing itself', True),
        (r'\bstock firmware\b',
         'the vendor\'s firmware given as a source or a reason; the tree says '
         '"the watch\'s own firmware" for the thing itself', True),
    ]
    QUOTED = re.compile(r'"[^"]*"')

    def __init__(self):
        self.res = [(re.compile(p, re.I), why, q) for p, why, q in self.WORDS]

    def file(self, f):
        for no, t, what in _prose(f):
            # A log line is all in quotes: only quotes inside it count
            body = t.strip()[1:-1] if what == 'log line' else t
            quoted = [m.span() for m in self.QUOTED.finditer(body)]
            for r, why, may_quote in self.res:
                for m in r.finditer(body):
                    if may_quote and any(a <= m.start() and m.end() <= b for a, b in quoted):
                        continue
                    yield no, '"%s" in a %s: %s' % (_ascii(m.group(0)), what, why)
                    break


class NoPeople(Rule):
    """
    A person named, or a person who decided, asked, told or said something. The words are the
    tree's own for what code does ("the gui thread is told", "as asked"), so they count only
    with a person as their subject or agent: we, I, you, the user, or the copyright holder.
    Internal numbers have the shape of chip, register and pin names (R08, PA27, M33): they are
    left to review.
    """

    name = 'no-people'
    kinds = COMMENTED + ('agents',)
    VERBS = r'(?:decided|asked|told|said|decides|asks|tells|says)'

    def __init__(self):
        holder = re.match(r'Copyright \(c\) \d+ ([^<]+)<', COPYRIGHT).group(1).split()
        self.names = re.compile(r'(?<![A-Za-z0-9])(%s)(?![A-Za-z0-9])' % '|'.join(holder),
                                re.I)
        people = r'(?:we|I|you|the user|%s)' % '|'.join(holder)
        # A person and the verb, with a few words between allowed (has, had, then, ...); or the
        # verb, then "by" and a person
        self.words = re.compile(
            r'\b%s\s+(?:(?:have|has|had|was|were|just|then|once|first|also|later)\s+)*%s\b'
            r'|\b%s\s+(?:for\s+)?by\s+(?:us|me|you|the user|%s)\b'
            % (people, self.VERBS, self.VERBS, '|'.join(holder)), re.I)

    def file(self, f):
        for no, t, what in _prose(f):
            if COPYRIGHT in t:
                continue
            m = self.names.search(t)
            if m:
                yield no, 'a person named in a %s ("%s")' % (what, _ascii(m.group(0)))
            m = self.words.search(t)
            if m:
                yield no, '"%s" in a %s: say what is and why, not who decided or asked' % (
                    _ascii(m.group(0)), what)


class Hal(Rule):
    name = 'hal'
    kinds = C_KINDS
    # The first stage of a RAM boot runs before any driver
    ALLOWED = ('drivers/', 'ports/', 'tests/', 'tools/ramboot/stage1/', 'zephyr/patches/')
    PAT = re.compile(r'bf0_hal\.h|["</]register\.h|\bhwp_\w*')

    def file(self, f):
        # jbm/ has its own check at configure time (cmake/jbm_layer_check.cmake)
        if _under(f.path, self.ALLOWED + ('jbm/',)):
            return
        code = f.code_nc()
        for m in self.PAT.finditer(code):
            yield (code.count('\n', 0, m.start()) + 1,
                   'the SiFli HAL (%s) outside %s' % (m.group(0).lstrip('"</'),
                                                      ', '.join(self.ALLOWED)))


class FlashWrite(Rule):
    name = 'flash-write'
    kinds = C_KINDS
    CALLS = ('region_write', 'region_erase', 'region_restore_write', 'region_restore_erase',
             'flash_area_write', 'flash_area_erase', 'boot_rec_append', 'ftab_write',
             'ftab_install', 'nand_early_write', 'nand_early_erase', 'flash_write',
             'flash_erase')
    ALLOWED = ('jbm/jobs/', 'jbm/guard/', 'boot/', 'drivers/', 'services/storage/',
               'services/confirm/', 'tests/', 'tools/')
    PAT = re.compile(r'\b(%s)\s*\(' % '|'.join(CALLS))

    def agents_for(self, path):
        return 'jbm' if path.startswith('jbm/') else '.'

    def file(self, f):
        if _under(f.path, self.ALLOWED):
            return
        code = f.code_bare()
        for m in self.PAT.finditer(code):
            yield (code.count('\n', 0, m.start()) + 1,
                   '%s() writes the flash outside %s' % (m.group(1), ', '.join(self.ALLOWED)))


class KconfigHelp(Rule):
    name = 'kconfig-help'
    kinds = ('kconfig',)

    def file(self, f):
        for e in f.kconfig():
            # An entry with no type only changes another one's default
            if e.type and not any(t.strip() for _, t in e.help_lines):
                yield e.line, 'config %s has no help text' % e.symbol


class KconfigName(Rule):
    """
    Options named by their owner: JBM_ in jbm/, BOARD_ in boards/ (and the boards' log
    level), a driver's Zephyr class in drivers/<class>/ (JANUS_NAND_ for the raw NAND), JANUS_
    everywhere else; and none of the names the drivers' options were renamed from.
    """

    name = 'kconfig-name'
    kinds = ('kconfig', 'c', 'h', 'conf', 'cmake', 'dts', 'yaml', 'python', 'bridge', 'shell')
    DRIVER_CLASS = {'nand': ('JANUS_NAND_',), 'charger': ('CHARGER_', 'EMUL_'),
                    'retained_mem': ('RETAINED_MEM_',)}
    # Zephyr's own naming, wherever the option is: the kernel heap sums these
    ANYWHERE = ('HEAP_MEM_POOL_ADD_SIZE_',)
    # The module's own switch (Kconfig at the top), which no layer owns
    MODULE = 'JANUS'
    # The drivers' old names, and what they are named now. JANUS_NAND_LOG_LEVEL is not among
    # them: the raw NAND's options keep the JANUS_NAND_ prefix (drivers/AGENTS.md)
    RENAMED = [
        ('JANUS_NAND_BBM_INIT_PRIORITY', 'FLASH_NAND_BBM_INIT_PRIORITY'),
        ('JANUS_NAND_BBM_TEST_FAIL_ERASES', 'FLASH_NAND_BBM_TEST_FAIL_ERASES'),
        ('JANUS_NAND_BBM_LOG_LEVEL', 'FLASH_LOG_LEVEL'),
        ('JANUS_NAND_BBM', 'FLASH_NAND_BBM'),
        ('JANUS_SF32LB_NAND_CHIPS', 'JANUS_NAND_SF32LB_CHIPS'),
        ('JANUS_SF32LB_NAND_DRY_RUN', 'JANUS_NAND_SF32LB_MPI_DRY_RUN'),
        ('JANUS_SF32LB_NAND_NOT_KNOWN', 'JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN'),
        ('JANUS_NAND_SF32LB_MPI_NOT_KNOWN', 'JANUS_NAND_SF32LB_MPI_TEST_NOT_KNOWN'),
        ('JANUS_SF32LB_NAND_INIT_PRIORITY', 'JANUS_NAND_SF32LB_MPI_INIT_PRIORITY'),
        ('JANUS_SF32LB_NAND', 'JANUS_NAND_SF32LB_MPI'),
        ('JANUS_SIM_NAND_ERASED_AT_BOOT', 'JANUS_NAND_SIM_ERASED_AT_BOOT'),
        ('JANUS_SIM_NAND_INIT_PRIORITY', 'JANUS_NAND_SIM_INIT_PRIORITY'),
        ('JANUS_SIM_NAND', 'JANUS_NAND_SIM'),
        ('JANUS_PSRAM_LOG_LEVEL', 'MEMC_LOG_LEVEL'),
        ('JANUS_LCDC_LOG_LEVEL', 'MSPI_LOG_LEVEL'),
        ('JANUS_CHARGER_LOG_LEVEL', 'CHARGER_LOG_LEVEL'),
        ('JANUS_HAPTICS_LOG_LEVEL', 'HAPTICS_LOG_LEVEL'),
    ]

    def __init__(self):
        self.old = re.compile(r'(?<![A-Za-z0-9_])(?:CONFIG_)?(%s)(?![A-Za-z0-9_])'
                              % '|'.join(o for o, _ in self.RENAMED))
        self.new = dict(self.RENAMED)

    def agents_for(self, path):
        return 'drivers' if path.startswith('drivers/') else '.'

    def prefixes(self, path):
        parts = path.split('/')
        if parts[0] == 'jbm':
            return ('JBM_',)
        if parts[0] == 'boards':
            # Zephyr's for a board's options; a board's log module has the log level every
            # module of ours has (log-module)
            return ('BOARD_', 'JANUS_BOARD_LOG_LEVEL')
        if parts[0] == 'drivers':
            if len(parts) < 3:
                return None
            cls = parts[1]
            return self.DRIVER_CLASS.get(cls, (cls.upper() + '_', 'EMUL_'))
        return ('JANUS_',)

    def file(self, f):
        if f.kind == 'kconfig':
            for e in f.kconfig_defined():
                if not e.type or e.symbol.startswith(self.ANYWHERE) or (
                        f.path == 'Kconfig' and e.symbol == self.MODULE):
                    continue
                want = self.prefixes(f.path)
                if want is None:
                    if e.symbol.startswith('JANUS_'):
                        yield e.line, ('%s: a driver\'s option takes Zephyr\'s naming, not JANUS_'
                                       % e.symbol)
                elif not e.symbol.startswith(want):
                    yield e.line, '%s: options here are named %s*' % (e.symbol,
                                                                      '* or '.join(want))
        # This tool names them, in the table above and in its tests
        if f.path.startswith('tools/check/'):
            return
        for no, t in enumerate(f.text.split('\n'), 1):
            for m in self.old.finditer(t):
                yield no, '%s was renamed %s' % (m.group(1), self.new[m.group(1)])


class LogModule(Rule):
    """
    A log module's level is a Kconfig option named after it (JANUS_<MODULE>_LOG_LEVEL, JBM's
    JBM_<MODULE>_LOG_LEVEL), defined under the same top directory as the module; a driver's may
    be its Zephyr class's. Every declaration names the same level as the registration.
    """

    name = 'log-module'
    kinds = ('c', 'h', 'kconfig')
    whole_tree = True
    PAT = re.compile(r'\b(LOG_MODULE_REGISTER|LOG_MODULE_DECLARE|MODULE)\(\s*(\w+)\s*,\s*(\w+)\s*\)')

    def __init__(self):
        self.uses = {}
        self.defined = {}

    def file(self, f):
        if f.kind == 'kconfig':
            for e in f.kconfig_defined():
                if e.type:
                    self.defined.setdefault(e.symbol, []).append(f.path)
            return ()
        code = f.code_nc()
        for m in self.PAT.finditer(code):
            line_start = code.rfind('\n', 0, m.start()) + 1
            if code[line_start:m.start()].lstrip().startswith('#'):
                continue
            if m.group(1) == 'MODULE' and f.path != 'osal/zephyr/log.c':
                continue
            no = code.count('\n', 0, m.start()) + 1
            self.uses.setdefault(m.group(2), []).append((f.path, no, m.group(1), m.group(3)))
        return ()

    @staticmethod
    def _top(path):
        return path.split('/')[0]

    def finish(self, tree):
        for mod, uses in sorted(self.uses.items()):
            regs = [u for u in uses if u[2] != 'LOG_MODULE_DECLARE']
            levels = {u[3] for u in regs} or {u[3] for u in uses}
            for path, no, how, level in uses:
                if not re.fullmatch(r'CONFIG_\w+_LOG_LEVEL', level) or \
                        level == 'CONFIG_LOG_DEFAULT_LEVEL':
                    yield path, no, ('module %s: its level %s is not an option of its own '
                                     '(CONFIG_..._LOG_LEVEL)' % (mod, level))
                elif how == 'LOG_MODULE_DECLARE' and regs and level not in levels:
                    yield path, no, 'module %s declared with %s, registered with %s' % (
                        mod, level, ', '.join(sorted(levels)))
            # The module's directories: where it is registered, or, registered in osal's table
            # for a layer that does not see Zephyr, where it is declared (tests aside)
            owners = [u[0] for u in regs if u[2] != 'MODULE'] or [
                u[0] for u in uses
                if u[2] == 'LOG_MODULE_DECLARE' and not u[0].startswith('tests/')]
            tops = {self._top(p) for p in owners}
            for path, no, how, level in regs:
                if not re.fullmatch(r'CONFIG_\w+_LOG_LEVEL', level) or \
                        level == 'CONFIG_LOG_DEFAULT_LEVEL':
                    continue
                sym = level[len('CONFIG_'):]
                if tops == {'drivers'}:
                    cls = path.split('/')[1].upper() if path.count('/') > 1 else ''
                    if sym == cls + '_LOG_LEVEL' or any(
                            d.startswith('drivers/') for d in self.defined.get(sym, [])):
                        continue
                    yield path, no, ('module %s: a driver\'s level is its Zephyr class\'s '
                                     '(CONFIG_%s_LOG_LEVEL) or its own option in drivers/'
                                     % (mod, cls))
                    continue
                if mod == 'jbm':
                    want = 'JBM_LOG_LEVEL'
                elif mod.startswith('jbm_'):
                    want = 'JBM_%s_LOG_LEVEL' % mod[4:].upper()
                else:
                    want = 'JANUS_%s_LOG_LEVEL' % mod.upper()
                if sym != want:
                    yield path, no, 'module %s takes its level from %s, not CONFIG_%s' % (
                        mod, level, want)
                where = self.defined.get(sym, [])
                if not where:
                    yield path, no, 'module %s: %s is defined in none of our Kconfig files' % (
                        mod, level)
                elif not any(self._top(d) in tops for d in where):
                    yield path, no, 'module %s: %s is defined in %s, not in %s' % (
                        mod, level, ', '.join(sorted(where)),
                        ' or '.join(t + '/' for t in sorted(tops)))


class PublicHeader(Rule):
    """A layer's public header is <layer>/include/<layer>/...: included as "<layer>/x.h"."""

    name = 'public-header'
    kinds = ('h',)
    agents = 'cmake'
    # Where the include path is not the directory's own path, as its AGENTS.md says
    PREFIX = {'drivers': 'janus/drivers/', 'runtime/abi': 'runtime/'}

    def file(self, f):
        if '/include/' not in f.path:
            return
        layer, rest = f.path.split('/include/', 1)
        want = self.PREFIX.get(layer, layer + '/')
        if not rest.startswith(want):
            yield 1, 'a public header of %s/ belongs in %s/include/%s' % (layer, layer, want)


class _Decl:
    def __init__(self, what, name, line, doc, params=(), returns=False):
        self.what = what
        self.name = name
        self.line = line
        self.doc = doc
        self.params = params
        self.returns = returns
        # Inside a Doxygen member group (/** @{ */ .. /** @} */) under an @name heading
        self.group = False


def _c_tokens(text):
    """Tokens of a C header: (kind, text, line), comments and preprocessor lines included."""
    toks = []
    i, n, line = 0, len(text), 1
    at_line_start = True
    while i < n:
        c = text[i]
        if c == '\n':
            line += 1
            i += 1
            at_line_start = True
            continue
        if c in ' \t\r\f\v':
            i += 1
            continue
        if c == '/' and text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            toks.append(('comment', text[i:j], line))
        elif c == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            toks.append(('comment', text[i:j], line))
        elif c == '#' and at_line_start:
            j = i
            while True:
                k = text.find('\n', j)
                if k < 0:
                    k = n
                    break
                if text[k - 1] == '\\':
                    j = k + 1
                    continue
                break
            # Comments inside the directive are not part of it, but a trailing /**< */ is the
            # macro's own
            trail = re.search(r'/\*\*<.*?\*/', text[i:k], flags=re.S)
            if trail:
                toks.append(('comment', trail.group(0), line))
            body = re.sub(r'/\*.*?\*/', ' ', text[i:k], flags=re.S)
            body = re.sub(r'//.*', '', body)
            toks.append(('pp', body, line))
            j = k
        elif c in '"\'':
            j = i + 1
            while j < n and text[j] != c and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j + 1, n)
            toks.append(('str', text[i:j], line))
        elif c.isalpha() or c == '_':
            j = i
            while j < n and (text[j].isalnum() or text[j] == '_'):
                j += 1
            toks.append(('id', text[i:j], line))
        elif c.isdigit():
            j = i
            while j < n and (text[j].isalnum() or text[j] in '._'):
                j += 1
            toks.append(('num', text[i:j], line))
        else:
            j = i + 3 if text.startswith('...', i) else i + 1
            toks.append(('op', text[i:j], line))
        line += text.count('\n', i, j)
        at_line_start = False
        i = j
    return toks


def _strip_attributes(stmt):
    out = []
    i = 0
    while i < len(stmt):
        t = stmt[i]
        if t[0] == 'id' and t[1] in ('__attribute__', '__attribute', '__declspec'):
            i += 1
            depth = 0
            while i < len(stmt):
                if stmt[i][1] == '(':
                    depth += 1
                elif stmt[i][1] == ')':
                    depth -= 1
                    if depth == 0:
                        i += 1
                        break
                i += 1
            continue
        out.append(t)
        i += 1
    return out


def _param_names(tokens):
    """The names of a parameter list's parameters (tokens between its parentheses)."""
    params, cur, depth = [], [], 0
    for t in tokens + [('op', ',', 0)]:
        if t[1] in '([{' and t[0] == 'op':
            depth += 1
        elif t[1] in ')]}' and t[0] == 'op':
            depth -= 1
        if t[1] == ',' and depth == 0:
            params.append(cur)
            cur = []
        else:
            cur.append(t)
    names = []
    for p in params:
        ids = [t[1] for t in p if t[0] == 'id']
        if not p or [t[1] for t in p] in (['void'], ['...']):
            continue
        # A function pointer: (*name)(...)
        for k in range(len(p) - 2):
            if p[k][1] == '(' and p[k + 1][1] == '*' and p[k + 2][0] == 'id':
                names.append(p[k + 2][1])
                break
        else:
            # The last name before any array bounds
            head = []
            for t in p:
                if t[1] == '[':
                    break
                head.append(t)
            hid = [t[1] for t in head if t[0] == 'id']
            if len(hid) >= 2 or (hid and any(t[1] == '*' for t in head)):
                names.append(hid[-1])
            elif ids and len(ids) == 1:
                # A type alone, no name
                pass
    return names


_QUALIFIERS = {'static', 'inline', 'extern', '__inline', '__inline__', '_Noreturn', 'const',
               'volatile', 'FUNC_NORETURN', '__syscall', 'ALWAYS_INLINE', '__deprecated'}


def header_decls(text):
    """What a header declares at file scope, each with the comment just before it."""
    toks = _c_tokens(text)
    decls = []
    doc = None
    group = 0
    guard = None
    stmt = []
    stmt_doc = None
    depth = 0
    extern_c = 0
    i = 0
    first_pp = []
    while i < len(toks):
        kind, s, line = toks[i]
        if kind == 'comment':
            if s.startswith('/**<'):
                # Belongs to the directive that follows it in the token list
                doc = s
                i += 1
                continue
            if depth == 0 and not stmt:
                if '@{' in s or '@}' in s:
                    group += s.count('@{') - s.count('@}')
                    doc = None
                else:
                    doc = s
            i += 1
            continue
        if kind == 'pp':
            first_pp.append(s)
            m = re.match(r'#\s*define\s+(\w+)', s)
            if m and depth == 0:
                name = m.group(1)
                if guard is None and len(first_pp) >= 2 and re.match(
                        r'#\s*ifndef\s+%s\b' % name, first_pp[-2]):
                    guard = name
                else:
                    decls.append(_Decl('macro', name, line, doc))
                    decls[-1].group = group > 0
            doc = None
            i += 1
            continue
        if depth == 0 and not stmt and kind == 'id' and s == 'extern' and i + 2 < len(toks) \
                and toks[i + 1][0] == 'str' and toks[i + 2][1] == '{':
            extern_c += 1
            i += 3
            doc = None
            continue
        if depth == 0 and not stmt and s == '}' and extern_c:
            extern_c -= 1
            i += 1
            continue
        if not stmt:
            stmt_doc = doc
        doc = None
        stmt.append(toks[i])
        if s == '{':
            depth += 1
        elif s == '}':
            depth -= 1
            if depth == 0:
                # A function's body ends its definition; a struct's is ended by its ;
                head = [t for t in stmt if t[1] != '{']
                j = next((k for k, t in enumerate(stmt) if t[1] == '{'), None)
                if j is not None and j > 0 and stmt[j - 1][1] == ')':
                    for d in _classify(stmt[:j], stmt_doc):
                        d.group = group > 0
                        decls.append(d)
                    stmt = []
        elif s == ';' and depth == 0:
            for d in _classify(stmt[:-1], stmt_doc):
                d.group = group > 0
                decls.append(d)
            stmt = []
        i += 1
    return decls


def _classify(stmt, doc):
    stmt = _strip_attributes(stmt)
    if not stmt:
        return []
    line = stmt[0][2]
    words = [t[1] for t in stmt]
    if words[0] == 'typedef':
        name = None
        for k in range(len(stmt) - 2):
            if stmt[k][1] == '(' and stmt[k + 1][1] == '*' and stmt[k + 2][0] == 'id':
                name = stmt[k + 2][1]
                break
        if name is None:
            depth = 0
            for t in stmt:
                if t[1] in '({[':
                    depth += 1
                elif t[1] in ')}]':
                    depth -= 1
                elif t[0] == 'id' and depth == 0:
                    name = t[1]
        return [_Decl('type', name or '?', line, doc)]
    # A declaration ahead, struct x;, is the type's elsewhere: it documents nothing
    if words[0] in ('struct', 'union', 'enum') and len(words) == 2:
        return []
    if words[0] in ('struct', 'union', 'enum') and '{' in words:
        name = stmt[1][1] if len(stmt) > 1 and stmt[1][0] == 'id' else '(anonymous)'
        if '{' in words and words[-1] != '}' and words[-1] not in ('{',):
            # struct x { ... } y; declares a variable too: still the type is what is documented
            pass
        return [_Decl('type', '%s %s' % (words[0], name), line, doc)]
    # A function: a name right before the first ( at depth 0, with a type before it
    for k, t in enumerate(stmt):
        if t[1] == '(':
            if k == 0 or stmt[k - 1][0] != 'id':
                return []
            name = stmt[k - 1][1]
            before = [x[1] for x in stmt[:k - 1]]
            if not before or before == ['extern']:
                # A macro used at file scope, NAME(...)
                return []
            depth, j = 0, k
            while j < len(stmt):
                if stmt[j][1] == '(':
                    depth += 1
                elif stmt[j][1] == ')':
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            params = _param_names(stmt[k + 1:j])
            ret = [w for w in before if w not in _QUALIFIERS]
            returns = not (ret == ['void'])
            return [_Decl('function', name, line, doc, params, returns)]
        if t[1] in ('=', '['):
            return []
    return []


class Doxygen(Rule):
    """
    A public header's Doxygen: its own @file @brief block; for each function a comment with
    @brief, @param for each parameter and @return or @retval when it returns something; for
    each type and macro a /** */ comment (or a trailing /**< */), whose first sentence is its
    brief.
    """

    name = 'doxygen'
    kinds = ('h',)

    def file(self, f):
        if '/include/' not in f.path:
            return
        docs = [p.text for p in f.comments() if p.text.startswith(('/**', '/*!'))]
        if not any('@file' in d and '@brief' in d for d in docs):
            yield 1, 'a public header without a /** @file @brief */ block'
        seen = set()
        for d in header_decls(f.text):
            # The other branch of an #if (a stub without the feature) is the same declaration,
            # documented where it first is
            if (d.what, d.name) in seen:
                continue
            seen.add((d.what, d.name))
            text = d.doc if d.doc and d.doc.startswith(('/**', '/*!', '///')) else ''
            if not text:
                if d.group:
                    yield d.line, ('%s %s: only its @name group says what it is, no /** */ of '
                                   'its own' % (d.what, d.name))
                else:
                    yield d.line, '%s %s has no Doxygen comment' % (d.what, d.name)
                continue
            if d.what != 'function':
                continue
            if '@brief' not in text:
                yield d.line, 'function %s: its /** */ comment has no @brief' % d.name
                continue
            for p in d.params:
                if not re.search(r'@param(?:\[[a-z, ]+\])?\s+%s\b' % re.escape(p), text):
                    yield d.line, 'function %s: no @param for %s' % (d.name, p)
            if d.returns and not re.search(r'@(?:return|returns|retval)\b', text):
                yield d.line, 'function %s: no @return or @retval' % d.name


class FileHeader(Rule):
    name = 'file-header'
    kinds = ('c', 'h', 'dts', 'cmake', 'kconfig', 'conf', 'bridge', 'yaml', 'python', 'shell',
             'proto', 'options')

    def agents_for(self, path):
        return 'tools' if path.startswith('tools/') and path.endswith('.py') else '.'

    def file(self, f):
        lines = f.text.split('\n')
        if f.kind == 'c':
            yield from self._block(lines, '// ' + SPDX, False)
        elif f.kind in ('h', 'dts'):
            yield from self._block(lines, '/* %s */' % SPDX, True)
        else:
            yield from self._lines(lines, f.kind, '//' if f.kind == 'proto' else '#')

    def _block(self, lines, spdx, doc_may_follow):
        if not lines or lines[0].strip() != spdx:
            if lines and 'SPDX-License-Identifier' in lines[0]:
                yield 1, 'the SPDX line is not "%s"' % spdx
            else:
                yield 1, 'no SPDX line first ("%s")' % spdx
            return
        if len(lines) < 3 or lines[1].strip() != '/*':
            yield 2, 'no /* block with the copyright line after the SPDX line'
            return
        end = next((k for k in range(1, len(lines)) if '*/' in lines[k]), len(lines) - 1)
        block = lines[2:end + 1]
        if not any(l.strip() == '* ' + COPYRIGHT for l in block):
            yield 3, 'no copyright line "%s" in the header block' % COPYRIGHT
            return
        k = next(k for k, l in enumerate(block) if l.strip() == '* ' + COPYRIGHT)
        said = [l for l in block[k + 1:] if l.strip() not in ('*', '*/', '')]
        if said:
            return
        rest = '\n'.join(lines[end + 1:end + 40]).lstrip()
        if doc_may_follow and rest.startswith('/**') and '@brief' in rest.split('*/')[0]:
            return
        # There, but not where AGENTS.md puts it: a message of its own
        if rest.startswith('/*') and rest.split('*/')[0].strip('/* \n'):
            at = next(k for k in range(end + 1, len(lines)) if lines[k].strip())
            yield at + 1, 'what the file is for is in a /* */ block of its own, not the ' \
                           'copyright block'
            return
        yield 3, 'the header block does not say what the file is for'

    def _lines(self, lines, kind, mark):
        """A header of whole-line comments, each behind mark."""
        k = 0
        if lines and lines[0].startswith('#!'):
            k = 1
        if len(lines) <= k or lines[k].strip() != '%s %s' % (mark, SPDX):
            if len(lines) > k and 'SPDX-License-Identifier' in lines[k]:
                yield k + 1, 'the SPDX line is not "%s %s"' % (mark, SPDX)
            else:
                yield k + 1, 'no SPDX line first ("%s %s")' % (mark, SPDX)
            return
        if len(lines) <= k + 1 or lines[k + 1].strip() != '%s %s' % (mark, COPYRIGHT):
            yield k + 2, 'no copyright line "%s %s" after the SPDX line' % (mark, COPYRIGHT)
            return
        j = k + 2
        said = False
        while j < len(lines) and lines[j].lstrip().startswith(mark):
            if lines[j].strip().lstrip(mark).strip():
                said = True
                break
            j += 1
        if not said and kind == 'python':
            # A docstring may say it instead
            rest = '\n'.join(lines[j:j + 3]).lstrip()
            said = rest.startswith(('"""', "'''"))
        if not said:
            yield k + 3, 'the header does not say what the file is for'


class _Batch(Rule):
    """A rule that runs an outside program over every C file at the end."""

    kinds = C_KINDS

    def __init__(self):
        self.paths = []

    def file(self, f):
        self.paths.append(f.path)
        return ()


class ClangFormat(_Batch):
    name = 'clang-format'

    def finish(self, tree):
        exe = tree.clang_format
        if exe is None:
            return
        out = []
        chunks = [self.paths[i:i + 40] for i in range(0, len(self.paths), 40)]

        def run(chunk):
            p = subprocess.run([exe, '--dry-run', '-Werror', '--style=file'] + chunk,
                               cwd=tree.root, capture_output=True, text=True,
                               errors='replace')
            return p.stderr

        with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
            for err in pool.map(run, chunks):
                for m in re.finditer(r'^(.+?):(\d+):\d+: (?:error|warning): code should be '
                                     r'clang-formatted', err, re.M):
                    out.append((m.group(1), int(m.group(2))))
        for path, no in sorted(set(out)):
            yield path, no, 'clang-format would change this (clang-format -i)'


class LineLength(Rule):
    name = 'line-length'
    kinds = C_KINDS + ('proto', 'options')

    def file(self, f):
        for no, t in enumerate(f.text.split('\n'), 1):
            width = len(t.expandtabs(8))
            if width > 100:
                yield no, '%d columns, more than 100' % width


class Checkpatch(_Batch):
    name = 'checkpatch'
    # Errors checkpatch gives on lines it misreads, let through by file, error type and the
    # line's text (stripped), not its number, so an edit elsewhere does not move them: (path,
    # type, line, why)
    EMPTY_ARG = ('an empty last argument of Zephyr\'s IF_ENABLED() or COND_CODE_1(), or of a '
                 'macro on them, which clang-format writes as ", )": checkpatch reads it as a '
                 'call\'s arguments')
    HOST_ONLY = ('_GNU_SOURCE opens the host libc\'s functions these files use (fopencookie and '
                 'others): they are built for the host and the simulator only, not the watch')
    LET_THROUGH = [
        ('drivers/flash/flash_map_to_end.c', 'SPACING',
         '(.fa_label = DT_PROP_OR(part, label, NULL), )) }, )', EMPTY_ARG),
        ('drivers/flash/flash_map_to_end.c', 'SPACING',
         '#define TO_END(part) IF_DEVICE(part, DT_PROP_OR(part, janus_to_end, 0), )', EMPTY_ARG),
        ('drivers/flash/flash_nand_bbm.c', 'SPACING',
         'IF_ENABLED(DT_PROP(node, read_only), ({ DT_REG_ADDR(node), DT_REG_SIZE(node) }, ))',
         EMPTY_ARG),
        ('drivers/mspi/mspi_sf32lb_lcdc.c', 'SPACING', '(, )) };))',
         'the separator "(,)" of DT_INST_FOREACH_PROP_ELEM_SEP(), which clang-format writes as '
         '"(, )": checkpatch reads it as a call\'s arguments'),
        ('tests/nand_chip/main.c', 'SPACING',
         'for (FT_CONST FLASH_RDID_TYPE_T *r = nand_cmd_id_pool[t];',
         'FT_CONST is a qualifier macro of the SiFli HAL\'s chip table (const or nothing): '
         'checkpatch takes the * after the type for a multiplication'),
        ('ports/host/bootcheck.c', 'API_DEFINE', '#define _GNU_SOURCE', HOST_ONLY),
        ('ports/host/serve.c', 'API_DEFINE', '#define _GNU_SOURCE /* fopencookie() */',
         HOST_ONLY),
        ('ports/host/sysflash.c', 'API_DEFINE', '#define _GNU_SOURCE', HOST_ONLY),
        ('ports/host/sysflash_bbm.c', 'API_DEFINE', '#define _GNU_SOURCE', HOST_ONLY),
        ('ports/mps2/bridge/bridge.c', 'API_DEFINE', '#define _GNU_SOURCE', HOST_ONLY),
    ]

    # The .c SPDX line, in the kernel's form (// SPDX-...), which AGENTS.md asks for; Zephyr's
    # checkpatch allows no C99 comment at all
    SPDX_C99 = '// ' + SPDX

    def finish(self, tree):
        exe = tree.checkpatch
        if exe is None:
            return
        # Its own directory, so that checkpatch finds the .checkpatch.conf of the Zephyr tree it
        # ships in, and the typedefs file that file names relative to it
        zdir = os.path.dirname(os.path.dirname(exe))
        chunks = [self.paths[i:i + 20] for i in range(0, len(self.paths), 20)]

        def run(chunk):
            p = subprocess.run(['perl', exe, '--no-tree', '--max-line-length=100', '--terse',
                                '--no-summary', '--show-types', '-f'] +
                               [os.path.join(tree.root, path) for path in chunk],
                               cwd=zdir, capture_output=True, text=True, errors='replace')
            return p.stdout

        out = []
        with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
            for text in pool.map(run, chunks):
                for m in re.finditer(r'^(.+?):(\d+): ERROR:([A-Z0-9_]+): (.*)$', text, re.M):
                    path = os.path.relpath(m.group(1), tree.root)
                    no, kind = int(m.group(2)), m.group(3)
                    if self._let_through(tree, path, no, kind):
                        continue
                    out.append((path, no, '%s: %s' % (kind, m.group(4))))
        for path, no, msg in sorted(set(out)):
            yield path, no, _ascii(msg)

    def _let_through(self, tree, path, no, kind):
        spdx = kind == 'C99_COMMENTS' and path.endswith('.c') and no == 1
        if not spdx and not any(p == path and k == kind for p, k, _, _ in self.LET_THROUGH):
            return False
        with open(os.path.join(tree.root, path), encoding='utf-8', errors='replace') as fp:
            lines = fp.read().split('\n')
        text = lines[no - 1].strip() if 0 < no <= len(lines) else None
        if spdx:
            return text == self.SPDX_C99
        return any(p == path and k == kind and t == text for p, k, t, _ in self.LET_THROUGH)


class Generated(Rule):
    """A generated source that is not what its generator makes from its inputs now."""

    name = 'generated'
    kinds = C_KINDS
    agents = 'tools'
    # Each generated file and its generator, from the root; the generator takes --check and
    # --root, and exits 0 when the file matches
    FILES = {'gui/text/emoji_table.c': 'tools/gen_emoji_table.py'}

    def __init__(self):
        self.seen = []

    def file(self, f):
        if f.path in self.FILES:
            self.seen.append(f.path)
        return ()

    def finish(self, tree):
        for path in self.seen:
            gen = self.FILES[path]
            if not os.path.isfile(os.path.join(tree.root, gen)):
                yield path, 1, 'made by %s, which is not there' % gen
                continue
            p = subprocess.run([sys.executable, '-I', os.path.join(tree.root, gen), '--check',
                                '--root', tree.root], capture_output=True, text=True,
                               errors='replace')
            if p.returncode != 0:
                why = (p.stderr.strip().splitlines() or ['exit %d' % p.returncode])[-1]
                yield path, 1, 'not what %s makes: %s' % (gen, _ascii(why))


class Fonts(Rule):
    """
    Font coverage (fonts.py): every text style of every language of every pack resolved with the
    font catalog of gui/fonts/; characters without a glyph, a lang.scripts script without a
    family or outside the supported set, a lineHeight below its fonts' envelope, a family the
    generator rejects, and the literals of every page. Packs, pages and fonts are its files.
    """

    name = 'fonts'
    kinds = ('text', 'xml', 'font')
    agents = 'assets'
    whole_tree = True

    def finish(self, tree):
        import fonts
        for path, line, msg in fonts.check(tree.root):
            yield path, line, _ascii(msg)


class Legible(Rule):
    """
    Text of the system's pages that is small or faint (legible.py), with the exceptions that are
    listed there.
    """

    name = 'legible'
    kinds = ('text', 'xml')
    agents = 'assets'
    whole_tree = True

    def finish(self, tree):
        import legible
        for path, line, msg in legible.check(tree.root):
            yield path, line, _ascii(msg)


ALL = [CommentAscii, HowFound, NoPeople, Hal, FlashWrite, KconfigHelp, KconfigName, LogModule,
       PublicHeader, FileHeader, Doxygen, ClangFormat, LineLength, Checkpatch, Generated, Fonts,
       Legible]


def find_clang_format(tool_root):
    """The pinned clang-format in .venv, its pin from tools/setup.sh: (path, None) or (None, why)."""
    exe = os.path.join(tool_root, '.venv', 'bin', 'clang-format')
    setup = os.path.join(tool_root, 'tools', 'setup.sh')
    m = re.search(r'clang-format==([0-9.]+)', open(setup, encoding='utf-8').read())
    if not m:
        return None, 'tools/setup.sh pins no clang-format'
    if not os.access(exe, os.X_OK):
        return None, '.venv/bin/clang-format not found: run tools/setup.sh'
    v = subprocess.run([exe, '--version'], capture_output=True, text=True).stdout
    if not re.search(r'version %s\b' % re.escape(m.group(1)), v):
        return None, ('.venv/bin/clang-format is not %s (tools/setup.sh): %s'
                      % (m.group(1), _ascii(v.strip())))
    return exe, None


def find_checkpatch(root, tool_root):
    """Zephyr's checkpatch.pl and the .checkpatch.conf it runs with: (path, None) or (None, why).

    From the tree checked, or from this repository when that tree has no Zephyr of its own (a
    test's tree): both come from tools/setup.sh.
    """
    for base in (root, tool_root):
        exe = os.path.join(base, 'third_party', 'zephyr', 'scripts', 'checkpatch.pl')
        if os.path.isfile(exe):
            break
    else:
        return None, 'no third_party/zephyr/scripts/checkpatch.pl: run tools/setup.sh'
    conf = os.path.join(base, 'third_party', 'zephyr', '.checkpatch.conf')
    if not os.path.isfile(conf):
        return None, 'no third_party/zephyr/.checkpatch.conf: run tools/setup.sh'
    if not shutil.which('perl'):
        return None, 'no perl to run third_party/zephyr/scripts/checkpatch.pl: run tools/setup.sh'
    return exe, None
