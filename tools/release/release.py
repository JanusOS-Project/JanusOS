# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What the release scripts of this directory share: the two programs, each released by itself, the
# table of the firmware built, the install page's address and the JBM that JanusOS needs
# (variants.json), what is new in each release (changes.json), the names of the tags and of the
# files given out, and the version, in one place each. The workflows read the same through these
# scripts (.github/AGENTS.md). Python's own library only.

import hashlib
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
# Where the scripts leave what they make, unless told otherwise: a build of its own under
# build/, what is taken from it under firmware/, and for each program a directory of its name, with
# dist/, what is given out
OUT = os.path.join(ROOT, 'out', 'release')

TABLE = 'tools/release/variants.json'
CHANGES = 'tools/release/changes.json'
# What is new is said in each of them
LANGUAGES = ('en', 'zh')

NUMBER = re.compile(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)')
# What is released, each program with tags and numbers of its own: the directory of its application,
# the option its number is in, what it is called, and the packages the install page takes of a watch
# by their kind (tools/webota/src/kind.js), all of them or none, the plain ones
PROGRAMS = {
    'jbm': {'app': 'jbm', 'option': 'JBM_VERSION', 'title': 'Janus Boot Manager',
            'page': {'stock', 'jbm'}},
    'janusos': {'app': 'main', 'option': 'JANUS_VERSION', 'title': 'JanusOS', 'page': {'janus'}},
}
# The one release of both programs in one, from before each had its own: the first of either
JOINT = 'v0.0.1'


class Stop(Exception):
    """What a release stops at, said as it is printed."""


def table(root=ROOT):
    path = os.path.join(root, TABLE)
    with open(path, encoding='utf-8') as f:
        t = json.load(f)
    for key in ('models', 'firmware'):
        names = [x['name'] for x in t[key]]
        if not names or len(set(names)) != len(names):
            raise Stop('%s: %s: none, or a name twice' % (path, key))
    return t


def only(t, program):
    """The table with the firmware of one program."""
    return dict(t, firmware=[f for f in t['firmware'] if f['app'] == PROGRAMS[program]['app']])


def program_of(firmware):
    """The program a row's firmware is, one of PROGRAMS."""
    return next(p for p, x in PROGRAMS.items() if x['app'] == firmware['app'])


def needs_jbm(t):
    """The number of the oldest JBM this tree's JanusOS may go through, the table's "needs"."""
    n = t['needs']['jbm'] if isinstance(t.get('needs'), dict) and 'jbm' in t['needs'] else None
    if not isinstance(n, str) or not NUMBER.fullmatch(n):
        raise Stop('%s: needs.jbm is no number of the form 0.0.1' % TABLE)
    return n


def tag_of(program, number):
    """The tag of a program's release, and what its symbols are called after."""
    return '%s-v%s' % (program, number)


def release_of(tag):
    """The program and the number a tag releases, None for one that releases nothing."""
    program, _, n = tag.partition('-v')
    return (program, n) if program in PROGRAMS and NUMBER.fullmatch(n) else None


def order(n):
    """A number as what it is compared by."""
    return tuple(int(p) for p in n.split('.'))


def page(t):
    """The address of the page that installs a release, the table's "page"; None while that says
    that it is not set."""
    return t['page'] if re.fullmatch(r'https://[^\s/]+/\S*', t['page']) else None


def changes(program, number, root=ROOT):
    """What is new in the program's release of this number, for who wears the watch: the lines of
    each of LANGUAGES, as many in each; Stop if changes.json does not have it like that."""
    try:
        with open(os.path.join(root, CHANGES), encoding='utf-8') as f:
            c = json.load(f).get(program, {}).get(number)
    except (OSError, ValueError, AttributeError) as e:
        raise Stop('%s does not read: %s' % (CHANGES, e))
    number = '%s %s' % (program, number)
    if c is None:
        raise Stop('%s does not say what is new in %s' % (CHANGES, number))
    lines = [c.get(x) if isinstance(c, dict) else None for x in LANGUAGES]
    if not all(isinstance(x, list) and x and
               all(isinstance(s, str) and s and s == ' '.join(s.split()) for s in x)
               for x in lines) or len(c) != len(LANGUAGES):
        raise Stop('%s: what is new in %s is not one or more lines in each of %s'
                   % (CHANGES, number, ' and '.join(LANGUAGES)))
    if len({len(x) for x in lines}) != 1:
        raise Stop('%s: what is new in %s has %s lines: give each as many' % (
            CHANGES, number, ' and '.join('%d %s' % (len(x), n)
                                          for n, x in zip(LANGUAGES, lines))))
    return c


def pick(rows, names, what):
    """The table's rows of these names, all of them for none given."""
    known = {r['name']: r for r in rows}
    for n in names or ():
        if n not in known:
            raise Stop('no %s %s: there are %s' % (what, n, ', '.join(known)))
    return [r for r in rows if not names or r['name'] in names]


def number_of(kconfig, option):
    """The default of a version's option in the text of a Kconfig file."""
    m = re.search(r'^config %s\n((?:[ \t].*\n|\n)*)' % option, kconfig, re.M)
    d = m and re.search(r'^\tdefault "([^"]*)"$', m.group(1), re.M)
    if not d or not NUMBER.fullmatch(d.group(1)):
        raise Stop('%s has no default of the form 0.0.1' % option)
    return d.group(1)


