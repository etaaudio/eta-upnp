# upmpdcli and MPD for the library's CI test. SPDX-License-Identifier: MIT
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        ca-certificates gnupg mpd mpc software-properties-common \
    && add-apt-repository -y ppa:jean-francois-dockes/upnpp1 \
    && apt-get update \
    && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends upmpdcli \
    && rm -rf /var/lib/apt/lists/*
COPY tests/mpd.conf /etc/mpd.conf
COPY tests/upmpdcli.conf /etc/upmpdcli.conf
CMD ["sh", "-c", "mkdir -p /var/lib/mpd/music /var/lib/mpd/playlists /run/mpd && mpd /etc/mpd.conf && exec upmpdcli -c /etc/upmpdcli.conf"]
