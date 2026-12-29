/* A small renderer for the library tests: UPnP AV or OpenHome. SPDX-License-Identifier: MIT */
#include <arpa/inet.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <upnp.h>
#include <ixml.h>
#include <upnptools.h>

static int oh;
static volatile sig_atomic_t stop;
static UpnpDevice_Handle device;
static char uri[512], state[32] = "STOPPED", udn[64];
static int volume = 50, seconds, fetched;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static const char *arg(IXML_Document *doc, const char *name)
{
    IXML_NodeList *list = ixmlDocument_getElementsByTagName(doc, name);
    IXML_Node *n = list ? ixmlNodeList_item(list, 0) : NULL;
    IXML_Node *c = n ? ixmlNode_getFirstChild(n) : NULL;
    const char *v = c ? ixmlNode_getNodeValue(c) : "";
    if (list) ixmlNodeList_free(list);
    return v ? v : "";
}

static void notify_state(void)
{
    if (oh) {
        const char *names[] = { "TransportState" };
        const char *vals[] = { state };
        UpnpNotify(device, udn, "urn:av-openhome-org:serviceId:Playlist", names, vals, 1);
    } else {
        char last[512];
        const char *names[] = { "LastChange" };
        const char *vals[] = { last };
        snprintf(last, sizeof last,
            "<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/AVT/\"><InstanceID val=\"0\">"
            "<TransportState val=\"%s\"/></InstanceID></Event>", state);
        UpnpNotify(device, udn, "urn:upnp-org:serviceId:AVTransport", names, vals, 1);
    }
}

static void *fetch(void *arg)
{
    char host[256], path[256], req[1024], buf[4096];
    int port = 80, fd;
    struct addrinfo hints, *res = NULL;
    const char *url = arg;
    const char *p, *slash, *colon;
    if (strncmp(url, "http://", 7)) return NULL;
    p = url + 7;
    slash = strchr(p, '/');
    colon = strchr(p, ':');
    if (colon && (!slash || colon < slash)) {
        snprintf(host, sizeof host, "%.*s", (int)(colon - p), p);
        port = atoi(colon + 1);
    } else snprintf(host, sizeof host, "%.*s", slash ? (int)(slash - p) : (int)strlen(p), p);
    snprintf(path, sizeof path, "%s", slash ? slash : "/");
    memset(&hints, 0, sizeof hints);
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0) return NULL;
    fd = socket(res->ai_family, SOCK_STREAM, 0);
    if (fd >= 0) {
        ((struct sockaddr_in *)res->ai_addr)->sin_port = htons((uint16_t)port);
        if (connect(fd, res->ai_addr, res->ai_addrlen) == 0) {
            int n, total = 0, wrote;
            n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
            if (n < 0 || (size_t)n >= sizeof req) { close(fd); freeaddrinfo(res); return NULL; }
            wrote = (int)write(fd, req, (size_t)n);
            if (wrote != n) { close(fd); freeaddrinfo(res); return NULL; }
            while ((n = (int)read(fd, buf, sizeof buf)) > 0) total += n;
            pthread_mutex_lock(&lock);
            fetched = total;
            pthread_mutex_unlock(&lock);
            printf("FETCHED %d\n", total);
            fflush(stdout);
        }
        close(fd);
    }
    freeaddrinfo(res);
    return NULL;
}

static void start_fetch(void)
{
    pthread_t t;
    char *copy = strdup(uri);
    if (!copy) return;
    pthread_create(&t, NULL, fetch, copy);
    pthread_detach(t);
}

static int answer(UpnpActionRequest *rq, const char *type, const char *name, const char *outn, const char *outv)
{
    IXML_Document *resp = UpnpMakeActionResponse(name, type, outn ? 1 : 0, outn, outv);
    UpnpActionRequest_set_ActionResult(rq, resp);
    UpnpActionRequest_set_ErrCode(rq, UPNP_E_SUCCESS);
    return 0;
}

