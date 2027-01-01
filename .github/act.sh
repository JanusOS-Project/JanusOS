#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Usage: .github/act.sh [-C TREE] [-w WORK] ci|release [TAG|PROGRAM] [act's options]
#
# Runs a workflow on this machine with act (https://nektosact.com) and docker, in containers of
# Ubuntu 24.04 as GitHub's: ci.yml as a push to main does, release.yml as a push of TAG, jbm-v0.0.2
# or janusos-v0.0.2, or as started by hand, a rehearsal, for PROGRAM: jbm, janusos or both, which it
# is without one. Nothing is published, whatever the workflow.
#
# TREE is a clone of the repository, the current directory by default. Make one for a release: it
# is to have the tag, which the repository itself gets only when the release is meant
# (docs/development/release.md). WORK, build/act in TREE by default, keeps what is fetched from
# one run to the next, some 2 GB, and what the jobs hand over, in WORK/handover, one run's at a
# time. JOBS and CPUS, 4 each by default as GitHub's machines have, are for each job. act's
# --concurrent-jobs N is for how many run at once, where the up to 4 of one matrix count as one.
# With SIFLI02_KEYS set the keys are taken from there instead of from the network.

set -euo pipefail

tree=$PWD work=
while getopts C:w: o; do
	case $o in
	C) tree=$(cd "$OPTARG" && pwd) ;;
	w) work=$OPTARG ;;
	*) exit 2 ;;
	esac
done
shift $((OPTIND - 1))
workflow=${1:?usage: act.sh [-C TREE] [-w WORK] ci|release [TAG|PROGRAM] [act options]}
shift
tag='' program=both
if [[ $workflow == release ]]; then
	case ${1:-} in
	v[0-9]* | [a-z]*-v*) tag=$1; shift ;;
	jbm | janusos | both) program=$1; shift ;;
	esac
fi
work=${work:-$tree/build/act}
mkdir -p "$work"
work=$(cd "$work" && pwd)
rm -rf "$work/handover"
mkdir -p "$work/handover"

head=$(git -C "$tree" rev-parse HEAD)
event=push inputs=
case $workflow,$tag in
ci,) ref=refs/heads/main ;;
release,?*) ref=refs/tags/$tag ;;
release,)
	event=workflow_dispatch inputs="\"inputs\": {\"program\": \"$program\"}, "
	ref=refs/heads/$(git -C "$tree" rev-parse --abbrev-ref HEAD) ;;
*) echo "act.sh: $workflow is ci or release" >&2; exit 2 ;;
esac
printf '{"ref": "%s", "after": "%s", %s"repository": {"default_branch": "main"}}\n' \
	"$ref" "$head" "$inputs" > "$work/event.json"

container="--cpus ${CPUS:-4} -v $work/handover:/handover:z"
env=(--env JANUS_HANDOVER=/handover --env JOBS="${JOBS:-4}")
if [[ -n ${SIFLI02_KEYS:-} ]]; then
	container+=" -v $(cd "$SIFLI02_KEYS" && pwd):/keys:ro,z"
	env+=(--env SIFLI02_KEYS=/keys)
fi

# A network of its own, no way to the machine's docker, and no image pulled in passing. An action
# is fetched once, as the hash it is pinned to is of one content, and into the new cache: from
# the old one act takes a file away from one job while it copies it for another
exec act "$event" -C "$tree" -W ".github/workflows/$workflow.yml" -e "$work/event.json" \
	-P ubuntu-24.04=ghcr.io/catthehacker/ubuntu:act-24.04 --pull=false --rm \
	--network bridge --container-daemon-socket - \
	--container-options "$container" "${env[@]}" \
	--use-new-action-cache --action-offline-mode --action-cache-path "$work/actions" \
	--cache-server-path "$work/cache" "$@"
