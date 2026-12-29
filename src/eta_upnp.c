/* UPnP AV and OpenHome control point. SPDX-License-Identifier: MIT */
#include "eta_upnp.h"

#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <upnp.h>
#include <ixml.h>
#include <upnptools.h>

enum { MAX_R = 32, MAX_SEEN = 64, URL = 512, PATH = 1024 };

typedef struct {
    eta_upnp_renderer pub;
    char location[URL];
    char av_ctrl[URL], av_event[URL], av_type[96];
    char rc_ctrl[URL], rc_event[URL], rc_type[96];
    char pl_ctrl[URL], pl_event[URL];
    char vol_ctrl[URL], vol_event[URL];
    Upnp_SID av_sid, rc_sid, pl_sid, vol_sid;
    eta_upnp_state state;
    int position, volume;
    unsigned oh_id;
} renderer;

struct eta_upnp {
    UpnpClient_Handle client;
    pthread_mutex_t lock;
    renderer r[MAX_R];
    int n;
    char seen[MAX_SEEN][URL];
    int nseen;
    char file[PATH];
    char mime[64];
    char why[ETA_UPNP_WHY];
};

static void fail(eta_upnp *u, const char *why)
{
    snprintf(u->why, sizeof u->why, "%s", why);
}

static void copy(char *dst, size_t cap, const char *src)
{
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

static const char *tag_in(IXML_Node *node, const char *name)
{
    IXML_NodeList *list;
    IXML_Node *found, *child;
    const char *value = NULL;
    if (!node) return NULL;
    list = ixmlElement_getElementsByTagName((IXML_Element *)node, name);
    if (!list) return NULL;
    found = ixmlNodeList_item(list, 0);
    child = found ? ixmlNode_getFirstChild(found) : NULL;
    if (child) value = ixmlNode_getNodeValue(child);
    ixmlNodeList_free(list);
    return value;
}

static const char *tag_doc(IXML_Document *doc, const char *name)
{
    return tag_in((IXML_Node *)doc, name);
}

static void url_join(const char *base, const char *rel, char *out, size_t cap)
{
    const char *slash;
    if (!rel || !rel[0]) { out[0] = 0; return; }
    if (!strncmp(rel, "http://", 7) || !strncmp(rel, "https://", 8)) { copy(out, cap, rel); return; }
    if (rel[0] == '/') {
        slash = strstr(base, "://");
        slash = slash ? strchr(slash + 3, '/') : NULL;
        if (slash) snprintf(out, cap, "%.*s%s", (int)(slash - base), base, rel);
        else snprintf(out, cap, "%s%s", base, rel);
        return;
    }
    slash = strrchr(base, '/');
    if (slash) snprintf(out, cap, "%.*s/%s", (int)(slash - base), base, rel);
    else snprintf(out, cap, "%s/%s", base, rel);
}

static const char *mime_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcasecmp(dot, ".wav")) return "audio/wav";
    if (!strcasecmp(dot, ".flac")) return "audio/flac";
    if (!strcasecmp(dot, ".mp3")) return "audio/mpeg";
    if (!strcasecmp(dot, ".aac")) return "audio/aac";
    if (!strcasecmp(dot, ".m4a")) return "audio/mp4";
    if (!strcasecmp(dot, ".aiff") || !strcasecmp(dot, ".aif")) return "audio/aiff";
    if (!strcasecmp(dot, ".ogg")) return "audio/ogg";
    if (!strcasecmp(dot, ".dsf") || !strcasecmp(dot, ".dff")) return "application/octet-stream";
    return "application/octet-stream";
}

static void xml_escape(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; *in && n + 8 < cap; in++) {
        const char *rep = NULL;
        if (*in == '&') rep = "&amp;";
        else if (*in == '<') rep = "&lt;";
        else if (*in == '>') rep = "&gt;";
        else if (*in == '"') rep = "&quot;";
        if (rep) { size_t k = strlen(rep); memcpy(out + n, rep, k); n += k; }
        else out[n++] = *in;
    }
    out[n] = 0;
}

