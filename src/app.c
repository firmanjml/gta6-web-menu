/* app.c: session state, the one-job-at-a-time worker, the log, and the JSON the web page reads.
 *
 * Threading: every device operation runs on one worker thread (one job at a time, like the Live Mods
 * window). HTTP threads never touch the engine's mod table: they read a JSON snapshot of the cards that
 * the worker rebuilds at the end of each job, plus a few live fields (busy flag, spawn progress, log),
 * all under one mutex. So the page keeps answering while a job, such as a 6 s model load, is running.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "plat.h"
#include "mods.h"
#include "ps5rpc.h"
#include "app.h"

/* ---------- embedded files ---------- */
#define ASSET(n) extern const unsigned char asset_##n[], asset_##n##_end[];
ASSET(defs_main) ASSET(defs_spawner) ASSET(defs_extras) ASSET(defs_player_actions) ASSET(defs_peds) ASSET(defs_weapons) ASSET(index_html) ASSET(app_js) ASSET(style_css) ASSET(manifest)
ASSET(sw_js) ASSET(icon_svg) ASSET(icon_192) ASSET(icon_512)

const Asset *app_asset(const char *path) {
    static Asset t[9]; static int init;
    if (!init) {
#define A(i, p, ty, n) t[i] = (Asset){ p, ty, asset_##n, (unsigned long)(asset_##n##_end - asset_##n) }
        A(0, "/", "text/html; charset=utf-8", index_html);
        A(1, "/app.js", "text/javascript; charset=utf-8", app_js);
        A(2, "/style.css", "text/css; charset=utf-8", style_css);
        A(3, "/manifest.webmanifest", "application/manifest+json", manifest);
        A(4, "/sw.js", "text/javascript; charset=utf-8", sw_js);
        A(5, "/icon.svg", "image/svg+xml", icon_svg);
        A(6, "/icon-192.png", "image/png", icon_192);
        A(7, "/icon-512.png", "image/png", icon_512);
        A(8, "/index.html", "text/html; charset=utf-8", index_html);
        init = 1;
    }
    for (int i = 0; i < 9; i++) if (!strcmp(t[i].path, path)) return &t[i];
    return NULL;
}

/* ---------- string builder ---------- */
typedef struct { char *p; size_t n, cap; } SB;
static void sb_need(SB *b, size_t more) {
    if (b->n + more + 1 <= b->cap) return;
    size_t c = b->cap ? b->cap : 1024; while (c < b->n + more + 1) c *= 2;
    b->p = realloc(b->p, c); b->cap = c;
}
static void sb_put(SB *b, const char *s, size_t len) { sb_need(b, len); memcpy(b->p + b->n, s, len); b->n += len; b->p[b->n] = 0; }
static void sb_puts(SB *b, const char *s) { sb_put(b, s, strlen(s)); }
static void sb_printf(SB *b, const char *fmt, ...) {
    char t[256]; va_list ap; va_start(ap, fmt); int n = vsnprintf(t, sizeof t, fmt, ap); va_end(ap);
    if (n > 0) sb_put(b, t, (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}
static void sb_jstr(SB *b, const char *s) {   /* JSON string with escaping; bytes >= 0x80 pass through (UTF-8) */
    sb_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '"' || *p == '\\') { char e[2] = { '\\', (char)*p }; sb_put(b, e, 2); }
        else if (*p < 0x20) sb_printf(b, "\\u%04x", *p);
        else sb_put(b, (const char *)p, 1);
    }
    sb_puts(b, "\"");
}
static void sb_key(SB *b, const char *k) { sb_jstr(b, k); sb_puts(b, ":"); }
static void sb_kstr(SB *b, const char *k, const char *v) { sb_key(b, k); sb_jstr(b, v); sb_puts(b, ","); }
static void sb_kint(SB *b, const char *k, long v) { sb_key(b, k); sb_printf(b, "%ld,", v); }
static void sb_close(SB *b, char c) { if (b->n && b->p[b->n - 1] == ',') b->n--; char e[2] = { c, 0 }; sb_put(b, e, 1); }

