/* app.c: session state, the one-job-at-a-time worker, the log, and the JSON the web page reads.
 *
 * Threading: every device operation runs on one worker thread, one job at a time. HTTP threads never touch
 * the engine's card table: they read a JSON snapshot of the cards that the worker rebuilds at the end of
 * each job, plus a few live fields (busy flag, spawn progress, log), all under one mutex. So the page keeps
 * answering while a job, such as a 6 s model load, is running.
 *
 * Latency: the page does not poll for the outcome of a tap. Every change it can see (busy flag, cards, spawn
 * progress) raises g_rev and wakes the HTTP threads waiting in app_wait_idle / app_wait_rev, so the POST that
 * started a job answers with the finished state, and a page watching a long job is told the moment it moves.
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

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define CONNECT_TIMEOUT_MS 3000
#define WORKER_STACK       (512 * 1024)
#define PROGRESS_EVERY_MS  200      /* how often the load timer alone wakes a watching page */

/* ---------- embedded files (src/assets.S) ---------- */

#define ASSET(name) extern const unsigned char asset_##name[], asset_##name##_end[]
ASSET(defs_main); ASSET(defs_spawner); ASSET(defs_peds); ASSET(defs_weapons); ASSET(defs_0103);
ASSET(index_html); ASSET(app_js); ASSET(style_css); ASSET(manifest); ASSET(sw_js);
ASSET(icon_svg); ASSET(icon_192); ASSET(icon_512);
#define FILE_ASSET(path, type, name) { path, type, asset_##name, asset_##name##_end }

const Asset *app_asset(const char *path) {
    static const Asset files[] = {
        FILE_ASSET("/",                     "text/html; charset=utf-8",       index_html),
        FILE_ASSET("/index.html",           "text/html; charset=utf-8",       index_html),
        FILE_ASSET("/app.js",               "text/javascript; charset=utf-8", app_js),
        FILE_ASSET("/style.css",            "text/css; charset=utf-8",        style_css),
        FILE_ASSET("/manifest.webmanifest", "application/manifest+json",      manifest),
        FILE_ASSET("/sw.js",                "text/javascript; charset=utf-8", sw_js),
        FILE_ASSET("/icon.svg",             "image/svg+xml",                  icon_svg),
        FILE_ASSET("/icon-192.png",         "image/png",                      icon_192),
        FILE_ASSET("/icon-512.png",         "image/png",                      icon_512),
    };
    for (int i = 0; i < COUNT(files); i++)
        if (!strcmp(files[i].path, path)) return &files[i];
    return NULL;
}

/* ---------- JSON output: a growing string ----------
 * sb_k* write "key":value followed by a comma; sb_close drops the last comma and writes the bracket. */

typedef struct { char *p; size_t n, cap; } SB;

static void sb_put(SB *b, const char *s, size_t len) {
    if (b->n + len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap < b->n + len + 1) cap *= 2;
        b->p = realloc(b->p, cap);
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, len);
    b->n += len;
    b->p[b->n] = 0;
}

static void sb_puts(SB *b, const char *s) {
    sb_put(b, s, strlen(s));
}

static void sb_printf(SB *b, const char *fmt, ...) {
    char text[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (n > 0) sb_put(b, text, (size_t)n < sizeof text ? (size_t)n : sizeof text - 1);
}

/* a JSON string with escaping; bytes >= 0x80 pass through (UTF-8) */
static void sb_jstr(SB *b, const char *s) {
    sb_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '"' || *p == '\\') {
            char esc[2] = { '\\', (char)*p };
            sb_put(b, esc, 2);
        } else if (*p < 0x20) {
            sb_printf(b, "\\u%04x", *p);
        } else {
            sb_put(b, (const char *)p, 1);
        }
    }
    sb_puts(b, "\"");
}

static void sb_key(SB *b, const char *key) {
    sb_jstr(b, key);
    sb_puts(b, ":");
}

static void sb_kstr(SB *b, const char *key, const char *value) {
    sb_key(b, key);
    sb_jstr(b, value);
    sb_puts(b, ",");
}

static void sb_kint(SB *b, const char *key, long value) {
    sb_key(b, key);
    sb_printf(b, "%ld,", value);
}

