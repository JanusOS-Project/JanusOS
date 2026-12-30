#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: publish.sh [--list] TAG [DIRECTORY]
#
# Gives out what verify.py let through: the files of DIRECTORY/dist and the text of
# DIRECTORY/notes.md, out/release/<program> by default, as the GitHub release of TAG, jbm-v0.0.2 or
# janusos-v0.0.2. It is a draft, which only the repository's own people see, until every file is up
# and has the sum it had here; then it becomes public, JanusOS's as GitHub's "latest" and JBM's not.
# Run again after a failure it starts over with a new draft. A release that is public already is left
# as it is, and that is an error: what was given out does not change.
#
# --list only says what would go out. Otherwise it needs gh, with $GH_TOKEN for this repository.

set -euo pipefail

list=
[[ ${1:-} == --list ]] && { list=1; shift; }
tag=${1:?usage: publish.sh [--list] TAG [DIRECTORY]}
if [[ ! $tag =~ ^(jbm|janusos)-v([0-9]+\.[0-9]+\.[0-9]+)$ ]]; then
	echo "publish.sh: $tag is not of the form jbm-v0.0.2 or janusos-v0.0.2"
	exit 1
fi
program=${BASH_REMATCH[1]} number=${BASH_REMATCH[2]}
case $program in
jbm) title="Janus Boot Manager $number" latest=--latest=false ;;
janusos) title="JanusOS $number" latest=--latest ;;
esac

cd "${2:-out/release/$program}/dist"
sha256sum --check --quiet SHA256SUMS
# Named after the tag as nothing else in there is
[[ -e symbols-$tag.tar.xz ]] || { echo "publish.sh: $PWD has not the files of $tag"; exit 1; }
if [[ -n $list ]]; then
	echo "The release $tag, \"$title\", would have $(ls | wc -l) files:"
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
gh release create "$tag" --draft --verify-tag --title "$title" --notes-file ../notes.md -- *
# GitHub's own sums of what it holds
gh release view "$tag" --json assets --jq '.assets[] | .digest + "  " + .name' |
	sed 's/^sha256://' | sort -k2 > ../published
sha256sum -- * | sort -k2 | diff - ../published || {
	echo "publish.sh: what is on GitHub is not what was verified: $tag stays a draft"
	exit 1
}
gh release edit "$tag" --draft=false "$latest"
gh release view "$tag" --json url --jq .url