/* ---------- state ---------- */
static pthread_mutex_t L = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  idle_cv = PTHREAD_COND_INITIALIZER;
static int      g_busy;
static uint32_t g_pid;
static char     g_host[64], g_ver[128], g_brand[200], g_platform[16];
static int      g_fw, g_verified;
static int      g_dbg_port = 744;        /* ps5debug's port; GTA6_DEBUG_PORT overrides it on Linux (tests) */
static char    *g_cards;                 /* JSON array, rebuilt by the worker */
static struct { char id[64]; int phase, result, sel, timeout; unsigned ms; char model[64], display[96]; } g_spawn;

#define LOG_N 200
static struct { unsigned seq; char text[220]; } g_log[LOG_N];
static unsigned g_seq;

static void logf_(const char *fmt, ...) {
    char b[1600]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    fprintf(stderr, "%s\n", b);          /* full log on stderr (the payload loader / terminal) */
    if (strstr(b, "0x") || strstr(b, ".json") || !strncmp(b, "Loaded ", 7)) return;   /* page log stays short: no raw addresses or loader lines */
    pthread_mutex_lock(&L);
    unsigned s = ++g_seq;
    g_log[s % LOG_N].seq = s;
    snprintf(g_log[s % LOG_N].text, sizeof g_log[0].text, "%s", b);
    pthread_mutex_unlock(&L);
}

static void on_progress(Mod *m) {
    pthread_mutex_lock(&L);
    snprintf(g_spawn.id, sizeof g_spawn.id, "%s", m->id);
    g_spawn.phase = m->vs_phase; g_spawn.result = m->vs_result; g_spawn.ms = m->vs_ms; g_spawn.sel = m->vs_sel; g_spawn.timeout = m->vs_timeout;
    if (m->vs_sel >= 0 && m->vs_sel < m->nveh) {
        snprintf(g_spawn.model, sizeof g_spawn.model, "%s", m->veh[m->vs_sel].model);
        snprintf(g_spawn.display, sizeof g_spawn.display, "%s", m->veh[m->vs_sel].display ? m->veh[m->vs_sel].display : m->veh[m->vs_sel].model);
    }
    pthread_mutex_unlock(&L);
}

/* ---------- cards snapshot (worker thread, or init before any thread exists) ---------- */
static const char *status_name(int s) {
    switch (s) { case ST_OFF: return "off"; case ST_ON: return "on"; case ST_PARTIAL: return "partial"; case ST_ERR: return "err"; case ST_NA: return "na"; }
    return "nc";
}
static const char *type_name(int t) {
    switch (t) { case MT_CHECK: return "check"; case MT_LIST: return "list"; case MT_VALUE: return "value"; case MT_INVITEM: return "invitem"; case MT_NCALL: return "ncall"; case MT_VSPAWN: return "vspawn"; case MT_PSPAWN: return "pspawn"; }
    return "?";
}
static int jtrue(JNode *n, const char *k) { JNode *v = json_get(n, k); return v && v->t == J_BOOL && v->b; }
static int opt_by_name(Mod *m, const char *name) {
    for (int k = 0; name && k < m->nopt; k++) if (!strcmp(m->opt[k].name, name)) return k;
    return -1;
}