static void didl(const char *title, const char *uri, const char *mime, char *out, size_t cap)
{
    char t[256], u[URL], m[64];
    xml_escape(title, t, sizeof t);
    xml_escape(uri, u, sizeof u);
    xml_escape(mime, m, sizeof m);
    snprintf(out, cap,
        "&lt;DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
        "xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\"&gt;"
        "&lt;item id=\"0\" parentID=\"-1\" restricted=\"1\"&gt;"
        "&lt;dc:title&gt;%s&lt;/dc:title&gt;"
        "&lt;upnp:class&gt;object.item.audioItem.musicTrack&lt;/upnp:class&gt;"
        "&lt;res protocolInfo=\"http-get:*:%s:*\"&gt;%s&lt;/res&gt;"
        "&lt;/item&gt;&lt;/DIDL-Lite&gt;",
        t, m, u);
}

static int media_info(const char *filename, UpnpFileInfo *info, const void *cookie, const void **req)
{
    eta_upnp *u = (eta_upnp *)cookie;
    struct stat st;
    (void)req;
    if (!u->file[0] || !strstr(filename, "/eta/")) return -1;
    if (stat(u->file, &st) != 0) return -1;
    UpnpFileInfo_set_FileLength(info, st.st_size);
    UpnpFileInfo_set_LastModified(info, st.st_mtime);
    UpnpFileInfo_set_IsDirectory(info, 0);
    UpnpFileInfo_set_IsReadable(info, 1);
    UpnpFileInfo_set_ContentType(info, u->mime);
    return 0;
}

static UpnpWebFileHandle media_open(const char *filename, enum UpnpOpenFileMode mode, const void *cookie, const void *req)
{
    eta_upnp *u = (eta_upnp *)cookie;
    FILE *f;
    (void)req;
    if (mode != UPNP_READ || !u->file[0] || !strstr(filename, "/eta/")) return NULL;
    f = fopen(u->file, "rb");
    return (UpnpWebFileHandle)f;
}

static int media_read(UpnpWebFileHandle h, char *buf, size_t n, const void *cookie, const void *req)
{
    (void)cookie; (void)req;
    return (int)fread(buf, 1, n, (FILE *)h);
}

static int media_seek(UpnpWebFileHandle h, off_t off, int origin, const void *cookie, const void *req)
{
    (void)cookie; (void)req;
    return fseeko((FILE *)h, off, origin);
}

static int media_close(UpnpWebFileHandle h, const void *cookie, const void *req)
{
    (void)cookie; (void)req;
    return fclose((FILE *)h);
}

static renderer *find_id(eta_upnp *u, const char *id)
{
    int i;
    for (i = 0; i < u->n; i++) if (!strcmp(u->r[i].pub.id, id)) return &u->r[i];
    return NULL;
}

static int soap(eta_upnp *u, const char *ctrl, const char *type, const char *action,
                const char **names, const char **vals, int nargs, IXML_Document **resp)
{
    IXML_Document *req = NULL;
    int i, rc;
    *resp = NULL;
    for (i = 0; i < nargs; i++) {
        rc = UpnpAddToAction(&req, action, type, names[i], vals[i] ? vals[i] : "");
        if (rc != UPNP_E_SUCCESS) { fail(u, "could not build the SOAP action"); return -1; }
    }
    if (!req) req = UpnpMakeAction(action, type, 0, NULL);
    if (!req) { fail(u, "could not build the SOAP action"); return -1; }
    rc = UpnpSendAction(u->client, ctrl, type, NULL, req, resp);
    ixmlDocument_free(req);
    if (rc != UPNP_E_SUCCESS) { fail(u, "the renderer refused the action"); return -1; }
    return 0;
}

