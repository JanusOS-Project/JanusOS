#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: imported by rules.py, not run on its own.
#
# Whether the text of the system's pages (assets/system) can be read on a watch: its size, by the
# type scale, and its contrast against the ground its page puts under it. A text is 24 px at least,
# or 19 px at least where NOTES says why it is only a note, and has a contrast of 4.5:1 at least, as
# WCAG 2 works it out, in each state and with each style that a When gives it. Icons are no text.
#
# What this cannot see: a color or a size that C sets, a picture or a shape under a text, and what
# a page without a ground of its own lies on, which counts as black.

import fnmatch
import os
import xml.parsers.expat as expat

SYSTEM = 'assets/system'
STYLES = 'assets/fonts/styles.txt'
READ, NOTE, CONTRAST = 24, 19, 4.5
ICONS = 'material-symbols'

# The texts that may be as small as NOTE: the page, the element's id or its text, and why, with
# the patterns of a file name. An entry that nothing needs any more is a finding, too
_AXIS = 'beside a chart, which is read by its shape; seven of them share a line'
_CAPTION = 'says what the figures over it are, which are 36 px'
_HINT = 'how to use the fields, which a tap on one shows as well'
_ABOUT = 'says more of the rows beside it, whose own names say what they do'
NOTES = {
    ('breathe/root.xml', 'left'): 'the minutes left of a session, which is followed by its flower',
    ('control/home.xml', 'quiet_when'): 'in a button 160 px wide, which its color says is on; the '
                                        'page of Do Not Disturb has the time in 24 px',
    ('heart/root.xml', '{hours.*'): _AXIS,
    ('heart/root.xml', '{week.*'): _AXIS,
    ('heart/root.xml', 'h[0-9]*'): _AXIS,
    ('heart/root.xml', 'day[0-9]'): _AXIS,
    ('music/root.xml', 'passed'): 'the ends of a bar, which shows the same',
    ('music/root.xml', 'left'): 'the ends of a bar, which shows the same',
    ('preferences/date.xml', 'hint'): _HINT,
    ('preferences/date.xml', '* caption'): _CAPTION,
    ('preferences/datetime.xml', 'note'): _ABOUT,
    ('preferences/daytime.xml', 'hint'): _HINT,
    ('preferences/daytime.xml', '* caption'): _CAPTION,
    ('preferences/display.xml', 'note'): _ABOUT,
    ('preferences/heart.xml', 'note'): _ABOUT,
    ('preferences/quiet.xml', 'note'): _ABOUT,
    ('preferences/sit.xml', 'note'): _ABOUT,
    ('preferences/time.xml', 'hint'): _HINT,
    ('preferences/time.xml', '* caption'): _CAPTION,
    ('preferences/vibration.xml', 'note'): _ABOUT,
    ('steps/root.xml', '{hours.*'): _AXIS,
    ('steps/root.xml', 'h[0-9]*'): _AXIS,
    ('steps/root.xml', 'day[0-9]'): _AXIS,
    ('steps/root.xml', '@steps.goal'): 'names the line of a chart; the ring has the goal in 24 px',
}

# The states an element has colors of its own for
STATES = ('checked', 'focused', 'disabled')


class Page:
    def __init__(self, path):
        self.fonts, self.styles, self.colors, self.nodes = {}, {}, {}, []
        stack = []
        parser = expat.ParserCreate('UTF-8')

        def start(tag, attrs):
            parent = stack[-1] if stack else None
            node = {'tag': tag, 'attrs': attrs, 'line': parser.CurrentLineNumber,
                    'parent': parent, 'whens': []}
            stack.append(node)
            if parent is not None and parent['tag'] == 'Resources':
                kept = {'Font': self.fonts, 'Style': self.styles, 'Color': self.colors}.get(tag)
                if kept is not None:
                    kept[attrs.get('id')] = attrs
            elif tag == 'When':
                if parent is not None and 'style' in attrs:
                    parent['whens'].append(attrs['style'])
            elif tag != 'Resources':
                self.nodes.append(node)

        parser.StartElementHandler = start
        parser.EndElementHandler = lambda tag: stack.pop()
        with open(path, 'rb') as fp:
            parser.Parse(fp.read(), True)

    def layers(self, node, when=None):
        """The attributes of an element and of its styles, what wins first; when is a style that a
        When has attached."""
        names = node['attrs'].get('style', '').split()
        return ([self.styles.get(when, {})] if when else []) + [node['attrs']] + \
            [self.styles.get(n, {}) for n in reversed(names)]

    def color(self, value):
        """A color as a number, by its #id where it has one."""
        if value and value.startswith('#'):
            value = self.colors.get(value[1:], {}).get('value')
        return int(value, 16) if value else None


def read_sizes(path):
    """The smallest size each text style has in any language."""
    sizes = {}
    with open(path, encoding='utf-8') as fp:
        for line in fp:
            key, sep, value = line.split('#')[0].partition('=')
            parts = key.strip().split('.')
            if sep and parts[-1] == 'size':
                sizes[parts[-2]] = min(int(value), sizes.get(parts[-2], int(value)))
    return sizes


