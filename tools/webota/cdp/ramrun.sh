#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Load a development JBM package into RAM over the web page, or read the watch's log RAM, and
# save what the watch logged. Nothing is written to flash.
#
#   ramrun.sh run PKG.zip SECONDS OUTDIR
#   ramrun.sh log SECONDS OUTDIR
#
# Starts headless Chrome (chrome.sh) and drives walk.mjs; refuses every other subcommand.
# Saves walk.mjs's output to OUTDIR/walk.log and copies the downloaded <model>-log-<stamp>.txt
# from $DOWNLOADS into OUTDIR if the page saved one.
#
# Environment:
#   WATCH      the watch's Bluetooth address (required)
#   PICK       regular expression for the Bluetooth chooser (Janus)
#   PICK_ID    the addresses to pick from, by commas, if not any (walk.mjs)
#   NUMBERS    the file with the number the watch shows, to hold the page's against (walk.mjs)
#   PAGE       the web page URL, the watch's model in it (http://127.0.0.1:8777/#hk10promaxplus)
#   DOWNLOADS  where Chrome writes downloads (/tmp/cdp-dl)
#   PORT       Chrome's DevTools port (9333)
set -eu

usage() {
	echo "usage: ramrun.sh run PKG.zip SECONDS OUTDIR" >&2
	echo "       ramrun.sh log SECONDS OUTDIR" >&2
	exit 2
}

[ $# -ge 1 ] || usage
cmd=$1
shift

case "$cmd" in
run)
	[ $# -eq 3 ] || usage
	pkg=$1
	seconds=$2
	outdir=$3
	[ -f "$pkg" ] && [ -r "$pkg" ] || { echo "ramrun.sh: cannot read package: $pkg" >&2; exit 1; }
	pkg=$(CDPATH= cd -- "$(dirname "$pkg")" && pwd)/$(basename "$pkg")
	;;
log)
	[ $# -eq 2 ] || usage
	seconds=$1
	outdir=$2
	;;
*)
	echo "ramrun.sh: unknown subcommand: $cmd" >&2
	usage
	;;
esac

case "$seconds" in
''|*[!0-9]*|0)
	echo "ramrun.sh: SECONDS must be a positive integer: $seconds" >&2
	exit 1
	;;
esac

[ -n "${WATCH:-}" ] || { echo "ramrun.sh: set WATCH to the watch's Bluetooth address" >&2; exit 1; }

export WATCH
export PICK=${PICK:-Janus}
export PAGE=${PAGE:-http://127.0.0.1:8777/#hk10promaxplus}
export DOWNLOADS=${DOWNLOADS:-/tmp/cdp-dl}
export PORT=${PORT:-9333}

dir=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
ms=$((seconds * 1000))

mkdir -p "$outdir" "$DOWNLOADS"

if ! "$dir/chrome.sh"; then
	echo "ramrun.sh: chrome.sh failed" >&2
	exit 1
fi

marker=$(mktemp)
trap 'rm -f "$marker"' EXIT

rc=0
case "$cmd" in
run)
	node "$dir/walk.mjs" \
		"facts" \
		"page:janus" \
		"file:ramFile=$pkg" \
		"click:ramSend" \
		"newlog:sent in @180000" \
		"log:The program starts from RAM" \
		"reconnect:120000" \
		"facts" \
		"followlog:$ms" >"$outdir/walk.log" 2>&1 || rc=$?
	;;
log)
	node "$dir/walk.mjs" \
		"facts" \
		"followlog:$ms" >"$outdir/walk.log" 2>&1 || rc=$?
	;;
esac

for f in $(find "$DOWNLOADS" -maxdepth 1 -type f -name '*-log-*.txt' -newer "$marker"); do
	cp -p "$f" "$outdir/"
done

if [ "$rc" -ne 0 ]; then
	echo "ramrun.sh: walk.mjs failed (exit $rc, see $outdir/walk.log)" >&2
	exit "$rc"
fi