static int soap0(eta_upnp *u, const char *ctrl, const char *type, const char *action)
{
    IXML_Document *resp = NULL;
    int rc = soap(u, ctrl, type, action, NULL, NULL, 0, &resp);
    if (resp) ixmlDocument_free(resp);
    return rc;
}

static eta_upnp_state parse_state(const char *s)
{
    if (!s) return ETA_UPNP_STOPPED;
    if (!strcasecmp(s, "PLAYING") || !strcasecmp(s, "Playing")) return ETA_UPNP_PLAYING;
    if (!strcasecmp(s, "PAUSED_PLAYBACK") || !strcasecmp(s, "Paused") || !strcasecmp(s, "PAUSED")) return ETA_UPNP_PAUSED;
    if (!strcasecmp(s, "TRANSITIONING") || !strcasecmp(s, "Buffering")) return ETA_UPNP_BUSY;
    return ETA_UPNP_STOPPED;
}

static int hms(const char *s)
{
    int h = 0, m = 0, sec = 0;
    if (!s || !s[0] || !strcmp(s, "NOT_IMPLEMENTED")) return 0;
    if (sscanf(s, "%d:%d:%d", &h, &m, &sec) == 3) return h * 3600 + m * 60 + sec;
    if (sscanf(s, "%d:%d", &m, &sec) == 2) return m * 60 + sec;
    return atoi(s);
}

static void apply_event_text(renderer *r, const char *xml)
{
    const char *p;
    if (!xml) return;
    if ((p = strstr(xml, "TransportState"))) {
        if (strstr(p, "PLAYING") || strstr(p, "Playing")) r->state = ETA_UPNP_PLAYING;
        else if (strstr(p, "PAUSED") || strstr(p, "Paused")) r->state = ETA_UPNP_PAUSED;
        else if (strstr(p, "TRANSITIONING") || strstr(p, "Buffering")) r->state = ETA_UPNP_BUSY;
        else if (strstr(p, "STOPPED") || strstr(p, "Stopped")) r->state = ETA_UPNP_STOPPED;
    }
    if ((p = strstr(xml, "Volume"))) {
        const char *v = strstr(p, "val=\"");
        if (v) r->volume = atoi(v + 5);
        else {
            const char *gt = strchr(p, '>');
            if (gt) r->volume = atoi(gt + 1);
        }
    }
}

static void note_location(eta_upnp *u, const char *loc)
{
    int i;
    if (!loc || !loc[0] || u->nseen >= MAX_SEEN) return;
    for (i = 0; i < u->nseen; i++) if (!strcmp(u->seen[i], loc)) return;
    copy(u->seen[u->nseen++], URL, loc);
}

static void ssdp_send(int fd, const char *host, const char *st, int seconds)
{
    struct sockaddr_in addr;
    char req[256];
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(1900);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) return;
    snprintf(req, sizeof req,
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: %d\r\nST: %s\r\n\r\n",
        seconds > 0 ? seconds : 1, st);
    sendto(fd, req, strlen(req), 0, (struct sockaddr *)&addr, sizeof addr);
}

static void ssdp_scan(eta_upnp *u, int seconds)
{
    int fd;
    struct sockaddr_in any;
    struct timeval tv;
    const char *ip = UpnpGetServerIpAddress();
    const char *st[] = {
        "upnp:rootdevice",
        "urn:schemas-upnp-org:device:MediaRenderer:1",
        "urn:av-openhome-org:device:Source:1"
    };
    int s;
    time_t end;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    memset(&any, 0, sizeof any);
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    bind(fd, (struct sockaddr *)&any, sizeof any);
    for (s = 0; s < 3; s++) {
        ssdp_send(fd, "239.255.255.250", st[s], seconds);
        if (ip) ssdp_send(fd, ip, st[s], seconds);
    }
    end = time(NULL) + (seconds > 0 ? seconds : 1);
    while (time(NULL) <= end) {
        fd_set rfds;
        char buf[2048], *p, *e;
        ssize_t n;
        tv.tv_sec = 0;
        tv.tv_usec = 200000;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        if (select(fd + 1, &rfds, NULL, NULL, &tv) <= 0) continue;
        n = recvfrom(fd, buf, sizeof buf - 1, 0, NULL, NULL);
        if (n <= 0) continue;
        buf[n] = 0;
        p = strcasestr(buf, "LOCATION:");
        if (!p) continue;
        p = strchr(p, ':');
        if (!p) continue;
        p++;
        while (*p == ' ') p++;
        e = strstr(p, "\r\n");
        if (e) *e = 0;
        pthread_mutex_lock(&u->lock);
        note_location(u, p);
        pthread_mutex_unlock(&u->lock);
    }
    close(fd);
}