static void sb_open(SB *b, const char *key, char bracket) {
    char open[2] = { bracket, 0 };
    sb_key(b, key);
    sb_puts(b, open);
}

static void sb_close(SB *b, char bracket) {
    char close[2] = { bracket, 0 };
    if (b->n && b->p[b->n - 1] == ',') b->n--;
    sb_put(b, close, 1);
}

/* ---------- state (everything below is guarded by L unless noted) ---------- */

static pthread_mutex_t L = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  changed_cv = PTHREAD_COND_INITIALIZER;
static int      g_busy;         /* a job is running */
static unsigned g_rev;          /* raised on every change the page can see */
static unsigned g_boot;         /* tells one run of this program from the next */
static uint32_t g_pid;          /* the game's process id; 0 = not connected. Written by the worker only. */
static char     g_host[64], g_ver[128], g_brand[200], g_platform[16];
static int      g_fw, g_verified;
static int      g_dbg_port = 744;   /* ps5debug's port; GTA6_DEBUG_PORT overrides it on Linux (tests) */
static char    *g_cards;        /* JSON array, rebuilt by the worker */

/* progress of the running spawn, or the result of the last one */
static struct {
    char id[64];
    int phase, result, sel, timeout;
    unsigned ms;
    char model[64], display[96];
} g_spawn;

#define LOG_N 200
static struct { unsigned seq; char text[220]; } g_log[LOG_N];   /* a ring; g_seq numbers the lines from 1 */
static unsigned g_seq;

/* call with L held */
static void changed(void) {
    g_rev++;
    pthread_cond_broadcast(&changed_cv);
}

/* The full log goes to stderr (the payload loader or the terminal). The page's log stays short: lines with
 * raw addresses and the loader's lines are left out. */
