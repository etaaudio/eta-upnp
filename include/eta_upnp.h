/* UPnP AV and OpenHome renderers: find them, play a local file, and steer transport.
 * SPDX-License-Identifier: MIT
 *
 * One session talks to the LAN. Discovery prefers OpenHome when a device has a
 * Playlist service, and uses UPnP AV otherwise. Playback serves the original
 * file over HTTP. The session is not for several threads at once. */
#ifndef ETA_UPNP_H
#define ETA_UPNP_H

#include <stdbool.h>
#include <stddef.h>

enum { ETA_UPNP_ID = 128, ETA_UPNP_NAME = 128, ETA_UPNP_WHY = 160 };

typedef enum { ETA_UPNP_OPENHOME, ETA_UPNP_AV } eta_upnp_kind;

typedef enum {
    ETA_UPNP_STOPPED,
    ETA_UPNP_PLAYING,
    ETA_UPNP_PAUSED,
    ETA_UPNP_BUSY
} eta_upnp_state;

typedef struct {
    char id[ETA_UPNP_ID];
    char name[ETA_UPNP_NAME];
    eta_upnp_kind kind;
} eta_upnp_renderer;

typedef struct eta_upnp eta_upnp;

eta_upnp *eta_upnp_open(void);
void eta_upnp_close(eta_upnp *u);

/* Looks for renderers for `seconds` (1 to 5). Replaces the previous list. */
int eta_upnp_search(eta_upnp *u, int seconds);
/* Loads one description URL. Used when SSDP is blocked, and by the tests. */
int eta_upnp_add(eta_upnp *u, const char *location);
int eta_upnp_count(const eta_upnp *u);
bool eta_upnp_at(const eta_upnp *u, int i, eta_upnp_renderer *out);

/* Serves `path` as it is, then starts it on renderer `id`. */
int eta_upnp_play_file(eta_upnp *u, const char *id, const char *path);
int eta_upnp_pause(eta_upnp *u, const char *id);
int eta_upnp_resume(eta_upnp *u, const char *id);
int eta_upnp_stop(eta_upnp *u, const char *id);
int eta_upnp_seek(eta_upnp *u, const char *id, int seconds);
int eta_upnp_volume(eta_upnp *u, const char *id, int percent);

/* Reads transport from events when they have arrived, otherwise from the renderer. */
int eta_upnp_status(eta_upnp *u, const char *id, eta_upnp_state *state, int *position, int *volume);

const char *eta_upnp_why(const eta_upnp *u);

#endif