static int on_action(UpnpActionRequest *rq)
{
    const char *name = UpnpActionRequest_get_ActionName_cstr(rq);
    IXML_Document *req = UpnpActionRequest_get_ActionRequest(rq);
    const char *svc = UpnpActionRequest_get_ServiceID_cstr(rq);
    int is_pl = svc && strstr(svc, "Playlist");
    int is_vol = svc && strstr(svc, "Volume") && oh;
    int is_rc = svc && strstr(svc, "RenderingControl");

    if (is_pl) {
        const char *type = "urn:av-openhome-org:service:Playlist:1";
        if (!strcmp(name, "DeleteAll")) { uri[0] = 0; return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Insert")) {
            snprintf(uri, sizeof uri, "%s", arg(req, "Uri"));
            return answer(rq, type, name, "NewId", "1");
        }
        if (!strcmp(name, "SeekId") || !strcmp(name, "Id")) return answer(rq, type, name, !strcmp(name, "Id") ? "Value" : NULL, !strcmp(name, "Id") ? "1" : NULL);
        if (!strcmp(name, "Play")) { snprintf(state, sizeof state, "Playing"); start_fetch(); notify_state(); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Pause")) { snprintf(state, sizeof state, "Paused"); notify_state(); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Stop")) { snprintf(state, sizeof state, "Stopped"); notify_state(); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "SeekSecondAbsolute")) { seconds = atoi(arg(req, "Value")); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "TransportState")) return answer(rq, type, name, "Value", state);
        if (!strcmp(name, "TracksMax")) return answer(rq, type, name, "Value", "10");
        return answer(rq, type, name, NULL, NULL);
    }
    if (is_vol) {
        const char *type = "urn:av-openhome-org:service:Volume:1";
        char v[8];
        if (!strcmp(name, "SetVolume")) { volume = atoi(arg(req, "Value")); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Volume")) { snprintf(v, sizeof v, "%d", volume); return answer(rq, type, name, "Value", v); }
        if (!strcmp(name, "VolumeLimit")) return answer(rq, type, name, "Value", "100");
        return answer(rq, type, name, NULL, NULL);
    }
    if (is_rc) {
        const char *type = "urn:schemas-upnp-org:service:RenderingControl:1";
        char v[8];
        if (!strcmp(name, "SetVolume")) { volume = atoi(arg(req, "DesiredVolume")); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "GetVolume")) { snprintf(v, sizeof v, "%d", volume); return answer(rq, type, name, "CurrentVolume", v); }
        return answer(rq, type, name, NULL, NULL);
    }
    {
        const char *type = "urn:schemas-upnp-org:service:AVTransport:1";
        char t[32];
        if (!strcmp(name, "SetAVTransportURI")) { snprintf(uri, sizeof uri, "%s", arg(req, "CurrentURI")); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Play")) { snprintf(state, sizeof state, "PLAYING"); start_fetch(); notify_state(); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Pause")) { snprintf(state, sizeof state, "PAUSED_PLAYBACK"); notify_state(); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Stop")) { snprintf(state, sizeof state, "STOPPED"); notify_state(); return answer(rq, type, name, NULL, NULL); }
        if (!strcmp(name, "Seek")) {
            const char *rel = arg(req, "Target");
            int h = 0, m = 0, s = 0;
            sscanf(rel, "%d:%d:%d", &h, &m, &s);
            seconds = h * 3600 + m * 60 + s;
            return answer(rq, type, name, NULL, NULL);
        }
        if (!strcmp(name, "GetTransportInfo")) {
            IXML_Document *resp = NULL;
            UpnpAddToActionResponse(&resp, name, type, "CurrentTransportState", state);
            UpnpAddToActionResponse(&resp, name, type, "CurrentTransportStatus", "OK");
            UpnpAddToActionResponse(&resp, name, type, "CurrentSpeed", "1");
            UpnpActionRequest_set_ActionResult(rq, resp);
            UpnpActionRequest_set_ErrCode(rq, UPNP_E_SUCCESS);
            return 0;
        }
        if (!strcmp(name, "GetPositionInfo")) {
            IXML_Document *resp = NULL;
            snprintf(t, sizeof t, "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60, seconds % 60);
            UpnpAddToActionResponse(&resp, name, type, "Track", "1");
            UpnpAddToActionResponse(&resp, name, type, "TrackDuration", "0:00:02");
            UpnpAddToActionResponse(&resp, name, type, "TrackMetaData", "");
            UpnpAddToActionResponse(&resp, name, type, "TrackURI", uri);
            UpnpAddToActionResponse(&resp, name, type, "RelTime", t);
            UpnpAddToActionResponse(&resp, name, type, "AbsTime", t);
            UpnpAddToActionResponse(&resp, name, type, "RelCount", "0");
            UpnpAddToActionResponse(&resp, name, type, "AbsCount", "0");
            UpnpActionRequest_set_ActionResult(rq, resp);
            UpnpActionRequest_set_ErrCode(rq, UPNP_E_SUCCESS);
            return 0;
        }
        return answer(rq, type, name, NULL, NULL);
    }
}