static void logf_(const char *fmt, ...) {
    char line[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", line);
    if (strstr(line, "0x") || strstr(line, ".json") || !strncmp(line, "Loaded ", 7)) return;
    pthread_mutex_lock(&L);
    unsigned seq = ++g_seq;
    g_log[seq % LOG_N].seq = seq;
    snprintf(g_log[seq % LOG_N].text, sizeof g_log[0].text, "%s", line);
    pthread_mutex_unlock(&L);
}

/* the engine reports the progress of a spawn (worker thread) */
static void on_progress(Mod *m) {
    static int last_phase = -1, last_result = -1;
    static DWORD last_tick;
    pthread_mutex_lock(&L);
    /* phase and result changes go out at once; the load timer alone wakes the watchers a few times a second */
    DWORD now = GetTickCount();
    if (m->spawn.phase != last_phase || m->spawn.result != last_result || now - last_tick >= PROGRESS_EVERY_MS) {
        last_phase = m->spawn.phase;
        last_result = m->spawn.result;
        last_tick = now;
        changed();
    }
    snprintf(g_spawn.id, sizeof g_spawn.id, "%s", m->id);
    g_spawn.phase = m->spawn.phase;
    g_spawn.result = m->spawn.result;
    g_spawn.ms = m->spawn.ms;
    g_spawn.sel = m->spawn.sel;
    g_spawn.timeout = m->spawn.timeout;
    if (m->spawn.sel >= 0 && m->spawn.sel < m->spawn.nmodel) {
        const Model *v = &m->spawn.model[m->spawn.sel];
        snprintf(g_spawn.model, sizeof g_spawn.model, "%s", v->model);
        snprintf(g_spawn.display, sizeof g_spawn.display, "%s", v->display ? v->display : v->model);
    }
    pthread_mutex_unlock(&L);
}

/* ---------- cards snapshot (worker thread, or init before any thread exists) ---------- */

static const char *status_name(int s) {
    switch (s) {
    case ST_OFF:     return "off";
    case ST_ON:      return "on";
    case ST_PARTIAL: return "partial";
    case ST_ERR:     return "err";
    case ST_NA:      return "na";
    }
    return "nc";
}

static const char *type_name(int t) {
    switch (t) {
    case MT_CHECK:   return "check";
    case MT_LIST:    return "list";
    case MT_INVITEM: return "invitem";
    case MT_NCALL:   return "ncall";
    case MT_VSPAWN:  return "vspawn";
    case MT_PSPAWN:  return "pspawn";
    }
    return "?";
}

static int jtrue(JNode *n, const char *key) {
    JNode *v = json_get(n, key);
    return v && v->t == J_BOOL && v->b;
}

static int opt_by_name(Mod *m, const char *name) {
    for (int k = 0; name && k < m->nopt; k++)
        if (!strcmp(m->opt[k].name, name)) return k;
    return -1;
}

/* an ncall card whose state is a real on/off read from the game (not a text, not the last action) */
static int ncall_onoff(const Mod *m) {
    return m->type == MT_NCALL && m->rkind && !m->rtext[0];
}

/* One card as the page sees it:
 *   status   "nc" | "off" | "on" | "partial" | "err" | "na"
 *   text     a value read from the game (clock, cash) or the result of an action
 *   onoff    1 = the status is a real on/off state
 *   cur      index of the current option; sel = the option to show as selected (state read from the game)
 *   input    a number or time field; inopt = the option it belongs to
 *   opts     the options of a list / ncall card */
static void card_json(SB *b, Mod *m) {
    int connected = g_pid != 0, on = connected && m->status == ST_ON;
    sb_puts(b, "{");
    sb_kstr(b, "id", m->id);
    sb_kstr(b, "type", type_name(m->type));
    sb_kstr(b, "cat", m->cat);
    sb_kstr(b, "name", m->name);
    sb_kint(b, "searchable", jtrue(m->node, "searchable"));
    sb_kstr(b, "hint_en", json_str(m->node, "hint_en", ""));
    sb_kstr(b, "status", status_name(connected ? m->status : ST_NC));

    char text[64] = "";
    if (on && m->type == MT_NCALL && m->rtext[0]) snprintf(text, sizeof text, "%s", m->rtext);
    if (on && m->type == MT_INVITEM) mod_money_text(m, text, sizeof text);
    sb_kstr(b, "text", text);
    sb_kint(b, "onoff", m->type == MT_CHECK || ncall_onoff(m));

    int has_opts = m->type == MT_LIST || m->type == MT_NCALL;
    int cur = has_opts && m->curopt >= 0 && m->curopt < m->nopt ? m->curopt : -1;
    int sel = -1;
    if (on && m->type == MT_LIST) sel = m->curopt;
    if (connected && ncall_onoff(m) && (m->status == ST_ON || m->status == ST_OFF)) sel = m->curopt;
    sb_kint(b, "cur", connected ? cur : -1);
    sb_kint(b, "sel", sel);

    JNode *in = json_get(m->node, "input");
    int inopt = -1;
    if (m->type == MT_INVITEM) {
        sb_puts(b, "\"input\":{\"kind\":\"number\",");
        sb_printf(b, "\"min\":%.0f,\"max\":%.0f,\"def\":%.0f},", m->inv.min, m->inv.max, m->inv.def);
    } else if (m->type == MT_NCALL && in) {
        inopt = opt_by_name(m, json_str(in, "option", ""));
        sb_open(b, "input", '{');
        sb_kstr(b, "kind", json_str(in, "kind", "number"));
        sb_printf(b, "\"min\":%.0f,\"max\":%.0f,\"def\":%.0f},", json_num(in, "min", 0), json_num(in, "max", 0),
                  json_num(in, "default", 0));
        sb_kint(b, "inopt", inopt);
    }
    if (has_opts) {
        JNode *options = json_get(m->node, "options");
        sb_open(b, "opts", '[');
        for (int k = 0; k < m->nopt; k++) {
            JNode *o = options->kids[k];
            sb_puts(b, "{");
            sb_kint(b, "k", k);
            sb_kstr(b, "name", m->opt[k].name);
            sb_kstr(b, "name_en", json_str(o, "name_en", ""));
            sb_kstr(b, "item", json_str(o, "item", ""));
            sb_kstr(b, "group", json_str(o, "group", ""));
            sb_kint(b, "hidden", k == inopt || jtrue(o, "hidden"));
            sb_close(b, '}');
            sb_puts(b, ",");
        }
        sb_close(b, ']');
        sb_puts(b, ",");
    }
    if (m->type == MT_VSPAWN || m->type == MT_PSPAWN) {
        sb_kint(b, "nveh", m->spawn.nmodel);
        sb_kint(b, "timeout", m->spawn.timeout);
    }
    sb_close(b, '}');
}

static Pack *active_pack(void) {
    return g_npacks > 0 && g_active_pack >= 0 && g_active_pack < g_npacks ? &g_packs[g_active_pack] : NULL;
}

static char *build_cards(void) {
    SB b = {0};
    Pack *ap = active_pack();
    sb_puts(&b, "[");
    for (int i = 0; i < g_nmods; i++) {
        if (ap && g_mods[i].pack != ap) continue;
        if (jtrue(g_mods[i].node, "hidden")) continue;   /* used by other cards only */
        card_json(&b, &g_mods[i]);
        sb_puts(&b, ",");
    }
    sb_close(&b, ']');
    return b.p;
}

/* worker: swap in a fresh snapshot */
static void publish(void) {
    char *cards = build_cards();
    Pack *ap = active_pack();
    pthread_mutex_lock(&L);
    free(g_cards);
    g_cards = cards;
    g_verified = ap ? ap->verified : 0;
    pthread_mutex_unlock(&L);
}

/* ---------- worker ---------- */

enum { JOB_CONNECT, JOB_DISCONNECT, JOB_APPLY, JOB_OFF };
typedef struct {
    int kind;
    int mod, opt;       /* JOB_APPLY, JOB_OFF: the card; JOB_APPLY: its option or model */
    double value;
    char host[64];      /* JOB_CONNECT */
} Job;

static void lost_connection(void) {
    rpc_close();
    mods_session_reset();
    g_active_pack = 0;
    pthread_mutex_lock(&L);
    g_pid = 0;
    pthread_mutex_unlock(&L);
    for (int i = 0; i < g_nmods; i++) g_mods[i].status = ST_NC;
}

static void refresh_all(void) {
    for (int i = 0; i < g_nmods; i++) mod_refresh(&g_mods[i], g_pid);
}

static void do_connect(const char *host) {
    char err[128], ver[128] = "", brand[200] = "";
    int fw = 0;
    if (rpc_connected()) lost_connection();
    mods_session_reset();   /* a new session verifies the game's code, the hooks and the stubs again */
    logf_("Connecting to %s …", host);
    if (rpc_connect(host, g_dbg_port, CONNECT_TIMEOUT_MS, err, sizeof err) != 0) {
        logf_("✗ Could not connect: %s", err);
        return;
    }
    rpc_version(ver, sizeof ver);
    /* ps5debug-NG reports protocol "1.3" and has two extra commands (brand string, firmware). They are only
     * a nicety: if the server does not answer them, reconnect and go on without. */
    if (!strcmp(ver, "1.3") &&
        (rpc_branding(brand, sizeof brand) != 0 || (strstr(brand, "ps5debug-NG") && rpc_fw_version(&fw) != 0))) {
        brand[0] = 0;
        fw = 0;
        if (rpc_connect(host, g_dbg_port, CONNECT_TIMEOUT_MS, err, sizeof err) != 0) {
            logf_("✗ Could not connect: %s", err);
            return;
        }
    }
    if (!rpc_connected()) {
        logf_("✗ Connection lost");
        return;
    }
    Pack *first = active_pack();
    uint32_t pid = rpc_find_pid(first ? first->process : "eboot.bin");
    pthread_mutex_lock(&L);
    snprintf(g_host, sizeof g_host, "%s", host);
    snprintf(g_ver, sizeof g_ver, "%s", ver);
    snprintf(g_brand, sizeof g_brand, "%s", brand);
    g_fw = fw;
    g_pid = pid;
    pthread_mutex_unlock(&L);
    if (!pid) {
        logf_("✗ ps5debug is running but the game is not");
        rpc_close();
        return;
    }
    if (brand[0]) logf_("✓ Connected (%s, firmware %d.%02d)", brand, fw / 100, fw % 100);
    else logf_("✓ Connected (ps5debug %s)", ver);
    uint64_t exec_base = 0;
    if (rpc_find_base(g_pid, &exec_base) == 0 && exec_base) {
        logf_("  executable base: 0x%llX", (unsigned long long)exec_base);
        mods_set_base(exec_base);
    }
    pack_verify_all(g_pid);
    g_active_pack = 0;
    for (int i = 0; i < g_npacks; i++) {
        if (g_packs[i].verified == 1 && !g_packs[i].scaffold) {
            g_active_pack = i;
            break;
        }
    }
    Pack *ap = active_pack();
    if (ap && ap->verified < 0) logf_("✗ Unsupported game version (needs %s)", ap->version);
    refresh_all();
}

static void *worker(void *arg) {
    Job j = *(Job *)arg;
    free(arg);
    if (j.kind == JOB_CONNECT) {
        do_connect(j.host);
    } else if (j.kind == JOB_DISCONNECT) {
        lost_connection();
        logf_("Disconnected");
    } else if (g_pid && j.mod >= 0 && j.mod < g_nmods) {
        Mod *m = &g_mods[j.mod];
        int r = j.kind == JOB_OFF ? mod_remove(m, g_pid) : mod_apply(m, g_pid, j.opt, j.value);
        if (!rpc_connected()) {
            lost_connection();
            logf_("✗ Connection lost");
        } else {
            logf_("%s", r == 0 ? "  Done." : "  ✗ Failed.");
        }
        if (g_pid) refresh_all();
    }
    publish();
    pthread_mutex_lock(&L);
    g_busy = 0;
    changed();
    pthread_mutex_unlock(&L);
    return NULL;
}

/* Starts a job unless one is running. This compare-and-set is what stops a double tap, or two phones, from
 * running the same spawn twice: the second request gets -1 and nothing is queued. Takes ownership of j. */
static int start_job(Job *j) {
    pthread_mutex_lock(&L);
    if (g_busy) {
        pthread_mutex_unlock(&L);
        free(j);
        return -1;
    }
    g_busy = 1;
    changed();
    pthread_mutex_unlock(&L);

    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, WORKER_STACK);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, worker, j);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(j);
        pthread_mutex_lock(&L);
        g_busy = 0;
        changed();
        pthread_mutex_unlock(&L);
        return -1;
    }
    return 0;
}

