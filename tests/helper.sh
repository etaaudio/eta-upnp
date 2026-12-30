#!/bin/sh
# Drive the helper against one fixture renderer. SPDX-License-Identifier: MIT
set -e
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY all_proxy
export no_proxy='*'
cd "$(dirname "$0")/.."
root=$(pwd)
kind=$1
name=$2
tmpdir=$(mktemp -d)
trap 'kill $fx $hp 2>/dev/null || true; exec 3>&-; rm -rf "$tmpdir"' EXIT
fx=; hp=

"$root/tests/fixture" "$kind" >"$tmpdir/fx.log" 2>&1 &
fx=$!
sleep 1

mkfifo "$tmpdir/in"
"$root/tools/eta-upnp-helper" <"$tmpdir/in" >"$tmpdir/out" 2>"$tmpdir/err" &
hp=$!
exec 3>"$tmpdir/in"

ask() {
    printf '%s\n' "$1" >&3
    i=0
    while [ $i -lt 40 ]; do
        if [ "$(wc -l <"$tmpdir/out")" -ge "$2" ]; then return 0; fi
        if ! kill -0 "$hp" 2>/dev/null; then return 1; fi
        i=$((i + 1))
        sleep 0.25
    done
    return 1
}

ask list 1
id=$(sed -n 's/.*"id":"\([^"]*\)".*"name":"'"$name"'".*/\1/p' "$tmpdir/out" | head -n 1)
if [ -z "$id" ]; then
    echo "helper list missed $name" >&2
    cat "$tmpdir/out" "$tmpdir/err" >&2
    exit 1
fi

python3 - "$tmpdir/tone.wav" <<'PY'
import struct, sys
path = sys.argv[1]
data = bytes([128]) * 80000
hdr = b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", len(data))
open(path, "wb").write(hdr + data)
PY

ask "play $id $tmpdir/tone.wav" 2
grep -q '"ok":true' "$tmpdir/out"
sleep 1
ask status 3
grep -q '"state":"playing"' "$tmpdir/out"
ask pause 4
ask status 5
grep -q '"state":"paused"' "$tmpdir/out"
ask resume 6
ask "seek 1" 7
ask "volume 40" 8
ask status 9
grep -q '"volume":40' "$tmpdir/out"
ask stop 10
ask status 11
grep -q '"state":"stopped"' "$tmpdir/out"

exec 3>&-
kill "$hp"
wait "$hp" 2>/dev/null || true
hp=
awk '/^FETCHED / { n++; if ($2 < 8044) bad=1 } END { exit !(n > 0 && !bad) }' "$tmpdir/fx.log"
echo "ok   helper $kind $name"
