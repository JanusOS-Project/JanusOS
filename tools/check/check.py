#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/check/check.py [--root DIR] [--agents-root DIR] [--rule NAME]...
#                                        [PATH...]
#
# Checks the repository against the rules of its AGENTS.md files that a program can check, and
# prints one line for each place that breaks one:
#
#   file:line: rule-name: message (AGENTS.md: <directory of the AGENTS.md that states it>)
#
# It exits 1 if it printed any, 0 if not. PATH limits it to those files and directories, given
# from the root. --root checks another tree (another clone, a test's tree); --agents-root takes
# which paths are covered from another tree's AGENTS.md files, for a tree that has none of its
# own. --rule runs only the rules named. --list prints the rules.
#
# Skipped: third_party/, build/, .venv/, .west/, ref/, symbolic links, and, for external trees,
# paths outside the supplied rules. Always check our whole source tree by default. The rules themselves are in rules.py;
# the clang-format rule uses the release tools/setup.sh pins, from .venv; the checkpatch rule
# uses Zephyr's checkpatch.pl with its own .checkpatch.conf, from third_party/zephyr, which
# tools/setup.sh puts there. When either is not there, the check fails and says so.

import argparse
import os
import sys

# -I leaves the script's own directory out of the module path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import lex
import rules

TOOL_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SKIP_DIRS = {'third_party', 'build', '.venv', '.west', 'ref', '.git', 'node_modules',
             '__pycache__'}


def kind_of(name, first_line):
    """Which kind of source a file is, by its name or its #! line; None for the rest."""
    if name == 'AGENTS.md':
        return 'agents'
    if name == 'CMakeLists.txt' or name.endswith('.cmake'):
        return 'cmake'
    # What the fonts rule reads: language packs, stack and styles, family inputs, pages, fonts
    if name == 'family.in' or name.endswith('.txt'):
        return 'text'
    if name.startswith('Kconfig'):
        return 'kconfig'
    ext = os.path.splitext(name)[1]
    by_ext = {'.c': 'c', '.h': 'h', '.dts': 'dts', '.dtsi': 'dts', '.overlay': 'dts',
              '.conf': 'conf', '.bridge': 'bridge', '.yaml': 'yaml', '.yml': 'yaml', '.py': 'python',
              '.sh': 'shell', '.xml': 'xml', '.ttf': 'font', '.proto': 'proto',
              # What the watch keeps of a schema, for nanopb (companion/proto/)
              '.options': 'options'}
    if ext in by_ext:
        return by_ext[ext]
    if name.endswith('_defconfig'):
        return 'conf'
    if first_line.startswith('#!'):
        if 'python' in first_line:
            return 'python'
        if 'sh' in first_line.split('/')[-1]:
            return 'shell'
    return None


class File:
    """A file to check, with what the rules ask of it worked out once."""

    def __init__(self, root, path, kind):
        self.path = path
        self.kind = kind
        with open(os.path.join(root, path), encoding='utf-8', errors='replace') as fp:
            self.text = fp.read()
        self._scan = None
        self._comments = None
        self._logs = None
        self._kconfig = None

    def _c(self):
        if self._scan is None:
            self._scan = lex.scan_c(self.text)
        return self._scan

    def code_nc(self):
        return self._c()[1]

    def code_bare(self):
        return self._c()[2]

    def comments(self):
        if self._comments is None:
            if self.kind in ('c', 'h', 'dts'):
                self._comments = [p for p in self._c()[0] if p.kind == 'comment']
            else:
                self._comments = lex.comments(self.text, self.kind)
        return self._comments

    def log_strings(self):
        if self._logs is None:
            pieces, code_nc, _ = self._c()
            self._logs = lex.log_strings(self.text, pieces, code_nc)
        return self._logs

    def kconfig(self):
        if self._kconfig is None:
            self._kconfig = lex.kconfig_entries(self.text)
        return self._kconfig

    def kconfig_defined(self):
        """The entries, and the X_LOG_LEVEL each `module = X` with the log template defines."""
        out = list(self.kconfig())
        module = None
        for no, raw in enumerate(self.text.split('\n'), 1):
            s = raw.strip()
            if s.startswith('module ') or s.startswith('module='):
                module = s.split('=', 1)[1].strip()
            elif 'Kconfig.template.log_config' in s and module:
                e = lex.KconfigEntry(module + '_LOG_LEVEL', no)
                e.type = 'int'
                e.help_lines = [(no, 'from the log template')]
                out.append(e)
                module = None
        return out