static char *build_cards(void) {
    SB b = {0};
    sb_puts(&b, "[");
    for (int i = 0; i < g_nmods; i++) {
        Mod *m = &g_mods[i];
        if (jtrue(m->node, "hidden")) continue;       /* used by other cards only */
        sb_puts(&b, "{");
        sb_kstr(&b, "id", m->id); sb_kstr(&b, "type", type_name(m->type)); sb_kstr(&b, "cat", m->cat);
        sb_kstr(&b, "name", m->name); sb_kstr(&b, "name_ar", json_str(m->node, "name_ar", ""));
        sb_kint(&b, "searchable", jtrue(m->node,"searchable"));
        sb_kstr(&b, "hint_en", json_str(m->node, "hint_en", "")); sb_kstr(&b, "hint_ar", json_str(m->node, "hint_ar", ""));
        sb_kstr(&b, "status", status_name(g_pid ? m->status : ST_NC));
        /* text = a value read from the game (clock, cash); onoff = the state is a real on/off read */
        char t[64] = "";
        if (g_pid && m->type == MT_NCALL && m->rtext[0] && m->status == ST_ON) snprintf(t, sizeof t, "%s", m->rtext);
        if (g_pid && m->type == MT_INVITEM && m->status == ST_ON) { char tmp[48]; snprintf(t, sizeof t, "%s", mod_status_text(m, tmp, sizeof tmp)); }
        if (g_pid && m->type == MT_VALUE && m->status == ST_ON) snprintf(t, sizeof t, "%.4g", m->curval);
        sb_kstr(&b, "text", t);
        int onoff = m->type == MT_CHECK || (m->type == MT_NCALL && m->rkind && !m->rtext[0]);
        sb_kint(&b, "onoff", onoff);
        int cur = (m->type == MT_LIST || m->type == MT_NCALL) && m->curopt >= 0 && m->curopt < m->nopt ? m->curopt : -1;
        sb_kint(&b, "cur", g_pid ? cur : -1);
        int sel = -1;                                  /* the button that shows as selected (state really read from the game) */
        if (g_pid && m->type == MT_LIST && m->status == ST_ON) sel = m->curopt;
        if (g_pid && m->type == MT_NCALL && m->rkind && !m->rtext[0] && (m->status == ST_ON || m->status == ST_OFF)) sel = m->curopt;
        sb_kint(&b, "sel", sel);

        JNode *in = json_get(m->node, "input");
        int inopt = -1;
        if (m->type == MT_INVITEM) {
            sb_puts(&b, "\"input\":{\"kind\":\"number\","); sb_printf(&b, "\"min\":%.0f,\"max\":%.0f,\"def\":%.0f},", m->vmin, m->vmax, m->vdef);
        } else if (m->type == MT_NCALL && in) {
            inopt = opt_by_name(m, json_str(in, "option", ""));
            sb_puts(&b, "\"input\":{"); sb_kstr(&b, "kind", json_str(in, "kind", "number"));
            sb_printf(&b, "\"min\":%.0f,\"max\":%.0f,\"def\":%.0f},", json_num(in, "min", 0), json_num(in, "max", 0), json_num(in, "default", 0));
            sb_kint(&b, "inopt", inopt);
        }
        if (m->type == MT_LIST || m->type == MT_NCALL) {
            JNode *op = json_get(m->node, "options");
            sb_puts(&b, "\"opts\":[");
            for (int k = 0; k < m->nopt; k++) {
                JNode *o = op && k < op->nk ? op->kids[k] : NULL;
                sb_puts(&b, "{"); sb_kint(&b, "k", k); sb_kstr(&b, "name", m->opt[k].name);
                sb_kstr(&b, "name_ar", json_str(o, "name_ar", "")); sb_kstr(&b, "name_en", json_str(o, "name_en", ""));
                sb_kstr(&b,"item",json_str(o,"item","")); sb_kstr(&b,"group",json_str(o,"group",""));
                sb_kint(&b, "hidden", k == inopt || jtrue(o, "hidden"));
                sb_close(&b, '}'); sb_puts(&b, ",");
            }
            sb_close(&b, ']'); sb_puts(&b, ",");
        }
        if (m->type == MT_VSPAWN || m->type == MT_PSPAWN) { sb_kint(&b, "nveh", m->nveh); sb_kint(&b, "timeout", m->vs_timeout); }
        sb_close(&b, '}'); sb_puts(&b, ",");
    }
    sb_close(&b, ']');
    return b.p;
}

static void publish(void) {   /* worker: swap in a fresh snapshot */
    char *c = build_cards();
    pthread_mutex_lock(&L);
    free(g_cards); g_cards = c;
    g_verified = g_npacks ? g_packs[0].verified : 0;
    pthread_mutex_unlock(&L);
}

/* ---------- worker ---------- */
typedef struct { int kind; int mod, opt; double value; char host[64]; } Job;   /* kind 0 connect, 1 disconnect, 2 run, 3 off */
static void lost_connection(void) {
    rpc_close();
    pthread_mutex_lock(&L); g_pid = 0; pthread_mutex_unlock(&L);
    for (int i = 0; i < g_nmods; i++) g_mods[i].status = ST_NC;
}
static void refresh_all(void) { for (int i = 0; i < g_nmods; i++) mod_refresh(&g_mods[i], g_pid); }