static int callback(Upnp_EventType type, void *event, void *cookie)
{
    eta_upnp *u = cookie;
    if (type == UPNP_DISCOVERY_SEARCH_RESULT || type == UPNP_DISCOVERY_ADVERTISEMENT_ALIVE) {
        const char *loc = UpnpDiscovery_get_Location_cstr((UpnpDiscovery *)event);
        pthread_mutex_lock(&u->lock);
        note_location(u, loc);
        pthread_mutex_unlock(&u->lock);
    } else if (type == UPNP_EVENT_RECEIVED) {
        UpnpEvent *ev = event;
        const char *sid = UpnpEvent_get_SID_cstr(ev);
        IXML_Document *changed = UpnpEvent_get_ChangedVariables(ev);
        DOMString xml = changed ? ixmlDocumenttoString(changed) : NULL;
        int i;
        pthread_mutex_lock(&u->lock);
        for (i = 0; i < u->n; i++) {
            renderer *r = &u->r[i];
            if (!strcmp(r->av_sid, sid) || !strcmp(r->rc_sid, sid) || !strcmp(r->pl_sid, sid) || !strcmp(r->vol_sid, sid))
                apply_event_text(r, xml);
        }
        pthread_mutex_unlock(&u->lock);
        if (xml) ixmlFreeDOMString(xml);
    }
    return 0;
}

static int subscribe(eta_upnp *u, const char *url, Upnp_SID sid)
{
    int timeout = 180;
    if (!url[0]) return 0;
    sid[0] = 0;
    return UpnpSubscribe(u->client, url, &timeout, sid) == UPNP_E_SUCCESS ? 0 : -1;
}

static int take_service(renderer *r, const char *base, IXML_Node *svc)
{
    const char *type = tag_in(svc, "serviceType");
    const char *ctrl = tag_in(svc, "controlURL");
    const char *event = tag_in(svc, "eventSubURL");
    if (!type || !ctrl) return 0;
    if (strstr(type, "AVTransport")) {
        copy(r->av_type, sizeof r->av_type, type);
        url_join(base, ctrl, r->av_ctrl, sizeof r->av_ctrl);
        url_join(base, event, r->av_event, sizeof r->av_event);
    } else if (strstr(type, "RenderingControl")) {
        copy(r->rc_type, sizeof r->rc_type, type);
        url_join(base, ctrl, r->rc_ctrl, sizeof r->rc_ctrl);
        url_join(base, event, r->rc_event, sizeof r->rc_event);
    } else if (strstr(type, "av-openhome-org:service:Playlist")) {
        url_join(base, ctrl, r->pl_ctrl, sizeof r->pl_ctrl);
        url_join(base, event, r->pl_event, sizeof r->pl_event);
    } else if (strstr(type, "av-openhome-org:service:Volume")) {
        url_join(base, ctrl, r->vol_ctrl, sizeof r->vol_ctrl);
        url_join(base, event, r->vol_event, sizeof r->vol_event);
    }
    return 0;
}

