#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: prepare.py --tag TAG [--main REF] [--github FILE]
#        prepare.py --program jbm|janusos|both [--main REF] [--github FILE]
#
# Whether a program of this tree can be released, looked at before anything is built. It changes
# nothing.
#
# With --tag, the release of that tag: it stops, exit status 1, unless
#   - the tag is jbm-v or janusos-v and a number of three parts, and the Kconfig file of that
#     program has that number. The other program's may be any;
#   - the tag is on the commit checked out, and no file differs from it;
#   - the number is higher than that of every other release of the program, the joint v0.0.1 among
#     them;
#   - changes.json says what is new in it, in as many lines in each language, and variants.json has
#     the address of the install page;
#   - needs.jbm of variants.json, the JBM that JanusOS needs, was released, or is by this tag, and
#     is no newer than the one of this tree;
#   - for a JanusOS, a JBM that it goes through was released for each of its watches: each has a JBM
#     of its own, and not every release of JBM was for every watch;
#   - the commit is on REF, main at the server, origin/main by default.
# With --program, a rehearsal: what can be known before there is a tag is checked the same way. A
# commit that is not on REF, for a release to be rehearsed on a branch, an address that is not set
# yet, and a JanusOS that needs the JBM of this very tree, not released yet, be it for one of its
# watches alone, are only said.
#
# It then names what verify.py is to try the release with, for partner.py to build: the programs
# that watches have (partners()).
#
# --github FILE adds to FILE, a workflow's $GITHUB_OUTPUT, for the jobs after it: release, true or
# false; releases, a list in JSON with program, version, the version of what will be built without a
# variant, and partners of each; and partners, a list of all of those.

import argparse
import json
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


def released(root, program):
    """The tags of a program's releases by their number, the joint one among them."""
    out = {}
    for tag in must(root, 'tag', '--list').split('\n'):
        if tag == release.JOINT:
            out[tag[1:]] = tag
        elif release.release_of(tag) and release.release_of(tag)[0] == program:
            out[release.release_of(tag)[1]] = tag
    return out


def models_of(root, tag):
    """The names of the models that the release of a tag was for, by the table in its tree."""
    table = must(root, 'show', 'refs/tags/%s:%s' % (tag, release.TABLE))
    return {m['name'] for m in json.loads(table)['models']}


def without_jbm(root, t):
    """The titles of the models that JanusOS has no released JBM to go through on."""
    least = release.order(release.needs_jbm(t))
    have = set()
    for n, tag in released(root, 'jbm').items():
        if release.order(n) >= least:
            have |= models_of(root, tag)
    return [m['title'] for m in t['models'] if m['name'] not in have]


def last(tags):
    """The highest number of released()'s, None without one."""
    return max(tags, key=release.order, default=None)


def prepare(root, program, tag=None, ref='origin/main', say=print):
    """The version of the program's build without a variant, or Stop with every reason found."""
    number = release.number(program, root)
    wrong, missing = [], []
    head = must(root, 'rev-parse', 'HEAD')
    if tag is not None:
        if release.release_of(tag) != (program, number):
            wrong.append('the tag is %s and the number in %s %s'
                         % (tag, release.kconfig(program), number))
        rc, at, _ = git(root, 'rev-parse', '--verify', '--quiet', 'refs/tags/%s^{commit}' % tag)
        if rc != 0:
            wrong.append('there is no tag %s here' % tag)
        elif at != head:
            wrong.append('the tag %s is on %s, and %s is checked out' % (tag, at[:7], head[:7]))
    changed = must(root, 'status', '--porcelain')
    if changed:
        wrong.append('the tree differs from its commit:\n    ' + '\n    '.join(
            changed.split('\n')))
    mine = release.release_of(tag)[1] if tag else number
    before = {n: t for n, t in released(root, program).items() if t != tag}
    if before and release.order(last(before)) >= release.order(mine):
        wrong.append('%s is not higher than the last release of %s, %s'
                     % (mine, program, before[last(before)]))
    try:
        release.changes(program, number, root)
    except Stop as e:
        wrong.append(str(e))
    t = release.table(root)
    try:
        needs, own = release.needs_jbm(t), release.number('jbm', root)
        if release.order(own) < release.order(needs):
            wrong.append('%s: JanusOS needs JBM %s, and the one of this tree is %s'
                         % (release.TABLE, needs, own))
        elif needs not in released(root, 'jbm'):
            (missing if needs == own else wrong).append(
                '%s: JanusOS needs JBM %s, which has no release: there is no tag %s'
                % (release.TABLE, needs, release.tag_of('jbm', needs)))
        elif program == 'janusos':
            missing += ['there is no JBM for the %s: none released from %s on is for it'
                        % (title, needs) for title in without_jbm(root, t)]
    except Stop as e:
        wrong.append(str(e))
    if release.page(t) is None:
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
        raise Stop('no release of %s from this tree:\n  - %s' % (program, '\n  - '.join(wrong)))
    version = release.version(program, root)
    if tag is not None and version != number:
        raise Stop('a build would call itself %s, not %s' % (version, number))
    say('%s: version %s, commit %s, for the %s, the last release %s'
        % ('release ' + tag if tag else 'rehearsal of ' + program, version, head[:7],
           ', the '.join(m['title'] for m in t['models']),
           before[last(before)] if before else 'none'))
    return version


