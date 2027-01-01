#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: publish.sh [--list] TAG [DIRECTORY]
#
# Puts what verify.py let through on GitHub: the files of DIRECTORY/dist and the text of
# DIRECTORY/notes.md, out/release/<program> by default, as a draft of the release of TAG, jbm-v0.0.2
# or janusos-v0.0.2. Only the repository's own people see a draft. When every file is up and has the
# sum it had here, it prints the command that makes the release public, and ends: that one is its
# owner's to run. Run again it starts over with a new draft, after a failure or not. A release that
# is public already is left as it is, and that is an error: what was given out does not change.
#
# The command says whether the release is GitHub's "latest", which a draft cannot be nor keep for
# later: published without a word of it, any release becomes the latest. JanusOS's is, JBM's is not.
#
# --list only says what would go up. Otherwise it needs gh, with $GH_TOKEN for this repository.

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
public="gh release edit $tag${GH_REPO:+ --repo $GH_REPO} --draft=false $latest"

cd "${2:-out/release/$program}/dist"
sha256sum --check --quiet SHA256SUMS
# Named after the tag as nothing else in there is
[[ -e symbols-$tag.tar.xz ]] || { echo "publish.sh: $PWD has not the files of $tag"; exit 1; }
if [[ -n $list ]]; then
	echo "The draft of $tag, \"$title\", would have $(ls | wc -l) files:"
	ls -l | awk 'NR > 1 { printf "%12d  %s\n", $5, $9 }'
	echo
	cat ../notes.md
	echo
	echo "It would be made public with: $public"
	exit
fi

# Only a release that is not there is none: with GitHub out of reach there may be one
if draft=$(gh release view "$tag" --json isDraft --jq .isDraft 2> ../view); then
	:
elif grep -q 'release not found' ../view; then
	draft=none
else
	cat ../view
	echo "publish.sh: whether there is a release $tag is not known: nothing was done"
	exit 1
fi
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
	echo "publish.sh: what is on GitHub is not what was verified: do not publish the draft of $tag"
	exit 1
}
echo "$tag is a draft with every file as it was verified:"
gh release view "$tag" --json url --jq .url
echo "Look at it, then make it public with this command, not on the page:"
echo "    $public"
