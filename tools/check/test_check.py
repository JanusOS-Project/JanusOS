#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: python3 -I tools/check/test_check.py
#
# The check tool's own tests (tests/run.sh runs them after the tool): for each rule, a small tree
# that breaks it, on which check.py must name the rule; a tree that keeps every rule, on which it
# must print nothing and exit 0, also when given one file of it; a tree whose files no
# AGENTS.md covers, which it must leave alone; and the fonts and legible rules' cases beyond their
# broken trees, the repository's own tree among them. Each tree is made in a directory of its own
# under $TMPDIR and removed after. Prints a line for each test and exits 1 if any failed.

import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import rules

HERE = os.path.dirname(os.path.abspath(__file__))
CHECK = os.path.join(HERE, 'check.py')
TOOL_ROOT = os.path.dirname(os.path.dirname(HERE))

SPDX_C = '// ' + rules.SPDX + '\n'
SPDX_H = '/* %s */\n' % rules.SPDX
SPDX_HASH = '# %s\n# %s\n#\n' % (rules.SPDX, rules.COPYRIGHT)
SPDX_PROTO = '// %s\n// %s\n//\n' % (rules.SPDX, rules.COPYRIGHT)


def c_file(body, what='What the test file is for.'):
    return SPDX_C + '/*\n * %s\n *\n * %s\n */\n%s' % (rules.COPYRIGHT, what, body)


def h_file(body, what='What the test header is for.'):
    return SPDX_H + '/*\n * %s\n *\n * %s\n */\n%s' % (rules.COPYRIGHT, what, body)


def public_h(guard, body):
    return (SPDX_H + '/*\n * %s\n */\n\n/**\n * @file\n * @brief A test header.\n */\n'
            '#ifndef %s\n#define %s\n\n%s\n#endif /* %s */\n'
            % (rules.COPYRIGHT, guard, guard, body, guard))


KCONFIG_OK = (SPDX_HASH + '# The test layer\'s options.\n\n'
              'config JANUS_OSAL_TEST\n\tbool "A test option"\n\thelp\n'
              '\t  Turns the test layer on.\n\n'
              'config JANUS_TEST_LOG_LEVEL\n\tint "test: the test module"\n\trange 0 4\n'
              '\tdefault 3\n\thelp\n\t  The test module\'s log level.\n')

# The words a person's name is made of, so that the tests name nobody themselves
HOLDER = rules.COPYRIGHT.split()[3]