static int load_location(eta_upnp *u, const char *location)
{
    IXML_Document *doc = NULL;
    IXML_NodeList *services;
    const char *udn, *name, *urlbase;
    char base[URL];
    renderer r;
    unsigned long i, n;
    int slot = -1, k;

    if (UpnpDownloadXmlDoc(location, &doc) != UPNP_E_SUCCESS || !doc) return -1;
    memset(&r, 0, sizeof r);
    udn = tag_doc(doc, "UDN");
    name = tag_doc(doc, "friendlyName");
    urlbase = tag_doc(doc, "URLBase");
    copy(base, sizeof base, urlbase && urlbase[0] ? urlbase : location);
    copy(r.location, sizeof r.location, location);
    copy(r.pub.id, sizeof r.pub.id, udn && udn[0] ? udn : location);
    copy(r.pub.name, sizeof r.pub.name, name && name[0] ? name : r.pub.id);
    services = ixmlDocument_getElementsByTagName(doc, "service");
    n = services ? ixmlNodeList_length(services) : 0;
    for (i = 0; i < n; i++) take_service(&r, base, ixmlNodeList_item(services, i));
    if (services) ixmlNodeList_free(services);
    ixmlDocument_free(doc);

    if (r.pl_ctrl[0]) r.pub.kind = ETA_UPNP_OPENHOME;
    else if (r.av_ctrl[0]) r.pub.kind = ETA_UPNP_AV;
    else return 0;

    r.state = ETA_UPNP_STOPPED;
    r.volume = 100;
    for (k = 0; k < u->n; k++) if (!strcmp(u->r[k].pub.id, r.pub.id)) slot = k;
    if (slot < 0) {
        if (u->n >= MAX_R) return 0;
        slot = u->n++;
    } else if (u->r[slot].pub.kind == ETA_UPNP_OPENHOME && r.pub.kind == ETA_UPNP_AV) {
        return 0;
    }
    u->r[slot] = r;
    return 0;
}

eta_upnp *eta_upnp_open(void)
{
    eta_upnp *u = calloc(1, sizeof *u);
    int rc;
    if (!u) return NULL;
    pthread_mutex_init(&u->lock, NULL);
    rc = UpnpInit2(NULL, 0);
    if (rc != UPNP_E_SUCCESS) { fail(u, "UPnP did not start"); eta_upnp_close(u); return NULL; }
    if (UpnpEnableWebserver(1) != UPNP_E_SUCCESS) {
        fail(u, "the file server did not start");
        eta_upnp_close(u);
        return NULL;
    }
    /* EnableWebserver clears the virtual-directory callbacks, so set them after it. */
    UpnpVirtualDir_set_GetInfoCallback(media_info);
    UpnpVirtualDir_set_OpenCallback(media_open);
    UpnpVirtualDir_set_ReadCallback(media_read);
    UpnpVirtualDir_set_SeekCallback(media_seek);
    UpnpVirtualDir_set_CloseCallback(media_close);
    if (UpnpAddVirtualDir("/eta", u, NULL) != UPNP_E_SUCCESS) {
        fail(u, "the file server did not start");
        eta_upnp_close(u);
        return NULL;
    }
    if (UpnpRegisterClient(callback, u, &u->client) != UPNP_E_SUCCESS) {
        fail(u, "the control point did not start");
        eta_upnp_close(u);
        return NULL;
    }
    return u;
}

void eta_upnp_close(eta_upnp *u)
{
    if (!u) return;
    if (u->client) UpnpUnRegisterClient(u->client);
    UpnpRemoveVirtualDir("/eta");
    UpnpFinish();
    pthread_mutex_destroy(&u->lock);
    free(u);
}

