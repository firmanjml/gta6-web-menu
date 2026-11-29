/* http.c: a small HTTP/1.1 server for the page and its API. One short-lived thread per connection
 * (browsers open idle connections ahead of time; a single-threaded loop would stall behind them).
 *
 *   GET  /                      the page (and /app.js, /style.css, /manifest.webmanifest, icons, /sw.js)
 *   GET  /api/state?since=N     everything the page shows; log lines after sequence N
 *   GET  /api/vehicles          the spawner's model list
 *   POST /api/connect?host=IP   connect to ps5debug on IP:744 (default: the address given at start)
 *   POST /api/disconnect
 *   POST /api/apply?id=CARD&opt=K&value=V      press a card button / apply a number
 *   POST /api/off?id=CARD                      switch a checkbox card off
 *   POST /api/spawn?id=CARD&hash=HEX[&opts=N]  spawn a vehicle, or a ped model (opts: see ps_run in mods.c)
 *   POST /api/shutdown                         stop this program (used when the payload is sent again)
 *
 * Every POST must carry the header "X-Live-Remote: 1". A browser cannot add a custom header to a
 * cross-site request without a CORS preflight, which this server never approves, so another web page
 * open on the phone cannot press buttons here.
 */
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <unistd.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "app.h"
#include "http.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define MAX_CONN 24
#define REQ_MAX  8192

static pthread_mutex_t conn_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_conns, g_listen = -1;
static volatile int g_stop;
static char g_default_host[64];

static void send_all(int s, const void *buf, size_t n) {
    const char *p = buf;
    while (n) { ssize_t r = send(s, p, n, MSG_NOSIGNAL); if (r <= 0) return; p += r; n -= (size_t)r; }
}

static void respond(int s, int code, const char *type, const void *body, size_t len, int cache) {
    const char *msg = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" :
                      code == 405 ? "Method Not Allowed" : code == 409 ? "Conflict" : code == 503 ? "Service Unavailable" : "Error";
    char h[512];
    int n = snprintf(h, sizeof h,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
        "Cache-Control: %s\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n\r\n",
        code, msg, type, len, cache ? "no-cache" : "no-store");
    send_all(s, h, (size_t)n);
    if (len) send_all(s, body, len);
}
static void respond_json(int s, int code, const char *json) { respond(s, code, "application/json; charset=utf-8", json, strlen(json), 0); }

/* value of key in "a=1&b=2" (percent-decoded) into out; 0 if missing */
static int qparam(const char *q, const char *key, char *out, size_t outlen) {
    size_t kl = strlen(key);
    out[0] = 0;
    while (q && *q) {
        const char *e = strchr(q, '&'); size_t len = e ? (size_t)(e - q) : strlen(q);
        if (len > kl && !strncmp(q, key, kl) && q[kl] == '=') {
            size_t o = 0;
            for (size_t i = kl + 1; i < len && o + 1 < outlen; i++) {
                char c = q[i];
                if (c == '%' && i + 2 < len + 0 && isxdigit((unsigned char)q[i + 1]) && isxdigit((unsigned char)q[i + 2])) {
                    char hx[3] = { q[i + 1], q[i + 2], 0 }; c = (char)strtol(hx, NULL, 16); i += 2;
                } else if (c == '+') c = ' ';
                out[o++] = c;
            }
            out[o] = 0;
            return 1;
        }
        q = e ? e + 1 : NULL;
    }
    return 0;
}

static int has_header(const char *req, const char *name) {   /* header present with any non-empty value */
    size_t nl = strlen(name);
    for (const char *p = strstr(req, "\r\n"); p && p[2]; p = strstr(p + 2, "\r\n")) {
        const char *line = p + 2;
        if (!strncasecmp(line, name, nl) && line[nl] == ':') return 1;
    }
    return 0;
}

static void job_reply(int s, int rc) {
    if (rc == 0) respond_json(s, 200, "{\"ok\":true}");
    else if (rc == -1) respond_json(s, 409, "{\"ok\":false,\"error\":\"busy\"}");
    else if (rc == -3) respond_json(s, 409, "{\"ok\":false,\"error\":\"not_connected\"}");
    else respond_json(s, 400, "{\"ok\":false,\"error\":\"bad_request\"}");
}

