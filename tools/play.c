/* Find renderers and play one local file. SPDX-License-Identifier: MIT */
#include "eta_upnp.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t stop;

static void on_stop(int sig)
{
    (void)sig;
    stop = 1;
}

static void usage(void)
{
    fprintf(stderr, "usage: eta-upnp-play list\n       eta-upnp-play play <name> <file>\n");
}

int main(int argc, char **argv)
{
    eta_upnp *u;
    signal(SIGINT, on_stop);
    signal(SIGTERM, on_stop);
    u = eta_upnp_open();
    int i, n;
    eta_upnp_renderer r;
    if (!u) { fprintf(stderr, "UPnP did not start\n"); return 1; }
    if (eta_upnp_search(u, 3) < 0) { fprintf(stderr, "%s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
    n = eta_upnp_count(u);
    if (argc >= 2 && !strcmp(argv[1], "list")) {
        for (i = 0; i < n; i++) {
            eta_upnp_at(u, i, &r);
            printf("%s\t%s\t%s\n", r.kind == ETA_UPNP_OPENHOME ? "openhome" : "av", r.name, r.id);
        }
        eta_upnp_close(u);
        return 0;
    }
    if (argc < 4 || strcmp(argv[1], "play")) { usage(); eta_upnp_close(u); return 2; }
    for (i = 0; i < n; i++) {
        eta_upnp_at(u, i, &r);
        if (!strcmp(r.name, argv[2]) || !strcmp(r.id, argv[2])) {
            eta_upnp_state st;
            if (eta_upnp_play_file(u, r.id, argv[3]) < 0) { fprintf(stderr, "%s\n", eta_upnp_why(u)); eta_upnp_close(u); return 1; }
            sleep(2);
            eta_upnp_status(u, r.id, &st, NULL, NULL);
            printf("%s\n", st == ETA_UPNP_PLAYING ? "playing" : st == ETA_UPNP_BUSY ? "busy" : "started");
            fflush(stdout);
            if (st == ETA_UPNP_STOPPED) { eta_upnp_close(u); return 1; }
            while (!stop) pause();
            eta_upnp_close(u);
            return 0;
        }
    }
    fprintf(stderr, "no renderer named %s\n", argv[2]);
    eta_upnp_close(u);
    return 1;
}
