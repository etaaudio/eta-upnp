# eta-upnp

A C11 library that finds UPnP AV and OpenHome renderers on the LAN, plays a local file on one of them, and sends play, pause, stop, seek and volume.

ETA Player stays on its own output by default. This library is the part a later signed add-on will load so Play To can offer those renderers.

The public home for this code is meant to be `etaaudio/eta-upnp`. Until that repository exists, the sources live in this folder.

## Build

Needs pupnp 22.5.0 or newer (`libupnp`).

```
make -C eta-upnp
make -C eta-upnp test
```

`tests/run.sh` starts two fixture renderers on this machine. CI also runs `tests/ci-upmpdcli.sh`, which starts upmpdcli in Docker. Ubuntu 24.04 has no upmpdcli package, so the image installs it from the upstream PPA.

`eta-upnp-play play` keeps the process running after playback starts so the renderer can keep reading the file. Stop it with SIGTERM.

## What it does

- SSDP search for MediaRenderer and OpenHome Source devices
- OpenHome Playlist when that service is present, otherwise UPnP AV AVTransport
- Serves the original file over HTTP, with no conversion
- Play, pause, stop, seek, volume
- Reads transport state from the renderer and from its events

## Licence

MIT. See `LICENSE` in the ETA Player repository.