# Each rule's tree that breaks it: files, and what the rule must say
BROKEN = {
    'comment-ascii': ({'osal/a.c': c_file('/* caf\u00e9 */\nint a;\n'),
                       'companion/a.proto': SPDX_PROTO + '// Caf\u00e8\n'},
                      ('U+00E9', 'companion/a.proto:4: comment-ascii: non-ASCII character in a '
                       'comment (U+00E8)')),
    'how-found': ({'osal/a.c': c_file('/* Seen in the disassembly */\nint a;\n')},
                  '"disassembl"'),
    'no-people': ({'osal/a.c': c_file('/* As %s wants */\nint a;\n' % HOLDER),
                   'osal/b.c': c_file('/* The size we decided on */\nint b;\n'),
                   'osal/c.c': c_file('/* As asked by the user */\nint c;\n')},
                  ('a person named', '"we decided"', '"asked by the user"')),
    'hal': ({'wm/a.c': c_file('#include "bf0_hal.h"\n')}, 'bf0_hal.h'),
    'flash-write': ({'gui/a.c': c_file('void a(void)\n{\n\tflash_area_write(0, 0, 0, 0);\n}\n'),
                     'wm/b.c': c_file('void b(void)\n{\n\tflash_erase(0, 0, 0);\n}\n')},
                    ('flash_area_write() writes the flash', 'flash_erase() writes the flash')),
    'kconfig-help': ({'osal/Kconfig': SPDX_HASH + '# Options.\n\nconfig JANUS_OSAL_X\n'
                      '\tbool "x"\n'}, 'config JANUS_OSAL_X has no help text'),
    'kconfig-name': ({'osal/Kconfig': SPDX_HASH + '# Options.\n\nconfig OSAL_X\n\tbool "x"\n'
                      '\thelp\n\t  x.\n',
                      'main/prj.conf': SPDX_HASH[:-2] + '# Options.\nCONFIG_JANUS_SIM_NAND=y\n'},
                     ('OSAL_X: options here are named JANUS_*',
                      'JANUS_SIM_NAND was renamed JANUS_NAND_SIM')),
    'log-module': ({'osal/Kconfig': KCONFIG_OK,
                    'osal/a.c': c_file('LOG_MODULE_REGISTER(other, CONFIG_JANUS_TEST_LOG_LEVEL);\n')},
                   'module other takes its level from CONFIG_JANUS_TEST_LOG_LEVEL'),
    'public-header': ({'gui/include/osal/a.h': public_h('OSAL_A_H', '')},
                      'belongs in gui/include/gui/'),
    'file-header': ({'osal/a.c': 'int a;\n',
                     'companion/a.proto': 'syntax = "proto3";\n',
                     'companion/b.proto': SPDX_PROTO + 'syntax = "proto3";\n',
                     'companion/b.options': '# %s\n' % rules.SPDX},
                    ('osal/a.c:1: file-header: no SPDX line first',
                     'companion/a.proto:1: file-header: no SPDX line first ("// ',
                     'companion/b.proto:3: file-header: the header does not say what',
                     'companion/b.options:2: file-header: no copyright line')),
    'doxygen': ({'gui/include/gui/a.h': public_h(
        'GUI_A_H', 'int gui_a(int n);\n\n/** Twice n. */\nint gui_b(int n);\n\n'
        '/**\n * @brief Thrice n.\n */\nint gui_c(int n);\n\n#define GUI_A_MAX 10\n')},
                ('function gui_a has no Doxygen comment', 'function gui_b: its /** */ comment '
                 'has no @brief', 'function gui_c: no @param for n', 'function gui_c: no '
                 '@return', 'macro GUI_A_MAX has no Doxygen comment')),
    'clang-format': ({'osal/a.c': c_file('int  a ;\n')}, 'clang-format would change this'),
    'line-length': ({'osal/a.c': c_file('/* %s */\nint a;\n' % ('x' * 100)),
                     'companion/a.proto': SPDX_PROTO + '// %s\n' % ('x' * 100),
                     'companion/a.options': SPDX_HASH + '# %s\n' % ('x' * 100)},
                    ('106 columns, more than 100', 'companion/a.proto:4: line-length: 103 columns',
                     'companion/a.options:4: line-length: 102 columns')),
    'checkpatch': ({'osal/a.c': c_file('int a(int x)\n{\n\tif(x)\n\t\treturn 1;\n\treturn 0;\n'
                                       '}\n\nint b; // no C99 comment past the SPDX line\n')},
                   ('SPACING', 'C99_COMMENTS')),
}



def _tree_file(path):
    with open(os.path.join(TOOL_ROOT, path), encoding='utf-8') as fp:
        return fp.read()


# The emoji table's generator and inputs, with a table that does not match them
EMOJI_DATA = 'tools/data/unicode/emoji-17.0/'
BROKEN['generated'] = ({
    'tools/gen_emoji_table.py': _tree_file('tools/gen_emoji_table.py'),
    EMOJI_DATA + 'emoji-sequences.txt': _tree_file(EMOJI_DATA + 'emoji-sequences.txt'),
    EMOJI_DATA + 'emoji-zwj-sequences.txt': _tree_file(EMOJI_DATA + 'emoji-zwj-sequences.txt'),
    'gui/text/emoji_table.c': _tree_file('gui/text/emoji_table.c').replace('1F', '1E', 1)
    .replace('.count = ', '.count = 1 + '),
}, 'not what tools/gen_emoji_table.py makes')

def _tree_bytes(path):
    with open(os.path.join(TOOL_ROOT, path), 'rb') as fp:
        return fp.read()


# A font catalog of Instrument Sans alone, its files the tree's own, and a second family the
# generator rejects: a pack with a character no font has, a language whose script has no family,
# a lineHeight below the fonts' line height, a page with a literal and a Picker's caption no font
# has, a page whose Repeats take an item no font has, one of them for a caption, a source that is
# not there, one the page reader rejects and a field their source does not name, and a page that
# lists the languages, one without a name.
FONT_PACK = SPDX_HASH + '# A test pack.\nlang.name = English\nlang.scripts = Latn\n' \
    'word = Ok \u0e01\n'
