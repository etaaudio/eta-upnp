/* Line commands for ETA Player. SPDX-License-Identifier: MIT */
#include "eta_upnp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void json_str(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { putchar('\\'); putchar((char)c); }
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar((char)c);
    }
    putchar('"');
}

static void ok(void)
{
    puts("{\"ok\":true}");
    fflush(stdout);
}

static void fail(const char *why)
{
    fputs("{\"ok\":false,\"error\":", stdout);
    json_str(why && why[0] ? why : "failed");
    puts("}");
    fflush(stdout);
}

static const char *kind_name(eta_upnp_kind kind)
{
    return kind == ETA_UPNP_OPENHOME ? "openhome" : "av";
}

static const char *state_name(eta_upnp_state st)
{
    if (st == ETA_UPNP_PLAYING) return "playing";
    if (st == ETA_UPNP_PAUSED) return "paused";
    if (st == ETA_UPNP_BUSY) return "busy";
    return "stopped";
}

static void list(eta_upnp *u)
{
    int i, n;
    eta_upnp_renderer r;
    if (eta_upnp_search(u, 3) < 0) { fail(eta_upnp_why(u)); return; }
    n = eta_upnp_count(u);
    fputs("{\"ok\":true,\"renderers\":[", stdout);
    for (i = 0; i < n; i++) {
        eta_upnp_at(u, i, &r);
        if (i) putchar(',');
        fputs("{\"id\":", stdout);
        json_str(r.id);
        fputs(",\"name\":", stdout);
        json_str(r.name);
        printf(",\"kind\":\"%s\"}", kind_name(r.kind));
    }
    puts("]}");
    fflush(stdout);
}

static int need_id(const char *id)
{
    if (id[0]) return 0;
    fail("no renderer is chosen");
    return -1;
}

static void status(eta_upnp *u, const char *id)
{
    eta_upnp_state st;
    int pos = 0, vol = 0;
    if (need_id(id) < 0) return;
    if (eta_upnp_status(u, id, &st, &pos, &vol) < 0) { fail(eta_upnp_why(u)); return; }
    printf("{\"ok\":true,\"state\":\"%s\",\"position\":%d,\"volume\":%d}\n", state_name(st), pos, vol);
    fflush(stdout);
}

static char *word(char **rest)
{
    char *s = *rest, *e;
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) { *rest = s; return NULL; }
    e = s;
    while (*e && *e != ' ' && *e != '\t') e++;
    if (*e) *e++ = 0;
    *rest = e;
    return s;
}

static char *tail(char *rest)
{
    while (*rest == ' ' || *rest == '\t') rest++;
    return rest;
}

int main(void)
{
    eta_upnp *u = eta_upnp_open();
    char line[4096], id[ETA_UPNP_ID] = "";
    if (!u) { fail("UPnP did not start"); return 1; }
    while (fgets(line, sizeof line, stdin)) {
        char *rest = line, *cmd, *a, *b;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        if (n && line[n - 1] == '\r') line[--n] = 0;
        cmd = word(&rest);
        if (!cmd) continue;
        if (!strcmp(cmd, "list")) { list(u); continue; }
        if (!strcmp(cmd, "play")) {
            a = word(&rest);
            b = tail(rest);
            if (!a || !b[0]) { fail("play needs a renderer and a file"); continue; }
            if (eta_upnp_play_file(u, a, b) < 0) { fail(eta_upnp_why(u)); continue; }
            snprintf(id, sizeof id, "%s", a);
            ok();
            continue;
        }
        if (!strcmp(cmd, "pause") || !strcmp(cmd, "resume") || !strcmp(cmd, "stop")) {
            int rc;
            if (need_id(id) < 0) continue;
            if (!strcmp(cmd, "pause")) rc = eta_upnp_pause(u, id);
            else if (!strcmp(cmd, "resume")) rc = eta_upnp_resume(u, id);
            else rc = eta_upnp_stop(u, id);
            if (rc < 0) fail(eta_upnp_why(u));
            else ok();
            continue;
        }
        if (!strcmp(cmd, "seek") || !strcmp(cmd, "volume")) {
            char *end;
            long v;
            a = word(&rest);
            if (!a) { fail("that command needs a number"); continue; }
            v = strtol(a, &end, 10);
            if (*end || v < 0 || v > 100000) { fail("that number is out of range"); continue; }
            if (need_id(id) < 0) continue;
            if (!strcmp(cmd, "seek")) {
                if (eta_upnp_seek(u, id, (int)v) < 0) fail(eta_upnp_why(u));
                else ok();
            } else {
                if (v > 100) { fail("that number is out of range"); continue; }
                if (eta_upnp_volume(u, id, (int)v) < 0) fail(eta_upnp_why(u));
                else ok();
            }
            continue;
        }
        if (!strcmp(cmd, "status")) { status(u, id); continue; }
        fail("unknown command");
    }
    eta_upnp_close(u);
    return 0;
}