int eta_upnp_search(eta_upnp *u, int seconds)
{
    char seen[MAX_SEEN][URL];
    int n, i;
    if (seconds < 1) seconds = 1;
    if (seconds > 5) seconds = 5;
    pthread_mutex_lock(&u->lock);
    u->nseen = 0;
    u->n = 0;
    pthread_mutex_unlock(&u->lock);
    if (UpnpSearchAsync(u->client, seconds, "urn:schemas-upnp-org:device:MediaRenderer:1", u) != UPNP_E_SUCCESS ||
        UpnpSearchAsync(u->client, seconds, "urn:av-openhome-org:device:Source:1", u) != UPNP_E_SUCCESS ||
        UpnpSearchAsync(u->client, seconds, "upnp:rootdevice", u) != UPNP_E_SUCCESS) {
        fail(u, "the search did not start");
        return -1;
    }
    ssdp_scan(u, seconds);
    pthread_mutex_lock(&u->lock);
    n = u->nseen;
    memcpy(seen, u->seen, sizeof seen);
    pthread_mutex_unlock(&u->lock);
    for (i = 0; i < n; i++) load_location(u, seen[i]);
    return 0;
}

int eta_upnp_add(eta_upnp *u, const char *location)
{
    if (!location || !location[0]) { fail(u, "no description URL"); return -1; }
    return load_location(u, location);
}

int eta_upnp_count(const eta_upnp *u) { return u->n; }

bool eta_upnp_at(const eta_upnp *u, int i, eta_upnp_renderer *out)
{
    if (i < 0 || i >= u->n) return false;
    *out = u->r[i].pub;
    return true;
}

static int serve(eta_upnp *u, const char *path, char *uri, size_t cap)
{
    const char *base, *ip;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) { fail(u, "the file is not there"); return -1; }
    copy(u->file, sizeof u->file, path);
    copy(u->mime, sizeof u->mime, mime_of(path));
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    ip = UpnpGetServerIpAddress();
    if (!ip) { fail(u, "no LAN address"); return -1; }
    snprintf(uri, cap, "http://%s:%u/eta/%s", ip, (unsigned)UpnpGetServerPort(), base);
    return 0;
}

static int play_oh(eta_upnp *u, renderer *r, const char *uri, const char *meta)
{
    IXML_Document *resp = NULL;
    const char *names[3], *vals[3];
    const char *nid;
    soap0(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "DeleteAll");
    names[0] = "AfterId"; vals[0] = "0";
    names[1] = "Uri"; vals[1] = uri;
    names[2] = "Metadata"; vals[2] = meta;
    if (soap(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "Insert", names, vals, 3, &resp) < 0) return -1;
    nid = tag_doc(resp, "NewId");
    r->oh_id = nid ? (unsigned)atoi(nid) : 0;
    ixmlDocument_free(resp);
    if (r->oh_id) {
        char id[16];
        snprintf(id, sizeof id, "%u", r->oh_id);
        names[0] = "Value"; vals[0] = id;
        soap(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "SeekId", names, vals, 1, &resp);
        if (resp) ixmlDocument_free(resp);
    }
    if (soap0(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "Play") < 0) return -1;
    subscribe(u, r->pl_event, r->pl_sid);
    subscribe(u, r->vol_event, r->vol_sid);
    r->state = ETA_UPNP_PLAYING;
    return 0;
}

static int play_av(eta_upnp *u, renderer *r, const char *uri, const char *meta)
{
    IXML_Document *resp = NULL;
    const char *names[3], *vals[3];
    names[0] = "InstanceID"; vals[0] = "0";
    names[1] = "CurrentURI"; vals[1] = uri;
    names[2] = "CurrentURIMetaData"; vals[2] = meta;
    if (soap(u, r->av_ctrl, r->av_type[0] ? r->av_type : "urn:schemas-upnp-org:service:AVTransport:1",
             "SetAVTransportURI", names, vals, 3, &resp) < 0) return -1;
    ixmlDocument_free(resp);
    names[1] = "Speed"; vals[1] = "1";
    if (soap(u, r->av_ctrl, r->av_type[0] ? r->av_type : "urn:schemas-upnp-org:service:AVTransport:1",
             "Play", names, vals, 2, &resp) < 0) return -1;
    ixmlDocument_free(resp);
    subscribe(u, r->av_event, r->av_sid);
    subscribe(u, r->rc_event, r->rc_sid);
    r->state = ETA_UPNP_PLAYING;
    return 0;
}