FONT_TREE = {
    'assets/fonts/stack.txt': SPDX_HASH + '# A test stack.\ndefault = Latn Hans\n'
                              'script.Latn = instrument-sans\n',
    'assets/fonts/styles.txt': SPDX_HASH + '# A test type scale.\nbody.weight = 400\n'
                               'body.size = 24\nbody.lineHeight = 10\n',
    'assets/fonts/instrument-sans/family.in': 'family = Instrument Sans\n'
                                              'file.0 = InstrumentSans-w400.ttf\n',
    'assets/fonts/instrument-sans/InstrumentSans-w400.ttf':
        _tree_bytes('assets/fonts/instrument-sans/InstrumentSans-w400.ttf'),
    'assets/fonts/broken/family.in': 'family = Broken\nfile.0 = Broken.ttf\n',
    'assets/fonts/broken/Broken.ttf': b'ttcf' + bytes(64),
    'assets/lang/en.txt': FONT_PACK,
    'assets/lang/ko.txt': SPDX_HASH + '# A test pack.\nlang.scripts = Kore Latn\nword = Ok\n',
    'assets/system/two.xml': '<Page version="2"><Label textStyle="body" text="A \u0e02"/>\n'
                             '<Picker options="1" crown="true" caption="\u0e04" '
                             'captionTextStyle="body"/></Page>\n',
    'assets/system/rows.xml': '<Page version="2"><List>\n'
                              '<Repeat source="S:system/rows.txt"><Row>\n'
                              '<Label textStyle="body" text="{item.name} ({item.code})"/>\n'
                              '</Row></Repeat>\n'
                              '<Repeat source="S:system/none.txt"><Label text="{item.name}"/>'
                              '</Repeat>\n'
                              '<Repeat source="S:apps/x/bad.txt"><Label text="{item.name}"/>'
                              '</Repeat>\n'
                              '<Repeat source="S:system/rows.txt">\n<Label text="{item.native}"/>'
                              '</Repeat>\n'
                              '<Repeat source="S:system/rows.txt">\n'
                              '<Picker options="1" crown="true" caption="{item.name}"/>'
                              '</Repeat>\n'
                              '</List></Page>\n',
    'assets/system/langs.xml': '<Page version="2"><Repeat source="S:lang/index.txt">\n'
                               '<Label textStyle="body" text="{item.name}"/></Repeat></Page>\n',
    'assets/system/rows.txt': '# fields: code name\nen\tEnglish\nth\t\u0e03\n',
    'apps/x/bad.txt': '# fields: name\nOne\n\n',
}
BROKEN['fonts'] = (FONT_TREE, (
    'assets/lang/en.txt:7: fonts: U+0E01 of word has no glyph in en (instrument-sans)',
    'assets/lang/ko.txt:5: fonts: lang.scripts names Kore',
    'assets/fonts/styles.txt:7: fonts: lineHeight 10 of body is below 29',
    'assets/system/two.xml:1: fonts: U+0E02 has no glyph in en (instrument-sans)',
    'assets/system/two.xml:2: fonts: U+0E04 has no glyph in en (instrument-sans)',
    'assets/system/rows.txt:3: fonts: U+0E03 has no glyph in en (instrument-sans), the text of '
    'assets/system/rows.xml:3',
    'assets/system/rows.txt:3: fonts: U+0E03 has no glyph in en (instrument-sans), the text of '
    'assets/system/rows.xml:10',
    'assets/system/rows.xml:5: fonts: the text of the items is not checked: S:system/none.txt '
    'is not in the tree (assets/system/none.txt)',
    'apps/x/bad.txt:3: fonts: the text of its items is not checked, as the page reader rejects '
    'it: invalid Repeat source',
    'assets/lang/ko.txt:1: fonts: rejected by tools/gen_lang_index.py: no lang.name',
    'assets/system/rows.xml:8: fonts: {item.native} is not checked: assets/system/rows.txt has '
    'no such field, and the page reader rejects it',
    'assets/fonts/broken/Broken.ttf:1: fonts: rejected by tools/gen_font_family.py: '
    'a font collection'))