static Job *new_job(int kind) {
    Job *j = calloc(1, sizeof *j);
    j->kind = kind;
    return j;
}

static int find_mod_index(const char *id) {
    Pack *ap = active_pack();
    for (int i = 0; id && i < g_nmods; i++) {
        if (ap && g_mods[i].pack != ap) continue;
        if (!strcmp(g_mods[i].id, id)) return i;
    }
    return -1;
}

static int is_connected(void) {
    pthread_mutex_lock(&L);
    int connected = g_pid != 0;
    pthread_mutex_unlock(&L);
    return connected;
}

int app_connect(const char *host) {
    struct in_addr addr;
    if (!host || !*host || strlen(host) >= sizeof ((Job *)0)->host || inet_pton(AF_INET, host, &addr) != 1) return -2;
    Job *j = new_job(JOB_CONNECT);
    snprintf(j->host, sizeof j->host, "%s", host);
    return start_job(j);
}

int app_disconnect(void) {
    return start_job(new_job(JOB_DISCONNECT));
}

/* Only fields fixed at load time are read from the card here: this runs on an HTTP thread. */
int app_apply(const char *id, int opt, double value, int off) {
    int i = find_mod_index(id);
    if (i < 0) return -2;
    const Mod *m = &g_mods[i];
    if (m->type == MT_VSPAWN || m->type == MT_PSPAWN) return -2;
    if (off && m->type != MT_CHECK) return -2;
    if ((m->type == MT_LIST || m->type == MT_NCALL) && (opt < 0 || opt >= m->nopt)) return -2;
    if (!is_connected()) return -3;
    Job *j = new_job(off ? JOB_OFF : JOB_APPLY);
    j->mod = i;
    j->opt = opt;
    j->value = value;
    return start_job(j);
}

