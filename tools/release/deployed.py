#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: deployed.py [--github FILE]
#
# Which commit of Janus-WebOTA the install page that is out was made of: a release is tried with
# that one, as it is what people will install it with, not with what its main has by now. Prints
# webota=COMMIT, and puts it into FILE too, a step's $GITHUB_OUTPUT.
#
# The page does not say it itself. It is given out by the last job of that repository's workflow
# pages.yml, for a push to main or started there by hand, so it is the commit of the newest such run
# that went well to its end. A run on its schedule gives out that same commit again
# (Janus-WebOTA, tools/look.mjs, which goes by the same rule).
#
# When this cannot be found out it stops with exit status 1 and says why. There is no other commit
# to take: a release tried with a page that nobody has would look tried and not be. GITHUB_TOKEN, if
# set, is sent to GitHub's API, which answers more requests with one. Any token will do.

import argparse
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import release
from release import Stop

API = 'https://api.github.com/repos/JanusOS-Project/Janus-WebOTA'
EVENTS = ('push', 'workflow_dispatch')
TRIES = 3
# Seconds
TIMEOUT = 30
PAUSE = 5


def ask(url, token=None, pause=PAUSE):
    """What the API says at url, tried again only if it may be another answer the next time."""
    headers = {'Accept': 'application/vnd.github+json', 'X-GitHub-Api-Version': '2022-11-28',
               'User-Agent': 'release-check'}
    if token:
        headers['Authorization'] = 'Bearer ' + token
    for n in range(1, TRIES + 1):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=headers),
                                        timeout=TIMEOUT) as r:
                return json.load(r)
        except urllib.error.HTTPError as e:
            why, again = 'HTTP %d %s' % (e.code, e.reason), e.code >= 500
            e.close()
        except (OSError, ValueError) as e:
            why, again = str(e), True
        if not again:
            break
        if n < TRIES:
            time.sleep(pause)
    raise Stop('which page is out is not known: %s: %s' % (url, why))


def commit(api=API, token=None, pause=PAUSE):
    """The commit of Janus-WebOTA that the page which is out is of."""
    runs = []
    for event in EVENTS:
        got = ask('%s/actions/workflows/pages.yml/runs?branch=main&event=%s&status=success'
                  '&per_page=1' % (api, event), token, pause)
        found = got.get('workflow_runs') if isinstance(got, dict) else None
        if not isinstance(found, list):
            raise Stop('which page is out is not known: GitHub answers with no list of runs')
        runs += found
    # That is what was asked for. Looked at all the same, as the release hangs on it
    runs = [r for r in runs if isinstance(r, dict) and r.get('event') in EVENTS
            and r.get('head_branch') == 'main' and r.get('conclusion') == 'success'
            and isinstance(r.get('created_at'), str)
            and re.fullmatch('[0-9a-f]{40}', str(r.get('head_sha')))]
    if not runs:
        raise Stop('which page is out is not known: no run of pages.yml for the main of '
                   'Janus-WebOTA has gone well')
    return max(runs, key=lambda r: r['created_at'])['head_sha']


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--github')
    a = p.parse_args()
    line = 'webota=%s\n' % commit(token=os.environ.get('GITHUB_TOKEN'))
    print('the page that is out is of Janus-WebOTA\'s commit:')
    print(line, end='')
    if a.github:
        with open(a.github, 'a', encoding='utf-8') as f:
            f.write(line)


if __name__ == '__main__':
    release.main(main)