static void do_connect(const char *host) {
    char err[128], ver[128] = "", brand[200] = ""; int fw = 0;
    if (rpc_connected()) lost_connection();
    logf_("Connecting to %s …", host);
    if (rpc_connect(host, g_dbg_port, 3000, err, sizeof err) != 0) { logf_("✗ Could not connect: %s", err); return; }
    rpc_version(ver, sizeof ver);
    /* ps5debug-NG reports protocol "1.3" and has two extra commands (brand string, firmware). They are only a
     * nicety: if the server does not answer them, reconnect and go on without. */
    if (!strcmp(ver, "1.3")) {
        if (rpc_branding(brand, sizeof brand) != 0 || (strstr(brand, "ps5debug-NG") && rpc_fw_version(&fw) != 0)) {
            brand[0] = 0; fw = 0;
            if (rpc_connect(host, g_dbg_port, 3000, err, sizeof err) != 0) { logf_("✗ Could not connect: %s", err); return; }
        }
    }
    if (!rpc_connected()) { logf_("✗ Connection lost"); return; }
    uint32_t pid = rpc_find_pid(g_npacks ? g_packs[0].process : "eboot.bin");
    pthread_mutex_lock(&L);
    snprintf(g_host, sizeof g_host, "%s", host); snprintf(g_ver, sizeof g_ver, "%s", ver); snprintf(g_brand, sizeof g_brand, "%s", brand); g_fw = fw;
    g_pid = pid;
    pthread_mutex_unlock(&L);
    if (!pid) { logf_("✗ ps5debug is running but the game is not"); rpc_close(); return; }
    if (brand[0]) logf_("✓ Connected (%s, firmware %d.%02d)", brand, fw / 100, fw % 100);
    else logf_("✓ Connected (ps5debug %s)", ver);
    pack_verify_all(g_pid);
    if (g_npacks && g_packs[0].verified < 0) logf_("✗ Unsupported game version (needs %s)", g_packs[0].version);
    refresh_all();
}

static void *worker(void *arg) {
    Job j = *(Job *)arg; free(arg);
    if (j.kind == 0) do_connect(j.host);
    else if (j.kind == 1) { lost_connection(); logf_("Disconnected"); }
    else if (g_pid && j.mod >= 0 && j.mod < g_nmods) {
        Mod *m = &g_mods[j.mod];
        int r = j.kind == 3 ? mod_remove(m, g_pid) : mod_apply(m, g_pid, j.opt, j.value);
        if (!rpc_connected()) { lost_connection(); logf_("✗ Connection lost"); }
        else logf_("%s", r == 0 ? "  Done." : "  ✗ Failed.");
        if (g_pid) refresh_all();
    }
    publish();
    pthread_mutex_lock(&L);
    g_busy = 0;
    pthread_cond_broadcast(&idle_cv);
    pthread_mutex_unlock(&L);
    return NULL;
}

/* Starts a job unless one is running. This compare-and-set is what stops a double tap, or two phones,
 * from running the same spawn twice: the second request gets -1 and nothing is queued. */
static int start_job(Job *j) {
    pthread_mutex_lock(&L);
    if (g_busy) { pthread_mutex_unlock(&L); free(j); return -1; }
    g_busy = 1;
    pthread_mutex_unlock(&L);
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 512 * 1024);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&t, &at, worker, j);
    pthread_attr_destroy(&at);
    if (rc != 0) {
        free(j);
        pthread_mutex_lock(&L); g_busy = 0; pthread_mutex_unlock(&L);
        return -1;
    }
    return 0;
}

static int find_mod_index(const char *id) {
    for (int i = 0; id && i < g_nmods; i++) if (!strcmp(g_mods[i].id, id)) return i;
    return -1;
}
static int is_connected(void) { pthread_mutex_lock(&L); int c = g_pid != 0; pthread_mutex_unlock(&L); return c; }