static int callback(Upnp_EventType type, void *event, void *cookie)
{
    (void)cookie;
    if (type == UPNP_CONTROL_ACTION_REQUEST) return on_action(event);
    if (type == UPNP_EVENT_SUBSCRIPTION_REQUEST) {
        UpnpSubscriptionRequest *rq = event;
        const char *sid = UpnpSubscriptionRequest_get_ServiceId_cstr(rq);
        const char *dev = UpnpSubscriptionRequest_get_UDN_cstr(rq);
        if (oh && strstr(sid, "Playlist")) {
            const char *n[] = { "TransportState" }, *v[] = { state };
            UpnpAcceptSubscription(device, dev, sid, n, v, 1, UpnpSubscriptionRequest_get_SID_cstr(rq));
        } else if (oh) {
            char vol[8];
            const char *n[] = { "Volume" }, *v[] = { vol };
            snprintf(vol, sizeof vol, "%d", volume);
            UpnpAcceptSubscription(device, dev, sid, n, v, 1, UpnpSubscriptionRequest_get_SID_cstr(rq));
        } else if (strstr(sid, "AVTransport")) {
            char last[512];
            const char *n[] = { "LastChange" }, *v[] = { last };
            snprintf(last, sizeof last, "<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/AVT/\"><InstanceID val=\"0\"><TransportState val=\"%s\"/></InstanceID></Event>", state);
            UpnpAcceptSubscription(device, dev, sid, n, v, 1, UpnpSubscriptionRequest_get_SID_cstr(rq));
        } else {
            const char *n[] = { "LastChange" }, *v[] = { "<Event/>" };
            UpnpAcceptSubscription(device, dev, sid, n, v, 1, UpnpSubscriptionRequest_get_SID_cstr(rq));
        }
    }
    return 0;
}

static const char *desc_av =
    "<?xml version=\"1.0\"?>"
    "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">"
    "<specVersion><major>1</major><minor>0</minor></specVersion>"
    "<device><deviceType>urn:schemas-upnp-org:device:MediaRenderer:1</deviceType>"
    "<friendlyName>eta-fixture-av</friendlyName><manufacturer>ETA</manufacturer>"
    "<modelName>fixture</modelName><UDN>uuid:eta-upnp-fixture-av</UDN>"
    "<serviceList>"
    "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>"
    "<serviceId>urn:upnp-org:serviceId:AVTransport</serviceId>"
    "<SCPDURL>/avt.xml</SCPDURL><controlURL>/avt</controlURL><eventSubURL>/avt-evt</eventSubURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType>"
    "<serviceId>urn:upnp-org:serviceId:RenderingControl</serviceId>"
    "<SCPDURL>/rcs.xml</SCPDURL><controlURL>/rcs</controlURL><eventSubURL>/rcs-evt</eventSubURL></service>"
    "</serviceList></device></root>";

static const char *desc_oh =
    "<?xml version=\"1.0\"?>"
    "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">"
    "<specVersion><major>1</major><minor>0</minor></specVersion>"
    "<device><deviceType>urn:av-openhome-org:device:Source:1</deviceType>"
    "<friendlyName>eta-fixture-oh</friendlyName><manufacturer>ETA</manufacturer>"
    "<modelName>fixture</modelName><UDN>uuid:eta-upnp-fixture-oh</UDN>"
    "<serviceList>"
    "<service><serviceType>urn:av-openhome-org:service:Playlist:1</serviceType>"
    "<serviceId>urn:av-openhome-org:serviceId:Playlist</serviceId>"
    "<SCPDURL>/pl.xml</SCPDURL><controlURL>/pl</controlURL><eventSubURL>/pl-evt</eventSubURL></service>"
    "<service><serviceType>urn:av-openhome-org:service:Volume:1</serviceType>"
    "<serviceId>urn:av-openhome-org:serviceId:Volume</serviceId>"
    "<SCPDURL>/vol.xml</SCPDURL><controlURL>/vol</controlURL><eventSubURL>/vol-evt</eventSubURL></service>"
    "</serviceList></device></root>";

static void on_stop(int sig) { (void)sig; stop = 1; }

int main(int argc, char **argv)
{
    const char *desc, *ip;
    if (argc < 2) { fprintf(stderr, "usage: fixture av|oh\n"); return 2; }
    oh = !strcmp(argv[1], "oh");
    snprintf(udn, sizeof udn, "uuid:eta-upnp-fixture-%s", oh ? "oh" : "av");
    if (oh) snprintf(state, sizeof state, "Stopped");
    desc = oh ? desc_oh : desc_av;
    signal(SIGINT, on_stop);
    signal(SIGTERM, on_stop);
    if (UpnpInit2(NULL, 0) != UPNP_E_SUCCESS) return 1;
    UpnpEnableWebserver(1);
    if (UpnpRegisterRootDevice2(UPNPREG_BUF_DESC, desc, strlen(desc), 1, callback, NULL, &device) != UPNP_E_SUCCESS) return 1;
    UpnpSendAdvertisement(device, 100);
    ip = UpnpGetServerIpAddress();
    printf("ready %s\n", argv[1]);
    printf("LOCATION http://%s:%u/description.xml\n", ip ? ip : "127.0.0.1", (unsigned)UpnpGetServerPort());
    fflush(stdout);
    while (!stop) sleep(1);
    UpnpUnRegisterRootDevice(device);
    UpnpFinish();
    return 0;
}