int app_spawn(const char *id, const char *hash_hex, int opts) {
    int i = find_mod_index(id);
    if (i < 0 || !hash_hex || opts < 0 || opts > 31) return -2;
    const Mod *m = &g_mods[i];
    if (m->type != MT_VSPAWN && m->type != MT_PSPAWN) return -2;
    if (m->type == MT_PSPAWN && opts != 1) return -2;   /* spawn and become is the only mode */
    uint64_t hash = parse_hex_u64(hash_hex);
    int model = -1;
    for (int k = 0; k < m->spawn.nmodel; k++)   /* only models from the list can be asked for */
        if (m->spawn.model[k].hash == hash) model = k;
    if (model < 0) return -2;
    if (!is_connected()) return -3;
    Job *j = new_job(JOB_APPLY);
    j->mod = i;
    j->opt = model;
    j->value = opts;
    return start_job(j);
}

/* ---------- waiting for a change ---------- */

static struct timespec deadline(int ms) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

void app_wait_idle(int ms) {
    struct timespec ts = deadline(ms);
    pthread_mutex_lock(&L);
    while (g_busy && pthread_cond_timedwait(&changed_cv, &L, &ts) == 0) {}
    pthread_mutex_unlock(&L);
}

void app_wait_rev(unsigned rev, int ms) {
    struct timespec ts = deadline(ms);
    pthread_mutex_lock(&L);
    while (g_rev == rev && pthread_cond_timedwait(&changed_cv, &L, &ts) == 0) {}
    pthread_mutex_unlock(&L);
}

