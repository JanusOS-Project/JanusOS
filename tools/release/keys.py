#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: keys.py DIRECTORY
#
# The keys packages are signed with, into DIRECTORY, for $SIFLI02_KEYS: the example keys SiFli
# publishes with its SDK (Apache-2.0), which the watches of these models take. They are no secret,
# but not kept in this repository. Each comes from one tag of the SDK and is checked against its
# sum below; the files of $SIFLI02_KEYS are taken instead where that is set, checked the same.
# Nothing of what is in them is printed.

import hashlib
import os
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from release import Stop

FROM = 'https://raw.githubusercontent.com/OpenSiFli/SiFli-SDK/v2.5.2/tools/secureboot/sifli02/'
FILES = {
    's01.bin': '8dec091262ceb62d39d2f0bdc7151a24cf56b508f3817cecda4ceb838d2ca119',
    'sig_hash.bin': 'b721fbafb0b63c11b13a9e5eca94ae797bc66f93c5ac82a3c6a3310934ff2592',
    'sig_pri.pem': 'db68c990e31890dd2c196ec9c7833f12f8b09bee116827d24d35afa09ccbd13a',
}
# In seconds, before each further try: a busy server's 503 can last a minute
PAUSES = (2, 4, 8, 16, 32, 64)


def fetch(name):
    for pause in (*PAUSES, None):
        try:
            with urllib.request.urlopen(FROM + name, timeout=30) as r:
                return r.read(1 << 16)
        except (urllib.error.URLError, OSError) as e:
            why = e
        if pause:
            time.sleep(pause)
    raise Stop('%s does not come: %s' % (FROM + name, why))


def main():
    if len(sys.argv) != 2:
        raise Stop('usage: keys.py DIRECTORY')
    to, have = sys.argv[1], os.environ.get('SIFLI02_KEYS')
    os.makedirs(to, mode=0o700, exist_ok=True)
    for name, want in FILES.items():
        path = os.path.join(to, name)
        if os.path.exists(path) and release.sha256(path) == want:
            continue
        if have:
            with open(os.path.join(have, name), 'rb') as f:
                data = f.read(1 << 16)
        else:
            data = fetch(name)
        if hashlib.sha256(data).hexdigest() != want:
            raise Stop('%s is not the file SiFli publishes' % name)
        with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), 'wb') as f:
            f.write(data)
    print('%s: %d files, as published' % (to, len(FILES)))


if __name__ == '__main__':
    release.main(main)