# A page with, by its lines, a text of a style that is too small, one of a Font that is, an icon and a
# Picker whose other options are; then a faint text on a ground that a color half covers, one that a
# When makes faint, and one that is so while it is checked
LEGIBLE_TREE = {
    'assets/fonts/styles.txt': SPDX_HASH + '# A test type scale.\nbody.size = 24\n'
                               'caption.size = 16\nzh.body.size = 25\nnumeral.size = 26\n',
    'assets/system/page.xml': '<Page version="2" background="0x000000" textColor="0xffffff">\n'
                              '<Resources><Font id="small" textStyle="body" size="23"/>'
                              '<Font id="icon" family="material-symbols" size="20"/>'
                              '<Color id="faint" value="0x555555"/>'
                              '<Style id="off" textColor="#faint"/></Resources>\n'
                              '<Label id="ok" text="a"/>\n'
                              '<Label id="one" text="a" textStyle="caption"/>\n'
                              '<Row font="small"><Label text="{b}"/></Row>\n'
                              '<Label text="&#xE5CB;" font="icon"/>\n'
                              '<Picker id="day" min="1" max="2" textStyle="numeral" '
                              'optionTextStyle="caption"/>\n'
                              '<Row background="0xffffff" backgroundOpacity="128">'
                              '<Label id="half" text="a"/></Row>\n'
                              '<Row id="row"><When bind="a.b" equals="1" style="off"/>'
                              '<Label id="when" text="a"/></Row>\n'
                              '<Label id="state" text="a" checkedTextColor="0x333333"/>\n'
                              '</Page>\n',
}
BROKEN['legible'] = (LEGIBLE_TREE, (
    'page.xml:4: legible: one is 16 px, less than the 24 of a text to read',
    'page.xml:5: legible: {b} is 23 px, less than the 24',
    'page.xml:7: legible: day options is 16 px, less than the 24',
    'page.xml:8: legible: half has 0xffffff on 0x808080, a contrast of 3.9, less than 4.5',
    'page.xml:9: legible: when has 0x555555 on 0x000000 (off), a contrast of 2.8, less than 4.5',
    'page.xml:10: legible: state has 0x333333 on 0x000000 (checked), a contrast of 1.7'))


def test_legible():
    """The legible rule on what is no break: a page without the lines that are, and the tree itself,
    each of whose exceptions is needed. (name, ok, output) of each."""
    tree = dict(LEGIBLE_TREE)
    lines = tree['assets/system/page.xml'].split('\n')
    tree['assets/system/page.xml'] = '\n'.join(lines[:3] + [lines[5], '</Page>'])
    d = make(tree)
    rc, got = run(d, 'legible')
    shutil.rmtree(d)
    out = [('legible: a text of 24 px and an icon', rc == 0 and got.strip() == '', got)]
    rc, got = run(TOOL_ROOT, 'legible')
    out.append(('legible: the tree passes', rc == 0 and got.strip() == '', got))
    return out


def test_fonts():
    """The fonts rule beyond the broken tree: a failure of the catalog with its line, and the
    tree itself, which passes. (name, ok, output) of each."""
    out = []
    tree = dict(FONT_TREE)
    tree['assets/lang/en.txt'] = FONT_PACK.replace('lang.scripts = Latn', 'lang.scripts = Arab')
    d = make(tree)
    rc, got = run(d, 'fonts')
    shutil.rmtree(d)
    out.append(('fonts: a script outside the supported set',
                rc == 1 and 'assets/lang/en.txt:6: fonts: font catalog: unsupported script'
                in got, got))
    # The name of a language in itself, which a page shows in every language
    tree['assets/lang/en.txt'] = FONT_PACK
    tree['assets/lang/ko.txt'] = FONT_TREE['assets/lang/ko.txt'] + 'lang.name = \ud55c\n'
    d = make(tree)
    rc, got = run(d, 'fonts')
    shutil.rmtree(d)
    out.append(('fonts: a language no font can name in another',
                rc == 1 and 'assets/lang/ko.txt:7: fonts: U+D55C has no glyph in en '
                '(instrument-sans), the text of assets/system/langs.xml:2' in got, got))
    rc, got = run(TOOL_ROOT, 'fonts')
    out.append(('fonts: the tree passes', rc == 0 and got.strip() == '', got))
    return out