/* ---------- JSON for the page ---------- */

static const char *phase_name(int p) {
    switch (p) {
    case VS_PREPARING: return "preparing";
    case VS_LOADING:   return "loading";
    case VS_SPAWNING:  return "spawning";
    case VS_RELEASING: return "releasing";
    }
    return "idle";
}

static const char *result_name(int r) {
    switch (r) {
    case VS_OK:             return "ok";
    case VS_OK_UNCONFIRMED: return "unconfirmed";
    case VS_TIMEOUT:        return "timeout";
    case VS_UNKNOWN_MODEL:  return "unknown_model";
    case VS_NOT_IN_GAME:    return "not_in_game";
    case VS_BUILD_MISMATCH: return "build_mismatch";
    case VS_NOT_PICKED_UP:  return "not_picked_up";
    case VS_ERROR:          return "error";
    case VS_BUSY:           return "busy";
    case VS_OK_FLOATING:    return "floating";
    }
    return "none";
}

/* the log lines after sequence number `since` that are still in the ring */
static void log_json(SB *b, unsigned since) {
    unsigned first = g_seq > LOG_N - 1 ? g_seq - (LOG_N - 1) : 1;
    if (since + 1 > first) first = since + 1;
    sb_open(b, "log", '[');
    for (unsigned seq = first; seq <= g_seq && g_seq; seq++) {
        if (g_log[seq % LOG_N].seq != seq) continue;
        sb_puts(b, "{");
        sb_kint(b, "n", (long)seq);
        sb_kstr(b, "t", g_log[seq % LOG_N].text);
        sb_close(b, '}');
        sb_puts(b, ",");
    }
    sb_close(b, ']');
    sb_puts(b, ",");
}

char *app_state_json(unsigned since) {
    SB b = {0};
    pthread_mutex_lock(&L);
    sb_puts(&b, "{");

    sb_open(&b, "app", '{');
    sb_kstr(&b, "name", APP_NAME);
    sb_kstr(&b, "version", APP_VERSION);
    sb_kstr(&b, "platform", g_platform);
    sb_close(&b, '}');
    sb_puts(&b, ",");

    sb_kint(&b, "busy", g_busy);
    sb_kint(&b, "rev", (long)g_rev);
    sb_kint(&b, "boot", (long)g_boot);
    sb_kint(&b, "connected", g_pid != 0);
    sb_kstr(&b, "host", g_host);

    sb_open(&b, "dbg", '{');
    sb_kstr(&b, "version", g_ver);
    sb_kstr(&b, "brand", g_brand);
    sb_kint(&b, "fw", g_fw);
    sb_close(&b, '}');
    sb_puts(&b, ",");

    Pack *ap = active_pack();
    sb_open(&b, "game", '{');
    sb_kstr(&b, "id", ap ? ap->id : "");
    sb_kstr(&b, "version", ap ? ap->version : "");
    sb_kint(&b, "verified", g_pid ? g_verified : 0);
    sb_kstr(&b, "status", ap && ap->status ? ap->status : "");
    sb_open(&b, "profiles", '[');
    for (int i = 0; i < g_npacks; i++) {
        sb_puts(&b, "{");
        sb_kstr(&b, "id", g_packs[i].id);
        sb_kstr(&b, "version", g_packs[i].version);
        sb_kstr(&b, "status", g_packs[i].status ? g_packs[i].status : "verified");
        sb_kint(&b, "verified", g_pid ? g_packs[i].verified : 0);
        sb_kint(&b, "active", i == g_active_pack);
        sb_close(&b, '}');
        sb_puts(&b, ",");
    }
    sb_close(&b, ']');
    sb_close(&b, '}');
    sb_puts(&b, ",");

    sb_open(&b, "spawn", '{');
    sb_kstr(&b, "id", g_spawn.id);
    sb_kstr(&b, "phase", phase_name(g_spawn.phase));
    sb_kstr(&b, "result", result_name(g_spawn.result));
    sb_kint(&b, "ms", (long)g_spawn.ms);
    sb_kint(&b, "timeout", g_spawn.timeout);
    sb_kstr(&b, "model", g_spawn.model);
    sb_kstr(&b, "display", g_spawn.display);
    sb_close(&b, '}');
    sb_puts(&b, ",");

    sb_key(&b, "cards");
    sb_puts(&b, g_cards ? g_cards : "[]");
    sb_puts(&b, ",");
    log_json(&b, since);
    sb_kint(&b, "seq", (long)g_seq);
    sb_close(&b, '}');
    pthread_mutex_unlock(&L);
    return b.p;
}

