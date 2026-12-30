#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: prepare.py [--tag TAG] [--main REF] [--github FILE]
#
# Whether this tree can be released, looked at before anything is built. It changes nothing.
#
# With --tag, the release of that tag: it stops, exit status 1, unless
#   - the tag is v and a number of three parts, and main/Kconfig and jbm/Kconfig have that number;
#   - the tag is on the commit checked out, and no file differs from it;
#   - the number is higher than that of every other release's tag;
#   - changes.json says what is new in it, in as many lines in each language, and variants.json has
#     the address of the install page;
#   - the commit is on REF, main at the server, origin/main by default.
# Without it, a rehearsal: what can be known before there is a tag is checked the same way. A commit
# that is not on REF, for a release to be rehearsed on a branch, and an address that is not set yet
# are only said.
#
# --github FILE adds to FILE, a workflow's $GITHUB_OUTPUT, version, the version of what will be
# built without a variant, and release, true or false.

import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from release import Stop


def git(root, *args):
    r = subprocess.run(['git', '-C', root, *args], capture_output=True, text=True)
    return r.returncode, r.stdout.strip(), r.stderr.strip()


def must(root, *args):
    rc, out, err = git(root, *args)
    if rc != 0:
        raise Stop('git %s: %s' % (' '.join(args), err or rc))
    return out


def number_of_tag(tag):
    n = tag[1:] if tag.startswith('v') else ''
    return n if release.NUMBER.fullmatch(n) else None


def order(n):
    return tuple(int(p) for p in n.split('.'))


def prepare(root, tag=None, ref='origin/main', say=print):
    """The version without a variant, or Stop with every reason found."""
    number = release.number(root)
    wrong = []
    head = must(root, 'rev-parse', 'HEAD')
    if tag is not None:
        n = number_of_tag(tag)
        if n is None:
            raise Stop('the tag %s is not of the form v0.0.1' % tag)
        if n != number:
            wrong.append('the tag is %s and the number in main/Kconfig and jbm/Kconfig %s'
                         % (tag, number))
        rc, at, _ = git(root, 'rev-parse', '--verify', '--quiet', 'refs/tags/%s^{commit}' % tag)
        if rc != 0:
            wrong.append('there is no tag %s here' % tag)
        elif at != head:
            wrong.append('the tag %s is on %s, and %s is checked out' % (tag, at[:7], head[:7]))
    changed = must(root, 'status', '--porcelain')
    if changed:
        wrong.append('the tree differs from its commit:\n    ' + '\n    '.join(
            changed.split('\n')))
    mine = number_of_tag(tag) if tag else number
    others = [t for t in must(root, 'tag', '--list', 'v*').split('\n')
              if number_of_tag(t) and t != tag]
    last = max(others, key=lambda t: order(number_of_tag(t)), default=None)
    if last and order(number_of_tag(last)) >= order(mine):
        wrong.append('%s is not higher than the last release, %s' % (mine, last))
    try:
        release.changes(number, root)
    except Stop as e:
        wrong.append(str(e))
    missing = []
    if release.page(release.table(root)) is None:
        missing.append('%s does not have the address of the install page' % release.TABLE)
    rc, _, err = git(root, 'merge-base', '--is-ancestor', head, ref)
    if rc != 0:
        missing.append('the commit %s is not on %s%s' % (head[:7], ref,
                                                         ': ' + err if err else ''))
    if tag is not None:
        wrong += missing
    else:
        for why in missing:
            say('note: %s, which stops a release' % why)
    if wrong:
        raise Stop('no release of this tree:\n  - ' + '\n  - '.join(wrong))
    version = release.version(root)
    if tag is not None and version != number:
        raise Stop('a build would call itself %s, not %s' % (version, number))
    say('%s: version %s, commit %s, the last release %s'
        % ('release ' + tag if tag else 'rehearsal', version, head[:7], last or 'none'))
    return version


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--tag')
    p.add_argument('--main', default='origin/main')
    p.add_argument('--github')
    a = p.parse_args()
    version = prepare(release.ROOT, a.tag, a.main)
    if a.github:
        with open(a.github, 'a', encoding='utf-8') as f:
            f.write('version=%s\nrelease=%s\n' % (version, 'true' if a.tag else 'false'))


if __name__ == '__main__':
    release.main(main)