def kconfig(program):
    """The file a program's number is in."""
    return PROGRAMS[program]['app'] + '/Kconfig'


def number(program, root=ROOT):
    """The number a program has in this tree. The two have nothing to do with each other."""
    with open(os.path.join(root, kconfig(program)), encoding='utf-8') as f:
        return number_of(f.read(), PROGRAMS[program]['option'])


def version(program, root=ROOT, variant=''):
    """The whole version a build of a program in this tree has (cmake/janus_version.cmake)."""
    r = subprocess.run(['cmake', '-DPROGRAM=' + program, '-DVERSION=' + number(program, root),
                        '-DVARIANT=' + variant, '-DROOT=' + root, '-P',
                        os.path.join(root, 'cmake', 'janus_version.cmake')],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise Stop('no version: ' + r.stderr.strip())
    return r.stdout.strip()


def number_in(plain):
    """The number of the release a version without a variant is of, or is built before."""
    return NUMBER.match(plain).group(0)


def with_variant(plain, variant):
    return plain + ('+' + variant if variant else '')


# The option of CMake's that makes a JanusOS for RAM, and the one of Kconfig's it is known by
RAM_IMAGE = 'JANUS_RAM_IMAGE'


def for_ram(firmware):
    """Whether this row's firmware is made to be loaded into RAM, and nothing else."""
    return RAM_IMAGE in firmware.get('cmake', {})


def ways(firmware):
    """The packages made of a row's firmware, for each the end of its name, mkpkg.mjs's option and
    the page's word for its kind. A JBM is linked to run at the bottom of the RAM, where the one on
    the watch puts a program for there over itself (boot/place.h): the plain one goes as it is."""
    if firmware['app'] == 'main':
        return [('', 'ram', 'ram') if for_ram(firmware) else ('', 'hcpu', 'janus')]
    return [('-install', 'hcpu', 'stock'), ('-update', 'jbm', 'jbm')] + (
        [] if firmware['variant'] else [('-ram', 'ram', 'ram')])


def packages(t, plain):
    """The packages of the table's firmware at version plain ("0.0.1", "0.0.1-1a2b3c4"), one
    dictionary each: file, model, firmware (the table's rows), image (mkpkg.mjs's option) and kind,
    the page's word for it (tools/webota/src/kind.js)."""
    out = []
    for m in t['models']:
        for f in t['firmware']:
            program = 'janus' if f['app'] == 'main' else 'jbm'
            stem = '%s-%s-v%s' % (program, m['name'], plain)
            if f['variant']:
                stem += '-' + f['variant']
            for end, image, kind in ways(f):
                out.append({'file': stem + end + '.zip', 'model': m, 'firmware': f,
                            'image': image, 'kind': kind})
    return out


def symbols_name(program, plain):
    return 'symbols-%s.tar.xz' % tag_of(program, plain)


SUMS = 'SHA256SUMS'
NOTICE = 'NOTICE'
# What the release says of itself, for the install page: janus-webota's tools/release.mjs reads it.
# Format 1 was the joint release's, in release.json, which no release has any more
ABOUT = 'about.json'
ABOUT_FORMAT = 2


def about(t, program, plain, when, watches):
    """What ABOUT says of the program's release of version plain, whose commit is of the time when,
    in seconds, with the page's packages for these watches."""
    return {
        'format': ABOUT_FORMAT, 'program': program, 'version': plain,
        'date': time.strftime('%Y-%m-%d', time.gmtime(when)), 'watches': watches,
        **({'needs': {'jbm': needs_jbm(t)}} if program == 'janusos' else {}),
        'changes': changes(program, number_in(plain)),
    }


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def firmware_dir(out, model, firmware):
    return os.path.join(out, 'firmware', model['name'], firmware['name'])


def built(out, model, firmware):
    """What build.py left of one firmware: its build.json. Stop if it was built for another model or
    a file of it is not the one that was."""
    d = firmware_dir(out, model, firmware)
    try:
        with open(os.path.join(d, 'build.json'), encoding='utf-8') as f:
            b = json.load(f)
    except OSError as e:
        raise Stop('no build of %s for %s: %s' % (firmware['name'], model['name'], e))
    for key, want in (('model', model['name']), ('board', model['board']),
                      ('firmware', firmware['name'])):
        if b[key] != want:
            raise Stop('%s: built as the %s %s, not %s' % (d, key, b[key], want))
    for name, want in b['sha256'].items():
        if sha256(os.path.join(d, name)) != want:
            raise Stop('%s: not the file that was built' % os.path.join(d, name))
    return b


def all_built(out, t):
    """built() of each row of the table for each of its models, by the two names. A release without
    one of them is none: Stop says all that are missing."""
    got, wrong = {}, []
    for m in t['models']:
        for f in t['firmware']:
            try:
                got[m['name'], f['name']] = built(out, m, f)
            except Stop as e:
                wrong.append(str(e))
    if wrong:
        raise Stop('\n'.join(wrong))
    return got


def main(run):
    """A script's end: 0, or 1 with what it stopped at on standard error."""
    try:
        run()
    except Stop as e:
        print('%s: %s' % (os.path.basename(sys.argv[0]), e), file=sys.stderr)
        sys.exit(1)