static void handle(int s) {
    char req[REQ_MAX + 1]; size_t n = 0;
    for (;;) {
        ssize_t r = recv(s, req + n, REQ_MAX - n, 0);
        if (r <= 0) return;
        n += (size_t)r; req[n] = 0;
        if (strstr(req, "\r\n\r\n")) break;
        if (n >= REQ_MAX) { respond_json(s, 400, "{\"ok\":false,\"error\":\"request too large\"}"); return; }
    }
    char method[8] = "", target[1024] = "";
    if (sscanf(req, "%7s %1023s", method, target) != 2) { respond_json(s, 400, "{\"ok\":false}"); return; }
    char *q = strchr(target, '?'); if (q) *q++ = 0;
    int get = !strcmp(method, "GET") || !strcmp(method, "HEAD"), post = !strcmp(method, "POST");

    if (strncmp(target, "/api/", 5) != 0) {
        const Asset *a = get ? app_asset(target) : NULL;
        if (!a) { respond(s, get ? 404 : 405, "text/plain", "not found\n", 10, 0); return; }
        respond(s, 200, a->type, a->data, !strcmp(method, "HEAD") ? 0 : a->len, 1);
        return;
    }
    const char *api = target + 5;
    if (get && !strcmp(api, "state")) {
        char v[16]; unsigned since = qparam(q, "since", v, sizeof v) ? (unsigned)strtoul(v, NULL, 10) : 0;
        char *j = app_state_json(since); respond_json(s, 200, j); free(j); return;
    }
    if (get && !strcmp(api, "vehicles")) { char *j = app_vehicles_json(); respond_json(s, 200, j); free(j); return; }
    if (!post) { respond_json(s, 405, "{\"ok\":false,\"error\":\"method\"}"); return; }
    if (!has_header(req, "X-Live-Remote")) { respond_json(s, 403, "{\"ok\":false,\"error\":\"missing X-Live-Remote header\"}"); return; }

    char id[64], v1[64], v2[64];
    if (!strcmp(api, "connect")) {
        job_reply(s, app_connect(qparam(q, "host", v1, sizeof v1) && v1[0] ? v1 : g_default_host));
    } else if (!strcmp(api, "disconnect")) {
        job_reply(s, app_disconnect());
    } else if (!strcmp(api, "apply")) {
        qparam(q, "id", id, sizeof id);
        int opt = qparam(q, "opt", v1, sizeof v1) ? atoi(v1) : 0;
        double val = qparam(q, "value", v2, sizeof v2) ? strtod(v2, NULL) : 0;
        job_reply(s, app_apply(id, opt, val, 0));
    } else if (!strcmp(api, "off")) {
        qparam(q, "id", id, sizeof id);
        job_reply(s, app_apply(id, 0, 0, 1));
    } else if (!strcmp(api, "spawn")) {
        qparam(q, "id", id, sizeof id); qparam(q, "hash", v1, sizeof v1);
        job_reply(s, app_spawn(id, v1, qparam(q, "opts", v2, sizeof v2) ? atoi(v2) : 0));
    } else if (!strcmp(api, "shutdown")) {
        respond_json(s, 200, "{\"ok\":true}");
        g_stop = 1;
        if (g_listen >= 0) shutdown(g_listen, SHUT_RDWR);   /* wakes accept() */
    } else respond_json(s, 404, "{\"ok\":false,\"error\":\"unknown\"}");
}

static void *conn_thread(void *arg) {
    int s = (int)(long)arg;
    struct timeval tv = { 5, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1; setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    handle(s);
    shutdown(s, SHUT_WR);
    close(s);
    pthread_mutex_lock(&conn_lock); g_conns--; pthread_mutex_unlock(&conn_lock);
    return NULL;
}

/* asks an older copy of this program on the same port to stop (the payload was sent twice) */
static void ask_old_instance_to_stop(int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct timeval tv = { 2, 0 }; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (s >= 0 && connect(s, (struct sockaddr *)&a, sizeof a) == 0) {
        const char *r = "POST /api/shutdown HTTP/1.1\r\nHost: localhost\r\nX-Live-Remote: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(s, r, strlen(r));
        char b[256]; while (recv(s, b, sizeof b, 0) > 0) {}
    }
    if (s >= 0) close(s);
}

int http_serve(int port, const char *default_host) {
    snprintf(g_default_host, sizeof g_default_host, "%s", default_host);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    int ls = -1;
    for (int attempt = 0; attempt < 8; attempt++) {
        ls = socket(AF_INET, SOCK_STREAM, 0);
        if (ls < 0) return -1;
        int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(ls, (struct sockaddr *)&a, sizeof a) == 0 && listen(ls, 16) == 0) break;
        close(ls); ls = -1;
        if (attempt == 0) { fprintf(stderr, "port %d is in use: asking the old instance to stop\n", port); ask_old_instance_to_stop(port); }
        usleep(500 * 1000);
    }
    if (ls < 0) { fprintf(stderr, "cannot listen on port %d\n", port); return -1; }
    g_listen = ls;
    fprintf(stderr, "listening on port %d\n", port);

    while (!g_stop) {
        int s = accept(ls, NULL, NULL);
        if (s < 0) { if (g_stop) break; usleep(20 * 1000); continue; }
        pthread_mutex_lock(&conn_lock);
        int over = g_conns >= MAX_CONN; if (!over) g_conns++;
        pthread_mutex_unlock(&conn_lock);
        if (over) { respond_json(s, 503, "{\"ok\":false,\"error\":\"too many connections\"}"); close(s); continue; }
        pthread_t t; pthread_attr_t at; pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 256 * 1024);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &at, conn_thread, (void *)(long)s) != 0) {
            close(s);
            pthread_mutex_lock(&conn_lock); g_conns--; pthread_mutex_unlock(&conn_lock);
        }
        pthread_attr_destroy(&at);
    }
    close(ls); g_listen = -1;
    app_wait_idle(20000);   /* never exit in the middle of a device operation */
    return 0;
}