# A tree that keeps every rule, with what the rules must not take for a break
CLEAN = {
    'osal/Kconfig': KCONFIG_OK,
    'osal/CMakeLists.txt': SPDX_HASH + '# The test layer.\n\njanus_add_layer(osal)\n',
    # A string may hold any text; a comment may name what is forbidden, and so may the copyright
    'osal/a.c': c_file('#include "osal/osal.h"\n\nLOG_MODULE_REGISTER(test, '
                       'CONFIG_JANUS_TEST_LOG_LEVEL);\n\n'
                       '/* Not bf0_hal.h, nor flash_area_write() */\n'
                       '/* The gui thread is told, as asked; R08 is a register */\n'
                       '/* The menu\'s "Restore vendor firmware" */\n'
                       'const char *osal_a = "\u5fc3\u7387";\n'),
    'drivers/b.c': c_file('#include "bf0_hal.h"\n'),
    'gui/include/gui/g.h': public_h(
        'GUI_G_H', '/**\n * @brief Twice n.\n *\n * @param n A number.\n *\n'
        ' * @return 2 * n.\n */\nint gui_g(int n);\n\n'
        '/** @brief The largest n. */\n#define GUI_G_MAX 10\n'
        '#define GUI_G_MIN 0 /**< The smallest n. */\n\n'
        '/** A pair of numbers. */\nstruct gui_g_pair {\n\tint a, b;\n};\n'),
    'tests/scripts/t.bridge': SPDX_HASH + '# What the script tests.\n\nx wm\n',
    'companion/proto/a.proto': SPDX_PROTO + '// A test schema.\nsyntax = "proto3";\n',
    'companion/proto/a.options': SPDX_HASH + '# What is kept of it.\n\njcp.A.name max_length:3\n',
}


def run(root, rule=None, paths=()):
    cmd = [sys.executable, '-I', CHECK, '--root', root]
    if rule:
        cmd += ['--rule', rule]
    cmd += list(paths)
    p = subprocess.run(cmd, capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def make(files, agents=('',)):
    d = tempfile.mkdtemp(prefix='check-test-')
    for a in agents:
        os.makedirs(os.path.join(d, a), exist_ok=True)
        open(os.path.join(d, a, 'AGENTS.md'), 'w').write('# Test tree\n')
    shutil.copy(os.path.join(TOOL_ROOT, '.clang-format'), d)
    for path, text in files.items():
        os.makedirs(os.path.dirname(os.path.join(d, path)), exist_ok=True)
        if isinstance(text, bytes):
            with open(os.path.join(d, path), 'wb') as fp:
                fp.write(text)
            continue
        with open(os.path.join(d, path), 'w', encoding='utf-8') as fp:
            fp.write(text)
    return d


def main():
    failed = 0
    for name, (files, wants) in BROKEN.items():
        d = make(files)
        rc, out = run(d, name)
        shutil.rmtree(d)
        wants = wants if isinstance(wants, tuple) else (wants,)
        ok = rc == 1 and all(': %s: ' % name in out and w in out for w in wants)
        print('%s %s' % ('ok  ' if ok else 'FAIL', name))
        if not ok:
            print('  wanted %s, exit 1; got exit %d:\n%s' % (wants, rc, out))
            failed += 1

    # Given one file, a rule that reads other files (log-module, the Kconfig) still finds them
    d = make(CLEAN)
    for what, paths in (('a tree that keeps every rule', ()),
                        ('one file of it', ('osal/a.c',))):
        rc, out = run(d, None, paths)
        ok = rc == 0 and out.strip() == ''
        print('%s %s' % ('ok  ' if ok else 'FAIL', what))
        if not ok:
            print('  wanted nothing, exit 0; got exit %d:\n%s' % (rc, out))
            failed += 1
    shutil.rmtree(d)

    # Only osal/ has an AGENTS.md: wm/'s broken file is no one's
    d = make({'osal/a.c': c_file('int a;\n'), 'wm/b.c': 'int b;\n'}, agents=('osal',))
    rc, out = run(d, 'file-header')
    shutil.rmtree(d)
    ok = rc == 0 and 'wm/b.c' not in out
    print('%s a path no AGENTS.md covers' % ('ok  ' if ok else 'FAIL'))
    if not ok:
        print('  wanted nothing, exit 0; got exit %d:\n%s' % (rc, out))
        failed += 1

    more = test_fonts() + test_legible()
    for what, ok, out in more:
        print('%s %s' % ('ok  ' if ok else 'FAIL', what))
        if not ok:
            print('  got:\n%s' % out)
            failed += 1

    print('%d of %d tests failed' % (failed, len(BROKEN) + 3 + len(more)))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
