#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Start, or start again, the headless Chrome walk.mjs drives: DevTools on $PORT (9333), a
# profile of its own, fresh each time. The watch is let go first, as Janus ($WATCH) and as the
# ones walk.mjs is to pick ($PICK_ID, by commas), the watch's own firmware's other address: a watch BlueZ still
# holds a link to, the last Chrome's, does not advertise, and the chooser does not find it. On
# Linux, Chrome has Web Bluetooth only with its experimental web platform features on.
PORT=${PORT:-9333}
[ -n "$WATCH" ] || { echo "chrome.sh: set WATCH to the watch's Bluetooth address" >&2; exit 1; }
for p in $(pgrep -f -- "--remote-debugging-port=$PORT"); do
	[ "$p" != $$ ] && kill "$p" 2>/dev/null
done
sleep 1
for w in "$WATCH" $(echo "$PICK_ID" | tr , ' '); do
	bluetoothctl disconnect "$w" >/dev/null 2>&1
done
sleep 1
rm -rf /tmp/cdp-prof
setsid nohup google-chrome-stable --headless=new --user-data-dir=/tmp/cdp-prof \
	--remote-debugging-port="$PORT" --no-first-run --enable-experimental-web-platform-features \
	about:blank >/tmp/cdp-chrome.log 2>&1 </dev/null &
sleep 3
curl -s -m 3 "http://127.0.0.1:$PORT/json/version" | grep Browser
