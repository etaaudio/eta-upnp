#!/bin/sh
# Build the upmpdcli image, play a local WAV through OpenHome and through UPnP AV. SPDX-License-Identifier: MIT
set -e
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY all_proxy
export no_proxy='*'
cd "$(dirname "$0")/.."
root=$(pwd)
wav=$(mktemp /tmp/eta-upnp-XXXXXX.wav)
playpid=
trap 'if [ -n "$playpid" ]; then kill "$playpid" >/dev/null 2>&1 || true; fi; docker rm -f eta-upmpd >/dev/null 2>&1 || true; rm -f "$wav"' EXIT

python3 - "$wav" <<'PY'
import struct, sys
n = 80000
data = b"\x80" * n
hdr = b"RIFF" + struct.pack("<I", 36 + n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", n)
open(sys.argv[1], "wb").write(hdr + data)
PY

fail() {
    docker logs eta-upmpd || true
    docker exec eta-upmpd cat /var/log/mpd.log || true
    docker exec eta-upmpd mpc || true
    exit 1
}

wait_playing() {
    i=0
    while [ $i -lt 20 ]; do
        if docker exec eta-upmpd mpc | grep -q playing; then return 0; fi
        if [ -n "$playpid" ] && ! kill -0 "$playpid" 2>/dev/null; then return 1; fi
        i=$((i + 1))
        sleep 1
    done
    return 1
}

start_play() {
    "$root/tools/eta-upnp-play" play "$1" "$wav" &
    playpid=$!
}

stop_play() {
    if [ -n "$playpid" ]; then
        kill "$playpid" >/dev/null 2>&1 || true
        wait "$playpid" 2>/dev/null || true
        playpid=
    fi
}

docker build -t eta-upnp-upmpdcli -f tests/upmpdcli.Dockerfile .
docker rm -f eta-upmpd >/dev/null 2>&1 || true
docker run -d --name eta-upmpd --network host eta-upnp-upmpdcli
i=0
while [ $i -lt 30 ]; do
    if docker exec eta-upmpd mpc status >/dev/null 2>&1; then break; fi
    i=$((i + 1))
    sleep 1
done
if ! "$root/tools/eta-upnp-play" list; then
    fail
fi
start_play eta-upnp-oh
if ! wait_playing; then
    stop_play
    fail
fi
stop_play
docker exec eta-upmpd mpc stop >/dev/null || true
start_play eta-upnp-av
if ! wait_playing; then
    stop_play
    fail
fi
stop_play
echo "ok   upmpdcli"
