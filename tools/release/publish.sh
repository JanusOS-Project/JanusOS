#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: publish.sh [--list] TAG [DIRECTORY]
#
# Gives out what verify.py let through: the files of DIRECTORY/dist and the text of
# DIRECTORY/notes.md, out/release by default, as the GitHub release of TAG. It is a draft, which
# only the repository's own people see, until every file is up and has the sum it had here; then it
# becomes public. Run again after a failure it starts over with a new draft. A release that is
# public already is left as it is, and that is an error: what was given out does not change.
#
# --list only says what would go out. Otherwise it needs gh, with $GH_TOKEN for this repository.

set -euo pipefail

list=
[[ ${1:-} == --list ]] && { list=1; shift; }
tag=${1:?usage: publish.sh [--list] TAG [DIRECTORY]}
from=${2:-out/release}

cd "$from/dist"
sha256sum --check --quiet SHA256SUMS
if [[ -n $list ]]; then
	echo "The release $tag would have $(ls | wc -l) files:"
	ls -l | awk 'NR > 1 { printf "%12d  %s\n", $5, $9 }'
	echo
	cat ../notes.md
	exit
fi

draft=$(gh release view "$tag" --json isDraft --jq .isDraft 2>/dev/null || echo none)
case $draft in
none) ;;
true) gh release delete "$tag" --yes ;;
*) echo "publish.sh: $tag is public already"; exit 1 ;;
esac
gh release create "$tag" --draft --verify-tag --title "JanusOS ${tag#v}" --notes-file ../notes.md -- *
# GitHub's own sums of what it holds
gh release view "$tag" --json assets --jq '.assets[] | .digest + "  " + .name' |
	sed 's/^sha256://' | sort -k2 > ../published
sha256sum -- * | sort -k2 | diff - ../published || {
	echo "publish.sh: what is on GitHub is not what was verified: $tag stays a draft"
	exit 1
}
gh release edit "$tag" --draft=false
gh release view "$tag" --json url --jq .url