int app_connect(const char *host) {
    struct in_addr a;
    if (!host || !*host || strlen(host) >= 64 || inet_pton(AF_INET, host, &a) != 1) return -2;
    Job *j = calloc(1, sizeof *j); j->kind = 0; snprintf(j->host, sizeof j->host, "%s", host);
    return start_job(j);
}
int app_disconnect(void) { Job *j = calloc(1, sizeof *j); j->kind = 1; return start_job(j); }

int app_apply(const char *id, int opt, double value, int off) {
    int i = find_mod_index(id);
    if (i < 0) return -2;
    Mod *m = &g_mods[i];             /* only fields fixed at load time are read here */
    if (m->type == MT_VSPAWN || m->type == MT_PSPAWN) return -2;
    if (off && m->type != MT_CHECK) return -2;
    if ((m->type == MT_LIST || m->type == MT_NCALL) && (opt < 0 || opt >= m->nopt)) return -2;
    if (!is_connected()) return -3;
    Job *j = calloc(1, sizeof *j); j->kind = off ? 3 : 2; j->mod = i; j->opt = opt; j->value = value;
    return start_job(j);
}

int app_spawn(const char *id, const char *hash_hex, int opts) {
    int i = find_mod_index(id);
    if (i < 0 || (g_mods[i].type != MT_VSPAWN && g_mods[i].type != MT_PSPAWN) || !hash_hex || opts < 0 || opts > 31) return -2;
    Mod *m = &g_mods[i]; uint64_t h = parse_hex_u64(hash_hex); int v = -1;
    if (m->type == MT_PSPAWN && opts != 1) return -2; /* spawn-and-become only; old flag guesses are not supported */
    for (int k = 0; k < m->nveh; k++) if (m->veh[k].hash == h) v = k;   /* only models from the list can be asked for */
    if (v < 0) return -2;
    if (!is_connected()) return -3;
    Job *j = calloc(1, sizeof *j); j->kind = 2; j->mod = i; j->opt = v; j->value = opts;
    return start_job(j);
}

void app_wait_idle(int ms) {
    struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000; ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&L);
    while (g_busy) if (pthread_cond_timedwait(&idle_cv, &L, &ts) != 0) break;
    pthread_mutex_unlock(&L);
}

/* ---------- JSON for the page ---------- */
static const char *phase_name(int p) {
    switch (p) { case VS_PREPARING: return "preparing"; case VS_LOADING: return "loading"; case VS_SPAWNING: return "spawning"; case VS_RELEASING: return "releasing"; }
    return "idle";
}
static const char *result_name(int r) {
    switch (r) {
    case VS_OK: return "ok"; case VS_OK_UNCONFIRMED: return "unconfirmed"; case VS_TIMEOUT: return "timeout";
    case VS_UNKNOWN_MODEL: return "unknown_model"; case VS_NOT_IN_GAME: return "not_in_game"; case VS_BUILD_MISMATCH: return "build_mismatch";
    case VS_NOT_PICKED_UP: return "not_picked_up"; case VS_ERROR: return "error"; case VS_BUSY: return "busy"; case VS_OK_FLOATING: return "floating";
    }
    return "none";
}