/* the model lists of the spawn cards; fixed after load, so no lock is needed */
char *app_vehicles_json(void) {
    SB b = {0};
    Pack *ap = active_pack();
    sb_puts(&b, "[");
    for (int i = 0; i < g_nmods; i++) {
        const Mod *m = &g_mods[i];
        if (ap && m->pack != ap) continue;
        if (m->type != MT_VSPAWN && m->type != MT_PSPAWN) continue;
        for (int k = 0; k < m->spawn.nmodel; k++) {
            const Model *v = &m->spawn.model[k];
            char hash[20];
            snprintf(hash, sizeof hash, "%016llX", (unsigned long long)v->hash);
            sb_puts(&b, "{");
            sb_kstr(&b, "card", m->id);
            sb_kstr(&b, "model", v->model);
            sb_kstr(&b, "hash", hash);
            sb_kstr(&b, "display", v->display ? v->display : "");
            sb_kstr(&b, "group", v->group ? v->group : "");
            sb_close(&b, '}');
            sb_puts(&b, ",");
        }
    }
    sb_close(&b, ']');
    return b.p;
}

/* ---------- start ---------- */

/* the engine keeps pointers into the parsed tree, not into the text */
static void load_def(const unsigned char *begin, const unsigned char *end, const char *name) {
    size_t n = (size_t)(end - begin);
    char *text = malloc(n + 1);
    memcpy(text, begin, n);
    text[n] = 0;
    mods_load_text(text, name);
    free(text);
}

void app_init(const char *platform, const char *default_host) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    g_boot = (unsigned)(((uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u) & 0x7FFFFFFFu);
    snprintf(g_platform, sizeof g_platform, "%s", platform);
    snprintf(g_host, sizeof g_host, "%s", default_host);
#ifndef __PROSPERO__
    if (getenv("GTA6_DEBUG_PORT")) g_dbg_port = atoi(getenv("GTA6_DEBUG_PORT"));
#endif
    mods_log = logf_;
    mods_progress = on_progress;
    /* the first file defines the active default pack; the next three add cards with long model lists;
     * additional profiles (such as the 01.003.001 scaffold) are registered separately. */
    load_def(asset_defs_main, asset_defs_main_end, "built-in");
    load_def(asset_defs_spawner, asset_defs_spawner_end, "vehicle-spawner");
    load_def(asset_defs_peds, asset_defs_peds_end, "ped-models");
    load_def(asset_defs_weapons, asset_defs_weapons_end, "weapons");
    load_def(asset_defs_0103, asset_defs_0103_end, "profile-0103");
    publish();
    logf_("Build: %s. Weapons, ped models, nearby swap, wanted clear and cash redraw enabled.", APP_VERSION);
    logf_("Ready: %d cards (%d build profiles). ps5debug must be running and the game open, then press Connect.",
          g_nmods, g_npacks);
}
