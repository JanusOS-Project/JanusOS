# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: imported by mksys.py, which checks the source of each Repeat of a page it packages, and
# by the fonts rule of check.py (check/fonts.py), which checks the glyphs of its items; not run
# on its own.
#
# A Repeat's source as the page reader reads it (docs/architecture/ui-format.md, "Repeated
# rows"): by the reader itself, gui/loader/source/repeat.c, built for the host with its C
# compiler (repeat_tool.c) once a process, so that what it takes, its limits, its diagnostics and
# the texts it makes for the items are the firmware's alone. Without a host C compiler, read()
# raises OSError, saying so.

import atexit
import os
import shutil
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
# What marks a reference to an item's field in an attribute value: {item.<field>}
MARK = '{item.'


class SourceError(ValueError):
    """Why the reader rejects a source, at a line of it."""

    def __init__(self, line, message):
        super().__init__('%d: %s' % (line, message))
        self.line = line
        self.message = message


# The directory repeat_tool is built in, or the OSError that says why it cannot be built
_built = None


def _tool():
    """The directory of repeat_tool, built from this tree's gui/loader/source/ on the first call
    and removed when the process exits; raises OSError, saying why, when it cannot be built."""
    global _built
    if _built is None:
        cc = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc')
        if not cc:
            _built = OSError('no host C compiler ($CC, cc or gcc) to build the page reader of '
                             'Repeat sources with (tools/repeat_tool.c)')
        else:
            out = tempfile.mkdtemp(prefix='repeat-tool-')
            atexit.register(shutil.rmtree, out, True)
            cmd = [cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                   '-I', os.path.join(ROOT, 'gui'), '-o', os.path.join(out, 'repeat_tool'),
                   os.path.join(HERE, 'repeat_tool.c')]
            try:
                p = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
                why = (p.stderr.strip().splitlines() or ['exit %d' % p.returncode])[0] \
                    if p.returncode else None
            except OSError as e:
                why = str(e)
            _built = OSError('cannot build gui/loader/source/repeat.c for the host with %s: %s'
                             % (cc, why)) if why else out
    if isinstance(_built, OSError):
        raise _built
    return _built


def read(data, text=''):
    """The items of a source, from its bytes, as the page reader reads them: for each its line and
    text with each {item.<field>} replaced by the item's. Raises SourceError where the reader
    rejects the source, KeyError when text refers to a field it does not have, and OSError when
    the reader cannot be built or run."""
    out = _tool()
    path = os.path.join(out, 'source')
    with open(path, 'wb') as fp:
        fp.write(data)
    p = subprocess.run([os.path.join(out, 'repeat_tool'), path, text.encode('utf-8')],
                       capture_output=True)
    items = [item.split('\t', 1) for item in p.stdout.decode('utf-8').split('\0')]
    if p.returncode == 1 and len(items[0]) == 2:
        raise SourceError(int(items[0][0]), items[0][1].rstrip('\n'))
    if p.returncode == 3:
        raise KeyError(text)
    if p.returncode:
        raise OSError('the page reader of Repeat sources (tools/repeat_tool.c) failed: %s' % (
            p.stderr.decode('utf-8', 'replace').strip() or 'exit %d' % p.returncode))
    return [(int(line), expanded) for line, expanded in items[:-1]]