def _light(color):
    """The relative luminance of a color, by WCAG 2."""
    def part(c):
        c /= 255
        return c / 12.92 if c <= 0.03928 else ((c + 0.055) / 1.055) ** 2.4
    return 0.2126 * part(color >> 16) + 0.7152 * part(color >> 8 & 255) + 0.0722 * part(color & 255)


def contrast(a, b):
    a, b = sorted((_light(a), _light(b)))
    return (b + 0.05) / (a + 0.05)


def _over(color, opacity, ground):
    """A color of an opacity, 0 to 255, over a ground."""
    return sum(((color >> s & 255) * opacity + (ground >> s & 255) * (255 - opacity)) // 255 << s
               for s in (16, 8, 0))


def _up(node):
    while node is not None:
        yield node
        node = node['parent']


def _size(page, sizes, node, style):
    """The size of an element's text in px and the family it names, or None for either."""
    if style:
        return sizes.get(style), None
    for n in _up(node):
        for attrs in page.layers(n):
            if 'textStyle' in attrs:
                return sizes.get(attrs['textStyle']), None
            name = attrs.get('font')
            if name and name.startswith('montserrat_'):
                return int(name.split('_')[1]), None
            if name:
                font = page.fonts.get(name, {})
                size = font.get('size') or sizes.get(font.get('textStyle'))
                return int(size) if size else None, font.get('family')
    return sizes.get('body'), None


def _looks(page, node, color, key):
    """Each (color, ground, state) that the text of an element may have, whose color its attribute
    key names, or color where the element names it for this text alone."""
    line = list(_up(node))
    for state in ('',) + STATES:
        for n in [None] + [n for n in line if n['whens']]:
            for when in n['whens'] if n is not None else [None]:
                ink, ground = color, 0
                for at in line:
                    for attrs in page.layers(at, when if at is n else None):
                        ink = ink or (state and attrs.get(state + 'TextColor')) or attrs.get(key)
                for at in reversed(line):
                    attrs = {}
                    for layer in page.layers(at, when if at is n else None):
                        attrs = {**layer, **attrs}
                    back = page.color(state and attrs.get(state + 'Background') or
                                      attrs.get('background'))
                    if back is not None:
                        ground = _over(back, int(attrs.get('backgroundOpacity', '255')), ground)
                if ink:
                    yield page.color(ink), ground, state or when


def _texts(node):
    """(what names it, its text style, its color) of each text of an element."""
    attrs = node['attrs']
    name = attrs.get('id') or attrs.get('text')
    if 'text' in attrs or node['tag'] in ('Label', 'Marquee'):
        yield name or attrs.get('bind'), None, None
    if node['tag'] == 'Picker':
        yield name, None, None
        if 'optionTextStyle' in attrs or 'optionTextColor' in attrs:
            yield name + ' options', attrs.get('optionTextStyle'), attrs.get('optionTextColor')
    if 'caption' in attrs:
        yield name + ' caption', attrs.get('captionTextStyle'), attrs.get('captionTextColor')


def _note(page, name):
    """The entry of NOTES for a text of a page, or None."""
    return next((k for k in NOTES if k[0] == page and fnmatch.fnmatchcase(name, k[1])), None)


def check(root):
    """(path, line, message) of each text of the system's pages that is hard to read."""
    folder = os.path.join(root, SYSTEM)
    if not os.path.isdir(folder) or not os.path.isfile(os.path.join(root, STYLES)):
        return
    sizes = read_sizes(os.path.join(root, STYLES))
    used = set()
    for where, dirs, names in sorted(os.walk(folder)):
        for file in sorted(n for n in names if n.endswith('.xml')):
            path = os.path.join(where, file)
            rel = os.path.relpath(path, root)
            short = os.path.relpath(path, folder)
            page = Page(path)
            for node in page.nodes:
                for name, style, color in _texts(node):
                    size, family = _size(page, sizes, node, style)
                    if family == ICONS:
                        continue
                    note = _note(short, name)
                    if size is not None and size < READ:
                        used.add(note)
                        if size < NOTE or not note:
                            yield (rel, node['line'], '%s is %d px, less than the %d of %s'
                                   % (name, size, NOTE if note else READ,
                                      'a note' if note else 'a text to read'))
                    seen = set()
                    for ink, ground, state in _looks(page, node, color, 'textColor'):
                        ratio = contrast(ink, ground)
                        if ratio >= CONTRAST or (ink, ground) in seen:
                            continue
                        seen.add((ink, ground))
                        yield (rel, node['line'], '%s has 0x%06x on 0x%06x%s, a contrast of %.1f, '
                               'less than %.1f' % (name, ink, ground,
                                                   ' (%s)' % state if state else '', ratio,
                                                   CONTRAST))
    if root == os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))):
        for short, name in sorted(set(NOTES) - used):
            yield (os.path.join(SYSTEM, short), 1, '%s is in NOTES of tools/check/legible.py and '
                   'needs no exception' % name)