int eta_upnp_play_file(eta_upnp *u, const char *id, const char *path)
{
    renderer *r = find_id(u, id);
    char uri[URL], meta[2048], raw[2048];
    const char *title;
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (serve(u, path, uri, sizeof uri) < 0) return -1;
    title = strrchr(path, '/');
    title = title ? title + 1 : path;
    didl(title, uri, u->mime, meta, sizeof meta);
    /* SOAP wants the DIDL as text. The helper already escaped it for XML-in-XML storage;
     * unescape once so UpnpAddToAction can escape it for the envelope. */
    {
        char *w = raw;
        const char *p = meta;
        while (*p && (size_t)(w - raw) + 1 < sizeof raw) {
            if (!strncmp(p, "&lt;", 4)) { *w++ = '<'; p += 4; }
            else if (!strncmp(p, "&gt;", 4)) { *w++ = '>'; p += 4; }
            else if (!strncmp(p, "&amp;", 5)) { *w++ = '&'; p += 5; }
            else if (!strncmp(p, "&quot;", 6)) { *w++ = '"'; p += 6; }
            else *w++ = *p++;
        }
        *w = 0;
    }
    if (r->pub.kind == ETA_UPNP_OPENHOME) {
        if (play_oh(u, r, uri, raw) == 0) return 0;
        if (r->av_ctrl[0]) return play_av(u, r, uri, raw);
        return -1;
    }
    return play_av(u, r, uri, raw);
}

int eta_upnp_pause(eta_upnp *u, const char *id)
{
    renderer *r = find_id(u, id);
    IXML_Document *resp = NULL;
    const char *n = "InstanceID", *v = "0";
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (r->pub.kind == ETA_UPNP_OPENHOME) {
        if (soap0(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "Pause") < 0) return -1;
    } else if (soap(u, r->av_ctrl, r->av_type, "Pause", &n, &v, 1, &resp) < 0) return -1;
    if (resp) ixmlDocument_free(resp);
    r->state = ETA_UPNP_PAUSED;
    return 0;
}

int eta_upnp_resume(eta_upnp *u, const char *id)
{
    renderer *r = find_id(u, id);
    IXML_Document *resp = NULL;
    const char *names[2] = { "InstanceID", "Speed" }, *vals[2] = { "0", "1" };
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (r->pub.kind == ETA_UPNP_OPENHOME) {
        if (soap0(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "Play") < 0) return -1;
    } else if (soap(u, r->av_ctrl, r->av_type, "Play", names, vals, 2, &resp) < 0) return -1;
    if (resp) ixmlDocument_free(resp);
    r->state = ETA_UPNP_PLAYING;
    return 0;
}

int eta_upnp_stop(eta_upnp *u, const char *id)
{
    renderer *r = find_id(u, id);
    IXML_Document *resp = NULL;
    const char *n = "InstanceID", *v = "0";
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (r->pub.kind == ETA_UPNP_OPENHOME) {
        if (soap0(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "Stop") < 0) return -1;
    } else if (soap(u, r->av_ctrl, r->av_type, "Stop", &n, &v, 1, &resp) < 0) return -1;
    if (resp) ixmlDocument_free(resp);
    r->state = ETA_UPNP_STOPPED;
    return 0;
}

