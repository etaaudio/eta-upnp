#!/bin/sh
# Fixture renderers on this machine: OpenHome, then UPnP AV. SPDX-License-Identifier: MIT
set -e
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY all_proxy
export no_proxy='*'
cd "$(dirname "$0")/.."
root=$(pwd)
tmpdir=$(mktemp -d)
trap 'kill $oh $av 2>/dev/null || true; rm -rf "$tmpdir"' EXIT
oh=; av=

"$root/tests/fixture" oh >"$tmpdir/oh.log" 2>&1 &
oh=$!
sleep 1
oh_loc=$(awk '/^LOCATION / { print $2 }' "$tmpdir/oh.log")
"$root/tests/play_test" oh "$tmpdir/tone.wav" eta-fixture-oh "$oh_loc"
sleep 1
awk '/^FETCHED / { n++; if ($2 < 8044) bad=1 } END { exit !(n > 0 && !bad) }' "$tmpdir/oh.log"
kill "$oh"
wait "$oh" 2>/dev/null || true

"$root/tests/fixture" av >"$tmpdir/av.log" 2>&1 &
av=$!
sleep 1
av_loc=$(awk '/^LOCATION / { print $2 }' "$tmpdir/av.log")
"$root/tests/play_test" av "$tmpdir/tone.wav" eta-fixture-av "$av_loc"
sleep 1
awk '/^FETCHED / { n++; if ($2 < 8044) bad=1 } END { exit !(n > 0 && !bad) }' "$tmpdir/av.log"
kill "$av"
wait "$av" 2>/dev/null || true
echo "ok   fixture renderers"