def partners(root, program, tag=None):
    """The releases that one of program is tried with in QEMU, as partner.py names them. For
    JanusOS, the last JBM and the oldest it may go through. For JBM, the last JanusOS, and the last
    JBM before it, which installed that one."""
    jbm = {n: t for n, t in released(root, 'jbm').items() if t != tag}
    if program == 'janusos':
        least = release.needs_jbm(release.table(root))
        # A JBM below that, before the one needed is released, is none to go through
        wanted = [('jbm', jbm, n) for n in (last(jbm), least)
                  if n in jbm and release.order(n) >= release.order(least)]
    else:
        # Not one of this very commit, whose tag may have come with this one's: it is not on any
        # watch yet, and the two programs of one commit are tried in any case
        here = must(root, 'tag', '--points-at', 'HEAD').split('\n')
        janusos = {n: t for n, t in released(root, 'janusos').items() if t not in here}
        if not jbm or not janusos:
            raise Stop('there is no release to try %s with: no tag %s is here'
                       % (program, release.JOINT))
        wanted = [('janusos', janusos, last(janusos)), ('jbm', jbm, last(jbm))]
    return list(dict.fromkeys('%s@%s' % (p, tags[n]) for p, tags, n in wanted))


def programs(tag, program):
    """The programs to look at: the tag's, or the one named, or both."""
    if tag is not None:
        if not release.release_of(tag):
            raise Stop('the tag %s is not of the form jbm-v0.0.2 or janusos-v0.0.2' % tag)
        return [release.release_of(tag)[0]]
    return list(release.PROGRAMS) if program == 'both' else [program]


def main():
    p = argparse.ArgumentParser()
    what = p.add_mutually_exclusive_group(required=True)
    what.add_argument('--tag')
    what.add_argument('--program', choices=[*release.PROGRAMS, 'both'])
    p.add_argument('--main', default='origin/main')
    p.add_argument('--github')
    a = p.parse_args()
    done, wrong = [], []
    for program in programs(a.tag, a.program):
        try:
            version = prepare(release.ROOT, program, a.tag, a.main)
            names = partners(release.ROOT, program, a.tag)
            print('%s is to be tried with %s' % (program, ' '.join(names) or 'nothing released'))
            done.append({'program': program, 'version': version, 'partners': ' '.join(names)})
        except Stop as e:
            wrong.append(str(e))
    if wrong:
        raise Stop('\n'.join(wrong))
    every = sorted({n for d in done for n in d['partners'].split()})
    if not every:
        raise Stop('JanusOS needs the JBM of this tree, which is not released: rehearse both')
    if a.github:
        with open(a.github, 'a', encoding='utf-8') as f:
            f.write('release=%s\nreleases=%s\npartners=%s\n' % (
                'true' if a.tag else 'false', json.dumps(done), json.dumps(every)))


if __name__ == '__main__':
    release.main(main)