int eta_upnp_seek(eta_upnp *u, const char *id, int seconds)
{
    renderer *r = find_id(u, id);
    IXML_Document *resp = NULL;
    char t[32];
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (seconds < 0) seconds = 0;
    if (r->pub.kind == ETA_UPNP_OPENHOME) {
        const char *n = "Value", *v = t;
        snprintf(t, sizeof t, "%d", seconds);
        if (soap(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "SeekSecondAbsolute", &n, &v, 1, &resp) < 0) return -1;
    } else {
        const char *names[3] = { "InstanceID", "Unit", "Target" };
        const char *vals[3];
        snprintf(t, sizeof t, "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60, seconds % 60);
        vals[0] = "0"; vals[1] = "REL_TIME"; vals[2] = t;
        if (soap(u, r->av_ctrl, r->av_type, "Seek", names, vals, 3, &resp) < 0) return -1;
    }
    if (resp) ixmlDocument_free(resp);
    r->position = seconds;
    return 0;
}

int eta_upnp_volume(eta_upnp *u, const char *id, int percent)
{
    renderer *r = find_id(u, id);
    IXML_Document *resp = NULL;
    char t[8];
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    snprintf(t, sizeof t, "%d", percent);
    if (r->pub.kind == ETA_UPNP_OPENHOME && r->vol_ctrl[0]) {
        const char *n = "Value", *v = t;
        if (soap(u, r->vol_ctrl, "urn:av-openhome-org:service:Volume:1", "SetVolume", &n, &v, 1, &resp) < 0) return -1;
    } else if (r->rc_ctrl[0]) {
        const char *names[3] = { "InstanceID", "Channel", "DesiredVolume" };
        const char *vals[3] = { "0", "Master", t };
        if (soap(u, r->rc_ctrl, r->rc_type[0] ? r->rc_type : "urn:schemas-upnp-org:service:RenderingControl:1",
                 "SetVolume", names, vals, 3, &resp) < 0) return -1;
    } else { fail(u, "that renderer has no volume"); return -1; }
    if (resp) ixmlDocument_free(resp);
    r->volume = percent;
    return 0;
}

int eta_upnp_status(eta_upnp *u, const char *id, eta_upnp_state *state, int *position, int *volume)
{
    renderer *r = find_id(u, id);
    IXML_Document *resp = NULL;
    const char *n = "InstanceID", *v = "0";
    if (!r) { fail(u, "that renderer is not in the last search"); return -1; }
    if (r->pub.kind == ETA_UPNP_OPENHOME) {
        if (soap(u, r->pl_ctrl, "urn:av-openhome-org:service:Playlist:1", "TransportState", NULL, NULL, 0, &resp) == 0) {
            r->state = parse_state(tag_doc(resp, "Value"));
            ixmlDocument_free(resp);
            resp = NULL;
        }
        if (r->vol_ctrl[0] && soap(u, r->vol_ctrl, "urn:av-openhome-org:service:Volume:1", "Volume", NULL, NULL, 0, &resp) == 0) {
            const char *vol = tag_doc(resp, "Value");
            if (vol) r->volume = atoi(vol);
            ixmlDocument_free(resp);
            resp = NULL;
        }
    } else {
        if (soap(u, r->av_ctrl, r->av_type, "GetTransportInfo", &n, &v, 1, &resp) == 0) {
            r->state = parse_state(tag_doc(resp, "CurrentTransportState"));
            ixmlDocument_free(resp);
            resp = NULL;
        }
        if (soap(u, r->av_ctrl, r->av_type, "GetPositionInfo", &n, &v, 1, &resp) == 0) {
            r->position = hms(tag_doc(resp, "RelTime"));
            ixmlDocument_free(resp);
            resp = NULL;
        }
        if (r->rc_ctrl[0]) {
            const char *names[2] = { "InstanceID", "Channel" }, *vals[2] = { "0", "Master" };
            if (soap(u, r->rc_ctrl, r->rc_type, "GetVolume", names, vals, 2, &resp) == 0) {
                const char *vol = tag_doc(resp, "CurrentVolume");
                if (vol) r->volume = atoi(vol);
                ixmlDocument_free(resp);
            }
        }
    }
    if (state) *state = r->state;
    if (position) *position = r->position;
    if (volume) *volume = r->volume;
    return 0;
}

const char *eta_upnp_why(const eta_upnp *u) { return u->why[0] ? u->why : ""; }
