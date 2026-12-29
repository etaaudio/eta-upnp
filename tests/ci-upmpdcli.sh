#!/bin/sh
# Build the upmpdcli image, play a local WAV through OpenHome and through UPnP AV. SPDX-License-Identifier: MIT
set -e
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY all_proxy
export no_proxy='*'
cd "$(dirname "$0")/.."
root=$(pwd)
wav=$(mktemp /tmp/eta-upnp-XXXXXX.wav)
trap 'docker rm -f eta-upmpd >/dev/null 2>&1 || true; rm -f "$wav"' EXIT

python3 - "$wav" <<'PY'
import struct, sys
n = 8000
data = b"\x80" * n
hdr = b"RIFF" + struct.pack("<I", 36 + n) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", n)
open(sys.argv[1], "wb").write(hdr + data)
PY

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
    docker logs eta-upmpd || true
    exit 1
fi
if ! "$root/tools/eta-upnp-play" play eta-upnp-oh "$wav"; then
    docker logs eta-upmpd || true
    docker exec eta-upmpd mpc || true
    exit 1
fi
sleep 1
if ! docker exec eta-upmpd mpc | grep -q playing; then
    docker logs eta-upmpd || true
    docker exec eta-upmpd mpc || true
    exit 1
fi
if ! "$root/tools/eta-upnp-play" play eta-upnp-av "$wav"; then
    docker logs eta-upmpd || true
    docker exec eta-upmpd mpc || true
    exit 1
fi
sleep 1
if ! docker exec eta-upmpd mpc | grep -q playing; then
    docker logs eta-upmpd || true
    docker exec eta-upmpd mpc || true
    exit 1
fi
echo "ok   upmpdcli"
