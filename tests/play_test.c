/* Drive the library against a fixture renderer. SPDX-License-Identifier: MIT */
#include "eta_upnp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void put32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

static int write_wav(const char *path)
{
    unsigned char hdr[44];
    FILE *f = fopen(path, "wb");
    unsigned i;
    if (!f) return -1;
    memcpy(hdr, "RIFF", 4); put32(hdr + 4, 36 + 8000); memcpy(hdr + 8, "WAVEfmt ", 8);
    put32(hdr + 16, 16); hdr[20] = 1; hdr[21] = 0; hdr[22] = 1; hdr[23] = 0;
    put32(hdr + 24, 8000); put32(hdr + 28, 8000); hdr[32] = 1; hdr[33] = 0; hdr[34] = 8; hdr[35] = 0;
    memcpy(hdr + 36, "data", 4); put32(hdr + 40, 8000);
    fwrite(hdr, 1, 44, f);
    for (i = 0; i < 8000; i++) fputc(128, f);
    fclose(f);
    return 0;
}

static int find_name(eta_upnp *u, const char *name, eta_upnp_renderer *out)
{
    int i, n = eta_upnp_count(u);
    for (i = 0; i < n; i++) {
        eta_upnp_at(u, i, out);
        if (!strcmp(out->name, name)) return 0;
    }
    return -1;
}

int main(int argc, char **argv)
{
    eta_upnp *u;
    eta_upnp_renderer r;
    eta_upnp_state st;
    int pos = 0, vol = 0, i, tries;
    const char *want, *kind, *wav;
    const char *location = argc > 4 ? argv[4] : NULL;
    if (argc < 4) { fprintf(stderr, "usage: play_test av|oh wav name [location]\n"); return 2; }
    kind = argv[1];
    wav = argv[2];
    want = argv[3];
    if (write_wav(wav) < 0) { perror(wav); return 1; }
    u = eta_upnp_open();
    if (!u) { fprintf(stderr, "open failed\n"); return 1; }
    for (tries = 0; tries < 2; tries++) {
        if (eta_upnp_search(u, 2) < 0) { fprintf(stderr, "search: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
        if (find_name(u, want, &r) == 0) break;
    }
    if (find_name(u, want, &r) < 0 && location) eta_upnp_add(u, location);
    if (find_name(u, want, &r) < 0) {
        fprintf(stderr, "did not find %s among %d renderers\n", want, eta_upnp_count(u));
        for (i = 0; i < eta_upnp_count(u); i++) { eta_upnp_at(u, i, &r); fprintf(stderr, "  %s %s\n", r.name, r.id); }
        eta_upnp_close(u);
        return 1;
    }
    if ((!strcmp(kind, "oh") && r.kind != ETA_UPNP_OPENHOME) || (!strcmp(kind, "av") && r.kind != ETA_UPNP_AV)) {
        fprintf(stderr, "%s has the wrong protocol\n", want);
        eta_upnp_close(u);
        return 1;
    }
    if (eta_upnp_play_file(u, r.id, wav) < 0) { fprintf(stderr, "play: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    sleep(1);
    if (eta_upnp_status(u, r.id, &st, &pos, &vol) < 0 || st != ETA_UPNP_PLAYING) {
        fprintf(stderr, "not playing after play (%d) %s\n", st, eta_upnp_why(u));
        eta_upnp_close(u);
        return 1;
    }
    if (eta_upnp_pause(u, r.id) < 0) { fprintf(stderr, "pause: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    eta_upnp_status(u, r.id, &st, &pos, &vol);
    if (st != ETA_UPNP_PAUSED) { fprintf(stderr, "not paused (%d)\n", st); eta_upnp_close(u); return 1; }
    if (eta_upnp_resume(u, r.id) < 0) { fprintf(stderr, "resume: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    if (eta_upnp_seek(u, r.id, 1) < 0) { fprintf(stderr, "seek: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    if (eta_upnp_volume(u, r.id, 40) < 0) { fprintf(stderr, "volume: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    eta_upnp_status(u, r.id, &st, &pos, &vol);
    if (vol != 40) { fprintf(stderr, "volume is %d\n", vol); eta_upnp_close(u); return 1; }
    if (eta_upnp_stop(u, r.id) < 0) { fprintf(stderr, "stop: %s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    eta_upnp_status(u, r.id, &st, &pos, &vol);
    if (st != ETA_UPNP_STOPPED) { fprintf(stderr, "not stopped (%d)\n", st); eta_upnp_close(u); return 1; }
    printf("ok   %s %s\n", kind, want);
    eta_upnp_close(u);
    return 0;
}