class Tree:
    """The tree checked, and the outside programs the rules run."""

    def __init__(self, root, agents_root):
        self.root = root
        self.agents_root = agents_root
        self.clang_format = None
        self.checkpatch = None

    def covered(self, rel_dir):
        """Whether an AGENTS.md covers a directory: its own, or one above it."""
        if self.agents_root is None:
            return True
        parts = [] if rel_dir in ('', '.') else rel_dir.split('/')
        for k in range(len(parts), -1, -1):
            if os.path.isfile(os.path.join(self.agents_root, *parts[:k], 'AGENTS.md')):
                return True
        return False

    def files(self, paths):
        """Every file to check under the given paths (relative to the root), in order."""
        out = []
        for start in paths:
            full = os.path.join(self.root, start)
            if os.path.isfile(full):
                walk = [(os.path.dirname(full), [], [os.path.basename(full)])]
            else:
                walk = os.walk(full)
            for d, dirs, names in walk:
                rel_d = os.path.relpath(d, self.root)
                rel_d = '' if rel_d == '.' else rel_d
                dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS and
                                 not os.path.islink(os.path.join(d, x)))
                if rel_d.split('/')[0] in SKIP_DIRS or not self.covered(rel_d):
                    continue
                for name in sorted(names):
                    p = os.path.join(d, name)
                    if os.path.islink(p) or not os.path.isfile(p):
                        continue
                    try:
                        with open(p, encoding='utf-8', errors='replace') as fp:
                            first = fp.readline()
                    except OSError:
                        continue
                    kind = kind_of(name, first)
                    if kind:
                        out.append((os.path.join(rel_d, name), kind))
        return sorted(set(out))


def main():
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument('--root', default=TOOL_ROOT)
    ap.add_argument('--agents-root')
    ap.add_argument('--rule', action='append')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('paths', nargs='*')
    args = ap.parse_args()

    if args.list:
        for r in rules.ALL:
            print(r.name)
        return 0
    names = {r.name for r in rules.ALL}
    for n in args.rule or ():
        if n not in names:
            print('check: no rule %s (--list)' % n, file=sys.stderr)
            return 2

    root = os.path.abspath(args.root)
    coverage = os.path.abspath(args.agents_root) if args.agents_root else None
    tree = Tree(root, coverage if root == TOOL_ROOT else coverage or root)
    active = [r() for r in rules.ALL if not args.rule or r.name in args.rule]
    failed = False
    if any(r.name == 'clang-format' for r in active):
        tree.clang_format, why = rules.find_clang_format(TOOL_ROOT)
        if why:
            print('check: clang-format: %s' % why)
            failed = True
    if any(r.name == 'checkpatch' for r in active):
        tree.checkpatch, why = rules.find_checkpatch(root, TOOL_ROOT)
        if why:
            print('check: checkpatch: %s' % why)
            failed = True

    paths = [os.path.relpath(os.path.join(root, p), root) for p in args.paths] or ['.']
    chosen = set(tree.files(paths))
    whole = any(r.whole_tree for r in active) and paths != ['.']
    found = []
    for path, kind in sorted(set(tree.files(['.'])) | chosen) if whole else sorted(chosen):
        f = File(root, path, kind)
        for r in active:
            if kind in r.kinds and ((path, kind) in chosen or r.whole_tree):
                for line, msg in r.file(f):
                    found.append((path, line, r.name, msg, r.agents_for(path)))
    for r in active:
        for path, line, msg in r.finish(tree):
            found.append((path, line, r.name, msg, r.agents_for(path)))
    # What a whole-tree rule found outside the paths given
    in_chosen = {p for p, _ in chosen}
    found = [x for x in found if x[0] in in_chosen]

    for path, line, name, msg, agents in sorted(set(found)):
        print(rules._ascii('%s:%d: %s: %s (AGENTS.md: %s)' % (path, line, name, msg, agents)))
    return 1 if found or failed else 0


if __name__ == '__main__':
    sys.exit(main())