char *app_state_json(unsigned since) {
    SB b = {0};
    pthread_mutex_lock(&L);
    sb_puts(&b, "{\"app\":{"); sb_kstr(&b, "name", APP_NAME); sb_kstr(&b, "version", APP_VERSION); sb_kstr(&b, "platform", g_platform); sb_close(&b, '}'); sb_puts(&b, ",");
    sb_kint(&b, "busy", g_busy); sb_kint(&b, "connected", g_pid != 0); sb_kstr(&b, "host", g_host);
    sb_puts(&b, "\"dbg\":{"); sb_kstr(&b, "version", g_ver); sb_kstr(&b, "brand", g_brand); sb_kint(&b, "fw", g_fw); sb_close(&b, '}'); sb_puts(&b, ",");
    sb_puts(&b, "\"game\":{"); sb_kstr(&b, "id", g_npacks ? g_packs[0].id : ""); sb_kstr(&b, "version", g_npacks ? g_packs[0].version : "");
    sb_kint(&b, "verified", g_pid ? g_verified : 0); sb_close(&b, '}'); sb_puts(&b, ",");
    sb_puts(&b, "\"spawn\":{"); sb_kstr(&b, "id", g_spawn.id); sb_kstr(&b, "phase", phase_name(g_spawn.phase)); sb_kstr(&b, "result", result_name(g_spawn.result));
    sb_kint(&b, "ms", (long)g_spawn.ms); sb_kint(&b, "timeout", g_spawn.timeout); sb_kstr(&b, "model", g_spawn.model); sb_kstr(&b, "display", g_spawn.display);
    sb_close(&b, '}'); sb_puts(&b, ",");
    sb_puts(&b, "\"cards\":"); sb_puts(&b, g_cards ? g_cards : "[]"); sb_puts(&b, ",");
    sb_puts(&b, "\"log\":[");
    unsigned first = g_seq > LOG_N - 1 ? g_seq - (LOG_N - 1) : 1;
    if (since + 1 > first) first = since + 1;
    for (unsigned s = first; s <= g_seq && g_seq; s++) {
        if (g_log[s % LOG_N].seq != s) continue;
        sb_puts(&b, "{"); sb_kint(&b, "n", (long)s); sb_key(&b, "t"); sb_jstr(&b, g_log[s % LOG_N].text); sb_puts(&b, "},");
    }
    sb_close(&b, ']'); sb_puts(&b, ",");
    sb_kint(&b, "seq", (long)g_seq);
    sb_close(&b, '}');
    pthread_mutex_unlock(&L);
    return b.p;
}

char *app_vehicles_json(void) {   /* fixed after load: no lock needed */
    SB b = {0};
    sb_puts(&b, "[");
    for (int i = 0; i < g_nmods; i++) {
        Mod *m = &g_mods[i];
        if (m->type != MT_VSPAWN && m->type != MT_PSPAWN) continue;
        for (int k = 0; k < m->nveh; k++) {
            char h[20]; snprintf(h, sizeof h, "%016llX", (unsigned long long)m->veh[k].hash);
            sb_puts(&b, "{"); sb_kstr(&b, "card", m->id); sb_kstr(&b, "model", m->veh[k].model); sb_kstr(&b, "hash", h);
            sb_kstr(&b, "display", m->veh[k].display ? m->veh[k].display : ""); sb_kstr(&b, "group", m->veh[k].group ? m->veh[k].group : ""); sb_close(&b, '}'); sb_puts(&b, ",");
        }
    }
    sb_close(&b, ']');
    return b.p;
}

/* ---------- start ---------- */
static void load_def(const unsigned char *a, const unsigned char *end, const char *name) {
    size_t n = (size_t)(end - a); char *t = malloc(n + 1);
    memcpy(t, a, n); t[n] = 0;
    mods_load_text(t, name);         /* the engine keeps pointers into the parsed tree, not into t */
    free(t);
}

void app_init(const char *platform, const char *default_host) {
    snprintf(g_platform, sizeof g_platform, "%s", platform);
    snprintf(g_host, sizeof g_host, "%s", default_host);
#ifndef __PROSPERO__
    if (getenv("GTA6_DEBUG_PORT")) g_dbg_port = atoi(getenv("GTA6_DEBUG_PORT"));
#endif
    mods_log = logf_;
    mods_progress = on_progress;
    load_def(asset_defs_main, asset_defs_main_end, "built-in");
    load_def(asset_defs_spawner, asset_defs_spawner_end, "vehicle-spawner");
    load_def(asset_defs_extras, asset_defs_extras_end, "extras");
    load_def(asset_defs_player_actions, asset_defs_player_actions_end, "player-actions");
    load_def(asset_defs_peds, asset_defs_peds_end, "ped-models");
    load_def(asset_defs_weapons, asset_defs_weapons_end, "weapons");
    publish();
    logf_("Build: %s. Weapons, ped models, nearby swap, wanted clear and cash redraw enabled.", APP_VERSION);
    logf_("Ready: %d cards. ps5debug must be running and the game open, then press Connect.", g_nmods);
}
