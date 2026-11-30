/* Engine from GTA VI Live Mods v1.1 by 0x6162 (github.com/0xOthmanGTA/GTA6-Live-Mods), ported to POSIX.
 * Changes in this project: Win32 calls replaced through plat.h, the directory loader removed, definition files
 * can extend an already loaded pack ("extends"), the vehicle spawner ("vspawn") and ped models ("pspawn") further
 * down, and the FPS-overlay chain of the native hook is removed along with the Visual cards. */
#include <math.h>
/* mods.c — محرّك المودات
 *
 * صيغة التعريف = ملف غش OnionHEN عادي ({name,id,version,process,mods[{name,type,memory[{offset,on,off}]}]})
 * مع حقول اختيارية زائدة يتجاهلها OnionHEN:
 *   على مستوى الملف: base, verify[{offset,bytes}], nativehook{got,cave,mailbox}
 *   على مستوى المود: id, category, description, requires[], onionhen[] (بديل التصدير)،
 *     type: "checkbox" | "list" (options[{name,memory}]) | "value" (offset,format,min,max,default)
 *           | "invitem" (كمية عنصر مخزون) | "ncall" (options[{name,steps[{native,args,nret,save}]}])
 *
 * قواعد الأمان (من دروس المشروع):
 *   - كل كتابة تتحقّق بالقراءة الراجعة، وأي فشل يوقف التسلسل فورًا.
 *   - التطبيق بالترتيب (الكهوف أولًا، الخطّاف أخيرًا)، والإزالة بالعكس (الخطّاف أولًا).
 *   - الإدخال اللي بايتاته الحالية = on ما نعيد كتابته (ما نلمس كود شغّال بلا داعي).
 *   - لو الحالة جزئية: نفكّ الخطّافات أولًا، ننتظر، ثم نعيد البناء.
 */
#include "plat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mods.h"
#include "ps5rpc.h"
#include "ped_switch.h"
static int jbool_m(JNode *n, const char *k);

Pack g_packs[32]; int g_npacks;
Mod *g_mods; int g_nmods;
static void nolog(const char *f, ...) { (void)f; }
void (*mods_log)(const char *fmt, ...) = nolog;
static void noprogress(Mod *m) { (void)m; }
void (*mods_progress)(Mod *m) = noprogress;
static int vs_parse(Pack *p, Mod *m, JNode *j);
static int cash_redraw(Mod *m, uint32_t pid, int bindings);
static int wanted_clear(Mod *m, uint32_t pid);
static int wanted_six(Mod *m, uint32_t pid);
static int weapon_give(Mod *m, uint32_t pid, uint32_t item);
static int ped_switch(Mod *m, uint32_t pid, int restore);
static int ped_switch_target(Mod *m, uint32_t pid, int restore, uint64_t selected);
const unsigned char *mods_vs_batch(int *len);
static int ps_parse(Pack *p, Mod *m, JNode *j);
static Mod *find_mod(Pack *p, const char *id);
static int vs_ensure_thunk(Mod *m, uint32_t pid);
static int vs_call(Mod *m, uint32_t pid, uint64_t target, const uint64_t *a, int n, uint64_t *ret);

uint64_t parse_hex_u64(const char *s) {
    if (!s) return 0;
    while (*s == ' ') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    return strtoull(s, NULL, 16);
}

int parse_hex_bytes(const char *s, unsigned char **out) {
    *out = NULL;
    if (!s) return 0;
    size_t L = strlen(s);
    unsigned char *b = malloc(L / 2 + 1);
    int n = 0, hi = -1;
    for (const char *p = s; *p; p++) {
        int v;
        if (*p >= '0' && *p <= '9') v = *p - '0';
        else if (*p >= 'a' && *p <= 'f') v = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') v = *p - 'A' + 10;
        else if (*p == ' ' || *p == '-') continue;
        else { free(b); return -1; }
        if (hi < 0) hi = v; else { b[n++] = (unsigned char)(hi << 4 | v); hi = -1; }
    }
    if (hi >= 0) { free(b); return -1; }
    *out = b;
    return n;
}

static int parse_mem(JNode *arr, MemE **out, int *n) {
    *out = NULL; *n = 0;
    if (!arr || arr->t != J_ARR) return 0;
    MemE *m = calloc(arr->nk ? arr->nk : 1, sizeof *m);
    for (int i = 0; i < arr->nk; i++) {
        JNode *e = arr->kids[i];
        m[i].soff = json_str(e, "offset", NULL);
        m[i].son  = json_str(e, "on", NULL);
        m[i].sof  = json_str(e, "off", NULL);
        if (!m[i].soff || !m[i].son) { mods_log("  ! memory entry %d: missing offset/on", i); free(m); return -1; }
        m[i].off = parse_hex_u64(m[i].soff);
        { JNode *in = json_get(e, "init"); m[i].init = in && in->t == J_BOOL && in->b; }
        m[i].lon = parse_hex_bytes(m[i].son, &m[i].on);
        m[i].loff = m[i].sof ? parse_hex_bytes(m[i].sof, &m[i].offb) : 0;
        if (m[i].lon <= 0 || m[i].loff < 0 || (m[i].loff && m[i].loff != m[i].lon)) {
            mods_log("  ! memory entry %d (offset %s): bad hex or on/off length mismatch", i, m[i].soff);
            free(m); return -1;
        }
    }
    *out = m; *n = arr->nk;
    return 0;
}

uint32_t joaat(const char *s) {
    uint32_t h = 0;
    for (; *s; s++) { unsigned char ch = (unsigned char)*s; if (ch >= 'A' && ch <= 'Z') ch += 32; h += ch; h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11; h += h << 15;
    return h;
}

static int load_text(const char *t, const char *fn);
/* يحمّل ملف تعريف من نص في الذاكرة (نسخة الإصدار: التعريفات مضمّنة داخل الـ exe) */
int mods_load_text(const char *t, const char *name) { load_text(t, name); return g_nmods; }
static int load_text(const char *t, const char *fn) {
    char err[160];
    JNode *r = json_parse(t, err, sizeof err);
    if (!r) { mods_log("! %s: %s", fn, err); return -1; }
    /* "extends": id of an already loaded pack. The file's mods are added to that pack (same base, version
     * check and native hook), so upstream definition files can stay untouched. */
    const char *ext = json_str(r, "extends", NULL);
    Pack *p = NULL;
    if (ext) {
        for (int i = 0; i < g_npacks; i++)
            if (!strcmp(g_packs[i].id, ext) && !strcmp(g_packs[i].version, json_str(r, "version", "?"))) p = &g_packs[i];
        if (!p) { mods_log("! %s: extends %s v%s, which is not loaded", fn, ext, json_str(r, "version", "?")); json_free(r); return -1; }
        goto mods;
    }
    if (g_npacks >= 32) { json_free(r); return -1; }

    p = &g_packs[g_npacks];
    memset(p, 0, sizeof *p);
    snprintf(p->file, sizeof p->file, "%s", fn);
    p->root = r;
    p->name = json_str(r, "name", "?");
    p->id = json_str(r, "id", "?");
    p->version = json_str(r, "version", "?");
    p->process = json_str(r, "process", "eboot.bin");
    p->base = json_get(r, "base") ? parse_hex_u64(json_str(r, "base", "400000")) : 0x400000;
    /* verify: [{offset, bytes}] — بايتات لازم تطابق عشان نتأكد من إصدار اللعبة */
    JNode *va = json_get(r, "verify");
    if (va && va->t == J_ARR) {
        p->verify = calloc(va->nk + 1, sizeof(MemE));
        for (int i = 0; i < va->nk; i++) {
            p->verify[i].off = parse_hex_u64(json_str(va->kids[i], "offset", "0"));
            p->verify[i].lon = parse_hex_bytes(json_str(va->kids[i], "bytes", ""), &p->verify[i].on);
        }
        p->nverify = va->nk;
    }
    JNode *nh = json_get(r, "nativehook");
    if (nh) {
        p->has_nh = 1;
        p->nh_got  = p->base + parse_hex_u64(json_str(nh, "got", "0"));
        p->nh_cave = p->base + parse_hex_u64(json_str(nh, "cave", "0"));
        p->nh_mb   = p->base + parse_hex_u64(json_str(nh, "mailbox", "0"));
        p->nh_shook = json_str(nh, "script_hook", NULL) ? p->base + parse_hex_u64(json_str(nh, "script_hook", "0")) : 0;
        p->nh_scave = json_str(nh, "script_cave", NULL) ? p->base + parse_hex_u64(json_str(nh, "script_cave", "0")) : 0;
    }
    p->cash_refresh = json_get(r, "cash_refresh");
mods:;
    JNode *ms = json_get(r, "mods");
    int added = 0;
    if (ms && ms->t == J_ARR) {
        g_mods = realloc(g_mods, (g_nmods + ms->nk) * sizeof(Mod));
        for (int i = 0; i < ms->nk; i++) {
            JNode *j = ms->kids[i];
            Mod *m = &g_mods[g_nmods];
            memset(m, 0, sizeof *m);
            m->pack = p; m->node = j; m->curopt = -1;
            m->name = json_str(j, "name", "(unnamed)");
            m->id = json_str(j, "id", m->name);
            m->cat = json_str(j, "category", "Other");
            m->desc = json_str(j, "description", "");
            const char *ty = json_str(j, "type", "checkbox");
            m->type = !strcmp(ty, "list") ? MT_LIST : !strcmp(ty, "value") ? MT_VALUE : !strcmp(ty, "invitem") ? MT_INVITEM : !strcmp(ty, "ncall") ? MT_NCALL : !strcmp(ty, "vspawn") ? MT_VSPAWN : !strcmp(ty, "pspawn") ? MT_PSPAWN : !strcmp(ty, "checkbox") ? MT_CHECK : -1;
            if (m->type < 0) { mods_log("! %s: unsupported type \"%s\" — skipped", m->name, ty); continue; }
            JNode *rq = json_get(j, "requires");
            if (rq && rq->t == J_ARR) for (int k = 0; k < rq->nk && k < 8; k++) if (rq->kids[k]->t == J_STR) m->req[m->nreq++] = rq->kids[k]->s;
            m->onionhen = json_get(j, "onionhen");
            m->exportsel = !(m->onionhen && m->onionhen->t == J_ARR && m->onionhen->nk == 0) && !(m->onionhen && m->onionhen->t == J_BOOL && !m->onionhen->b);
            if (m->type == MT_VALUE || m->type == MT_INVITEM || m->type == MT_NCALL || m->type == MT_VSPAWN || m->type == MT_PSPAWN) m->exportsel = m->exportsel && m->onionhen != NULL;
            m->canexport = m->exportsel;
            int bad = 0;
            if (m->type == MT_CHECK) bad = parse_mem(json_get(j, "memory"), &m->mem, &m->nmem) || m->nmem == 0;
            if (m->type == MT_LIST || m->type == MT_NCALL) {
                JNode *op = json_get(j, "options");
                if (!op || op->t != J_ARR || !op->nk) bad = 1;
                else {
                    m->opt = calloc(op->nk, sizeof(Opt)); m->nopt = op->nk;
                    for (int k = 0; k < op->nk && !bad; k++) {
                        m->opt[k].name = (char*)json_str(op->kids[k], "name", "?");
                        if (m->type == MT_LIST) bad = parse_mem(json_get(op->kids[k], "memory"), &m->opt[k].mem, &m->opt[k].nmem) || !m->opt[k].nmem;
                        if (!bad && json_get(op->kids[k], "after")) bad = parse_mem(json_get(op->kids[k], "after"), &m->opt[k].after, &m->opt[k].nafter) != 0;
                        if (!bad && (m->type == MT_NCALL || json_get(op->kids[k], "steps"))) {   /* list options may add steps after their memory writes */
                            JNode *st = json_get(op->kids[k], "steps");
                            if (!st || st->t != J_ARR || !st->nk) bad = 1;
                            else {
                                m->opt[k].ns = calloc(st->nk, sizeof(NStep)); m->opt[k].nns = st->nk;
                                for (int q = 0; q < st->nk; q++) {
                                    JNode *e = st->kids[q]; NStep *n = &m->opt[k].ns[q];
                                    n->special = json_str(e, "special", NULL); n->sval = json_num(e, "value", 5000);
                                    n->cfunc = json_str(e, "cfunc", NULL) != NULL;   /* an ordinary game function, called through the call stub */
                                    n->fn = n->special ? 1 : p->base + parse_hex_u64(json_str(e, n->cfunc ? "cfunc" : "native", "0"));
                                    n->nret = (int)json_num(e, "nret", 0);
                                    n->save = json_str(e, "save", NULL);
                                    n->needs = jbool_m(e, "needs");
                                    n->ok0 = jbool_m(e, "ok0");
                                    n->script = jbool_m(e, "script");
                                    if (n->script && (!p->nh_shook || !p->nh_scave)) { mods_log("! %s: script step needs script_hook/script_cave", m->name); bad = 1; }
                                    JNode *a = json_get(e, "args");
                                    for (int z = 0; a && a->t == J_ARR && z < a->nk && z < 16; z++) n->args[n->nargs++] = a->kids[z]->s;
                                    if (n->fn == p->base) bad = 1;
                                }
                            }
                            if (!p->has_nh) { mods_log("! %s: ncall mod needs nativehook in the file", m->name); bad = 1; }
                        }
                    }
                }
            }
            if (m->type == MT_NCALL) m->rkind = json_str(j, "read", NULL);
            if (m->type == MT_VSPAWN) bad = vs_parse(p, m, j);
            if (m->type == MT_PSPAWN) bad = ps_parse(p, m, j);
            if (m->type == MT_INVITEM) {
                m->iv_hook  = p->base + parse_hex_u64(json_str(j, "hook", "0"));
                m->iv_table = p->base + parse_hex_u64(json_str(j, "item_table", "0"));
                m->iv_item  = parse_hex_u64(json_str(j, "item", "0"));
                m->iv_cat   = parse_hex_u64(json_str(j, "item_category", "0"));
                snprintf(m->fmt, sizeof m->fmt, "i64");
                m->vmin = json_num(j, "min", 0); m->vmax = json_num(j, "max", 999999999);
                m->vdef = json_num(j, "default", 10000);
                m->iv_sib = json_str(j, "sibling_of", NULL);
                if (!m->iv_hook || !m->iv_table || !m->iv_item || !m->iv_cat) { mods_log("! %s: invitem needs hook, item_table, item, item_category", m->name); bad = 1; }
            }
            if (m->type == MT_VALUE) {
                m->voff = p->base + parse_hex_u64(json_str(j, "offset", "0"));
                snprintf(m->fmt, sizeof m->fmt, "%s", json_str(j, "format", "f32"));
                m->vmin = json_num(j, "min", -1e30); m->vmax = json_num(j, "max", 1e30);
                m->vdef = json_num(j, "default", 0);
            }
            if (bad) { mods_log("! %s: skipped mod \"%s\" (bad definition)", fn, m->name); continue; }
            /* "extend": this entry is not a card of its own; its options are appended to an existing card */
            const char *xid = json_str(j, "extend", NULL);
            if (xid) {
                Mod *t = find_mod(p, xid);
                if (!t || t->type != m->type || !m->nopt) { mods_log("! %s: cannot extend \"%s\"", fn, xid); continue; }
                /* an option with "replaces": "<option name>" takes over that option's steps; the others are appended */
                JNode *xo = json_get(j, "options");
                t->opt = realloc(t->opt, (t->nopt + m->nopt) * sizeof(Opt));
                for (int k = 0; k < m->nopt; k++) {
                    const char *rp = json_str(xo->kids[k], "replaces", NULL); int at = -1;
                    for (int q = 0; rp && q < t->nopt; q++) if (!strcmp(t->opt[q].name, rp)) at = q;
                    if (rp && at < 0) { mods_log("! %s: \"%s\" has no option \"%s\"", fn, xid, rp); continue; }
                    if (at >= 0) { t->opt[at].ns = m->opt[k].ns; t->opt[at].nns = m->opt[k].nns; }
                    else t->opt[t->nopt++] = m->opt[k];
                }
                free(m->opt); added++;
                continue;
            }
            g_nmods++; added++;
        }
    }
    mods_log("Loaded %s: %s %s v%s — %d mods", fn, p->id, p->name, p->version, added);
    if (!ext) g_npacks++;
    return 0;
}

void mods_free(void) {
    /* الذاكرة الصغيرة للإدخالات ما نحررها بالتفصيل — نحرر الشجرة والمصفوفات */
    for (int i = 0; i < g_npacks; i++) json_free(g_packs[i].root);
    free(g_mods); g_mods = NULL; g_nmods = 0; g_npacks = 0;
}

/* ---------- الحالة ---------- */

static int mem_state(Pack *p, MemE *m, int n, uint32_t pid) {
    int allon = 1, alloff = 1, differing = 0;
    unsigned char buf[2048];
    for (int i = 0; i < n; i++) {
        if (m[i].init) continue;
        unsigned char *b = m[i].lon <= (int)sizeof buf ? buf : malloc(m[i].lon);
        if (rpc_read(pid, p->base + m[i].off, b, m[i].lon) != 0) { if (b != buf) free(b); return ST_ERR; }
        int on = !memcmp(b, m[i].on, m[i].lon);
        int dif = m[i].offb && memcmp(m[i].on, m[i].offb, m[i].lon);
        if (!on) allon = 0;
        if (dif) { differing = 1; if (memcmp(b, m[i].offb, m[i].lon)) alloff = 0; }
        if (b != buf) free(b);
    }
    if (allon) return ST_ON;
    if (!differing) return ST_OFF;
    return alloff ? ST_OFF : ST_PARTIAL;
}

static int read_value(Mod *m, uint32_t pid, double *v) {
    unsigned char b[8] = {0};
    int sz = !strcmp(m->fmt, "u8") ? 1 : 4;
    if (rpc_read(pid, m->voff, b, sz) != 0) return -1;
    if (!strcmp(m->fmt, "f32")) { float f; memcpy(&f, b, 4); *v = f; }
    else if (!strcmp(m->fmt, "i32")) { int32_t x; memcpy(&x, b, 4); *v = x; }
    else if (!strcmp(m->fmt, "u8")) *v = b[0];
    else { uint32_t x; memcpy(&x, b, 4); *v = x; }
    return 0;
}

static Mod *find_mod(Pack *p, const char *id);
static int jbool_m(JNode *n, const char *k) { JNode *v = json_get(n, k); return v && v->t == J_BOOL && v->b; }

/* ---------- ncall: call natives from a game thread (GOT hook + command mailbox) ----------
 * cave: if (*(u32*)MB == 1 && lock cmpxchg(MB, 1 -> 3)) { ((fn)[MB+8])(MB+0x10); *(u32*)MB = 2; } jmp orig
 * mailbox: +0 flag | +8 fn | +0x10 ctx {args*=MB+0x40, ret*=MB+0xC0, argc, nret} | +0x40 args[16] | +0xC0 ret[8] */
#define NC_CAVE_LEN 85
static void nc_build_cave(unsigned char *c, uint64_t mb, uint64_t orig) {
    static const unsigned char t[NC_CAVE_LEN] = {
        0x48,0xB8, 0,0,0,0,0,0,0,0,  0x83,0x38,0x01,  0x75,0x3A,
        0x53,0x57,0x56,0x52,0x51,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,
        0x48,0x89,0xC3,  0xB8,0x01,0,0,0,  0xBA,0x03,0,0,0,  0xF0,0x0F,0xB1,0x13,  0x75,0x0D,
        0x48,0x8D,0x7B,0x10,  0xFF,0x53,0x08,  0xC7,0x03,0x02,0,0,0,
        0x41,0x5B,0x41,0x5A,0x41,0x59,0x41,0x58,0x59,0x5A,0x5E,0x5F,0x5B,
        0x48,0xB8, 0,0,0,0,0,0,0,0,  0xFF,0xE0 };
    memcpy(c, t, NC_CAVE_LEN); memcpy(c + 2, &mb, 8); memcpy(c + 75, &orig, 8);
}
static int nc_ensure_hook(Pack *p, uint32_t pid) {
    uint64_t got = 0; unsigned char cur[NC_CAVE_LEN], want[NC_CAVE_LEN];
    if (rpc_read(pid, p->nh_got, &got, 8) != 0 || !got) { mods_log("  x hook: GOT slot not readable"); return -1; }
    if (rpc_read(pid, p->nh_cave, cur, NC_CAVE_LEN) != 0) { mods_log("  x hook: cave not readable"); return -1; }
    if (got == p->nh_cave) {
        uint64_t orig; memcpy(&orig, cur + 75, 8); nc_build_cave(want, p->nh_mb, orig);
        if (memcmp(cur, want, NC_CAVE_LEN)) { mods_log("  x hook: GOT points at the cave but the cave bytes differ"); return -1; }
        return 0;
    }
    if (got < 0x800000000ULL) { mods_log("  x hook: GOT holds 0x%llX (not a library address)", (unsigned long long)got); return -1; }
    int empty = 1; for (int i = 0; i < NC_CAVE_LEN; i++) if (cur[i]) { empty = 0; break; }
    if (!empty) { uint64_t o; memcpy(&o, cur + 75, 8); nc_build_cave(want, p->nh_mb, o); if (memcmp(cur, want, NC_CAVE_LEN)) { mods_log("  x hook: cave area is not empty"); return -1; } }
    uint32_t zero = 0; rpc_write_verified(pid, p->nh_mb, &zero, 4);
    nc_build_cave(want, p->nh_mb, got);
    if (rpc_write_verified(pid, p->nh_cave, want, NC_CAVE_LEN) != 0) { mods_log("  x hook: writing the cave failed"); return -1; }
    if (rpc_write_verified(pid, p->nh_got, &p->nh_cave, 8) != 0) { mods_log("  x hook: writing the GOT slot failed"); return -1; }
    mods_log("  native hook installed (pad read -> cave)");
    return 0;
}

/* ---------- script-thread entry (2026-11-28) ----------
 * Natives that create things (CREATE_PED) crashed the game when called from the pad-read thread. VI-Patch runs its
 * code inside script native handlers, so we add a second entry at the start of the PLAYER_PED_ID handler (scripts call
 * it every frame on the script thread). Same mailbox, flag 5 instead of 1; the pad cave only takes 1.
 * site: the handler's first 6 bytes (push rbp; mov rbp,rsp; push r15) -> jmp cave (5 bytes written in one go).
 * cave = the pad cave with cmp/cmpxchg on 5, then the 6 displaced bytes and a jump back to site+6. */
#define SC_DISP 6
#define SC_CAVE_LEN (73 + SC_DISP + 12)
static const unsigned char sc_orig[SC_DISP] = { 0x55, 0x48,0x89,0xE5, 0x41,0x57 };
static void sc_build_cave(unsigned char *c, uint64_t mb, uint64_t back) {
    unsigned char t[NC_CAVE_LEN]; nc_build_cave(t, mb, 0);
    memcpy(c, t, 73); c[12] = 0x05; c[32] = 0x05;            /* cmp dword [rax],5 / mov eax,5 (cmpxchg 5 -> 3) */
    memcpy(c + 73, sc_orig, SC_DISP);
    c[73 + SC_DISP] = 0x48; c[74 + SC_DISP] = 0xB8; memcpy(c + 75 + SC_DISP, &back, 8);
    c[83 + SC_DISP] = 0xFF; c[84 + SC_DISP] = 0xE0;
}
static int nc_ensure_script_hook(Pack *p, uint32_t pid) {
    unsigned char site[SC_DISP], cur[SC_CAVE_LEN], want[SC_CAVE_LEN], jmp[5];
    int32_t rel = (int32_t)(p->nh_scave - (p->nh_shook + 5));
    jmp[0] = 0xE9; memcpy(jmp + 1, &rel, 4);
    sc_build_cave(want, p->nh_mb, p->nh_shook + SC_DISP);
    if (rpc_read(pid, p->nh_shook, site, SC_DISP) != 0 || rpc_read(pid, p->nh_scave, cur, SC_CAVE_LEN) != 0) { mods_log("  x script hook: not readable"); return -1; }
    if (!memcmp(site, jmp, 5)) {
        if (memcmp(cur, want, SC_CAVE_LEN)) { mods_log("  x script hook: the site jumps to the cave but the cave bytes differ"); return -1; }
        return 0;
    }
    if (memcmp(site, sc_orig, SC_DISP)) { mods_log("  x script hook: unexpected bytes at the site (another patch?)"); return -1; }
    for (int i = 0; i < SC_CAVE_LEN; i++) if (cur[i] && cur[i] != want[i]) { mods_log("  x script hook: cave area is not empty"); return -1; }
    if (rpc_write_verified(pid, p->nh_scave, want, SC_CAVE_LEN) != 0) { mods_log("  x script hook: writing the cave failed"); return -1; }
    if (rpc_write_verified(pid, p->nh_shook, jmp, 5) != 0) { mods_log("  x script hook: writing the jump failed"); return -1; }
    mods_log("  script-thread hook installed (PLAYER_PED_ID -> cave)");
    return 0;
}
/* keep_tail: write only arg slots 0..9 and leave slots 10..15 (mailbox +0x90..+0xBF) alone. The vehicle spawner
 * keeps its request handle there for the whole spawn (see vs_run). Every other caller rewrites the whole area. */
static int nc_call(Pack *p, uint32_t pid, uint64_t fn, const uint64_t *args, int n, int nret, uint64_t *out, uint32_t go, int keep_tail) {
    uint32_t f = 0;
    if (rpc_read(pid, p->nh_mb, &f, 4) != 0) return -1;
    if (f == 1 || f == 3 || f == 5) { mods_log("  x mailbox busy (%u)", f); return -1; }
    uint64_t hdr[3] = { fn, p->nh_mb + 0x40, p->nh_mb + 0xC0 }; uint32_t cnt[2] = { (uint32_t)n, (uint32_t)nret };
    unsigned char z[0x40] = {0}, za[0x80] = {0};
    if (n > (keep_tail ? 10 : 16)) return -1;
    memcpy(za, args, 8 * n);   /* always rewrite the whole arg area: stale args from the previous call once crashed the game */
    if (rpc_write_raw(pid, p->nh_mb + 0x40, za, keep_tail ? 0x50 : sizeof za) != 0 || rpc_write_raw(pid, p->nh_mb + 0xC0, z, 0x40) != 0 ||
        rpc_write_raw(pid, p->nh_mb + 8, hdr, 24) != 0 || rpc_write_raw(pid, p->nh_mb + 0x20, cnt, 8) != 0) return -1;
    f = go; if (rpc_write_raw(pid, p->nh_mb, &f, 4) != 0) return -1;
    DWORD t0 = GetTickCount();
    while (GetTickCount() - t0 < 3000) {
        Sleep(15);
        if (rpc_read(pid, p->nh_mb, &f, 4) != 0) return -1;
        if (f == 2) { if (nret) rpc_read(pid, p->nh_mb + 0xC0, out, 8 * nret); return 0; }
    }
    if (f == 1 || f == 5) { f = 0; rpc_write_raw(pid, p->nh_mb, &f, 4); mods_log(go == 5 ? "  x no script picked up the call (loading? paused?)" : "  x the game did not pick up the call (paused? menu?)"); }
    else mods_log("  x native call did not finish (flag %u)", f);
    return -1;
}
/* ---------- stamina: the values live in anti-cheat encoded modifier records (0x44 bytes each) ----------
 * Found 2026-11-27 (work log): component = 0xCF7FA0([ped+0x9C]) computed from memory only:
 * slot = u16[[0xE0ECE58] + ((id&0x1FFFF)*u32[0xE0ECE4C] + 0x44)*2]; comp = [[0xE0ECE68]+0x440] + slot*[[0xE0ECE68]+0x448].
 * Records: count [comp+0x1C], array [comp+0x20]. Base B = pair (+0xC, key +0x10), cap E = pair (+0x14, key +0x18);
 * the game sums them every frame (0x23FB080), so we re-encode one record with its own keys. A reload rebuilds them. */
static uint32_t rl32(uint32_t x, unsigned c) { c &= 31; return c ? (x << c) | (x >> (32 - c)) : x; }
static uint32_t rr32(uint32_t x, unsigned c) { return rl32(x, 32 - (c & 31)); }
static uint32_t rdu(const unsigned char *r, int o) { uint32_t v; memcpy(&v, r + o, 4); return v; }
static float st_decB(const unsigned char *r) { uint32_t k = rr32(rdu(r, 0x10), 18); uint32_t x = ~rr32(rl32(rdu(r, 0xC) ^ k, (k & 0xF) + 3), 16); float f; memcpy(&f, &x, 4); return f; }
static float st_decE(const unsigned char *r) { uint32_t k = rr32(rdu(r, 0x18), 17); uint32_t x = ~rl32(rr32(rdu(r, 0x14) ^ k, 16), (k & 0xF) + 4); float f; memcpy(&f, &x, 4); return f; }
static uint32_t st_encB(const unsigned char *r, float v) { uint32_t fb; memcpy(&fb, &v, 4); uint32_t k = rr32(rdu(r, 0x10), 18); return rr32(rl32(~fb, 16), (k & 0xF) + 3) ^ k; }
static uint32_t st_encE(const unsigned char *r, float v) { uint32_t fb; memcpy(&fb, &v, 4); uint32_t k = rr32(rdu(r, 0x18), 17); return rl32(rr32(~fb, (k & 0xF) + 4), 16) ^ k; }
static float st_decD(const unsigned char *r) { uint32_t k = rr32(rdu(r, 0x20), 17); uint32_t x = ~rr32(rl32(rdu(r, 0x1C) ^ k, (k & 0xF) + 5), 16); float f; memcpy(&f, &x, 4); return f; }
static uint32_t st_encA(const unsigned char *r, float v) { uint32_t fb; memcpy(&fb, &v, 4); uint32_t k = rr32(rdu(r, 8), 18); return rl32(rr32(~fb, (k & 0xF) + 2), 16) ^ k; }
/* the original record words are kept INSIDE the game (unused bss at the end of the image, nothing references
 * 0xEBC7F00..FFF): {u64 record address, u32 orig +0xC, u32 orig +0x14}. So "off" works after the tool was restarted,
 * and the game clears it when it closes. (v1 kept them in the tool and could not restore after a tool restart.) */
#define ST_SAVE 0xEBC7FF0ULL

/* finds the player's stamina modifier records (read only). quiet = no log lines (used by the state read on connect) */
static int st_records(uint32_t pid, uint64_t *arr_out, uint32_t *cnt_out, int quiet) {
    void (*L)(const char *, ...) = quiet ? nolog : mods_log;
    uint64_t ped = 0, g2 = 0, g3 = 0, base = 0, stride = 0, arr = 0; uint32_t id = 0, g1 = 0, cnt = 0; uint16_t slot = 0;
    if (rpc_read(pid, 0xE0DBCB0, &ped, 8) || !ped || rpc_read(pid, ped + 0x9C, &id, 4)) { L("  x stamina: player ped not readable"); return -1; }
    if ((id & 0x3E0000) != 0x60000) { L("  x stamina: unexpected ped id %X", id); return -1; }
    if (rpc_read(pid, 0xE0ECE4C, &g1, 4) || rpc_read(pid, 0xE0ECE58, &g2, 8) || rpc_read(pid, 0xE0ECE68, &g3, 8)) return -1;
    if (rpc_read(pid, g2 + ((uint64_t)(id & 0x1FFFF) * g1 + 0x44) * 2, &slot, 2) || slot == 0xFFFF) { L("  x stamina: no component"); return -1; }
    if (rpc_read(pid, g3 + 0x440, &base, 8) || rpc_read(pid, g3 + 0x448, &stride, 8) || !base || stride != 0xD8) { L("  x stamina: component pool changed (stride %llX)", (unsigned long long)stride); return -1; }
    uint64_t comp = base + slot * stride, owner = 0;
    if (rpc_read(pid, comp + 8, &owner, 8) || owner != ped) { L("  x stamina: component does not belong to the player"); return -1; }
    if (rpc_read(pid, comp + 0x1C, &cnt, 4) || rpc_read(pid, comp + 0x20, &arr, 8) || cnt < 1 || cnt > 16 || !arr) { L("  x stamina: no modifier records"); return -1; }
    *arr_out = arr; *cnt_out = cnt; return 0;
}

/* state read (no writes): ON when the record saved at ST_SAVE is still one of the player's records and still raised */
static int stamina_state(uint32_t pid) {
    struct { uint64_t addr; uint32_t c, e; } sv = {0}; uint64_t arr = 0; uint32_t cnt = 0, cur = 0;
    if (rpc_read(pid, ST_SAVE, &sv, sizeof sv)) return ST_ERR;
    if (!sv.addr) return ST_OFF;
    if (st_records(pid, &arr, &cnt, 1)) return ST_NA;
    if (sv.addr < arr || sv.addr >= arr + (uint64_t)cnt * 0x44 || (sv.addr - arr) % 0x44) return ST_OFF;   /* records rebuilt (reload) */
    if (rpc_read(pid, sv.addr + 0xC, &cur, 4)) return ST_ERR;
    return cur != sv.c ? ST_ON : ST_OFF;
}

/* game clock (read only): GameClock 0xE0EC6D0, hours/minutes/seconds at +0x10/+0x14/+0x18 (ClockSetTime 0x577AFD0 writes them) */
static int clock_state(uint32_t pid, char *out, int len) {
    uint32_t t[3];
    if (rpc_read(pid, 0xE0EC6E0, t, sizeof t)) return ST_ERR;
    if (t[0] > 23 || t[1] > 59 || t[2] > 59) return ST_NA;
    snprintf(out, len, "%02u:%02u", t[0], t[1]); return ST_ON;
}

static int stamina_max(Pack *p, uint32_t pid, double value, int restore) {
    (void)p;
    uint64_t arr = 0; uint32_t cnt = 0;
    if (st_records(pid, &arr, &cnt, 0)) return -1;
    static unsigned char rec[16][0x44]; int best = -1; float bestE = -1;
    if (rpc_read(pid, arr, rec, cnt * 0x44)) return -1;
    struct { uint64_t addr; uint32_t c, e; } sv = {0};
    if (rpc_read(pid, ST_SAVE, &sv, sizeof sv)) return -1;
    if (restore) {
        if (!sv.addr) { mods_log("  - stamina: nothing saved to restore (a reload already resets it)"); return 0; }
        for (uint32_t i = 0; i < cnt; i++) if (arr + i * 0x44 == sv.addr) {
            unsigned char *r = rec[i];
            memcpy(r + 0xC, &sv.c, 4); memcpy(r + 0x14, &sv.e, 4);
            float mx = st_decB(r) * st_decD(r); if (mx > st_decE(r)) mx = st_decE(r);
            uint32_t a = st_encA(r, mx);   /* current part back to its normal full value (else it stays ~5000 until drained) */
            if (rpc_write_verified(pid, sv.addr + 0xC, &sv.c, 4) || rpc_write_verified(pid, sv.addr + 0x14, &sv.e, 4) ||
                rpc_write_verified(pid, sv.addr + 4, &a, 4)) return -1;
            memset(&sv, 0, sizeof sv); rpc_write_verified(pid, ST_SAVE, &sv, sizeof sv);
            mods_log("  ✓ stamina record restored (base/cap %.0f/%.0f, full %.1f)", st_decB(r), st_decE(r), mx); return 0;
        }
        memset(&sv, 0, sizeof sv); rpc_write_verified(pid, ST_SAVE, &sv, sizeof sv);
        mods_log("  - stamina: records were rebuilt (reload), nothing to restore"); return 0;
    }
    for (uint32_t i = 0; i < cnt; i++) {
        float e = st_decE(rec[i]), b = st_decB(rec[i]);
        if (b == b && e == e && b > 0 && b < 1e6f && e > bestE) { bestE = e; best = (int)i; }
    }
    if (best < 0) { mods_log("  x stamina: records do not decode"); return -1; }
    unsigned char *r = rec[best]; uint64_t ra = arr + (uint64_t)best * 0x44;
    if (st_decB(r) >= (float)value - 1) { mods_log("  = stamina already raised"); return 0; }
    uint32_t c = st_encB(r, (float)value), e = st_encE(r, (float)value);
    float d = st_decD(r); if (!(d > 0 && d <= 4)) d = 1;
    uint32_t a = st_encA(r, (float)value * d);   /* fill this record's current part to its new max right away */
    if (sv.addr != ra) { sv.addr = ra; sv.c = rdu(r, 0xC); sv.e = rdu(r, 0x14);
        if (rpc_write_verified(pid, ST_SAVE, &sv, sizeof sv)) { mods_log("  x stamina: could not save the original"); return -1; } }
    if (rpc_write_verified(pid, ra + 0xC, &c, 4) || rpc_write_verified(pid, ra + 0x14, &e, 4) || rpc_write_verified(pid, ra + 4, &a, 4)) { mods_log("  x stamina: write failed"); return -1; }
    mods_log("  ✓ stamina record %d: base/cap %.0f/%.0f -> %.0f (verified)", best, st_decB(r), st_decE(r), value);
    Sleep(400);   /* let the game recompute the max (next frames) before the following "fill" step uses it */
    return 0;
}

static int nc_run(Mod *m, uint32_t pid, int opt, double value) {
    Pack *p = m->pack; Opt *o = &m->opt[opt];
    int hook_ready = 0;
    const char *sn[8]; uint64_t sv[8][4]; int ns = 0;
    for (int i = 0; i < o->nns; i++) {
        NStep *st = &o->ns[i]; uint64_t a[16]; int na = 0;
        if (st->special && !strcmp(st->special, "weapon_give")) {
            if (weapon_give(m, pid, (uint32_t)st->sval) != 0) return -1;
            continue;
        }
        if (st->special && !strcmp(st->special, "wanted_clear")) {
            if (wanted_clear(m, pid) != 0) return -1;
            continue;
        }
        if (st->special && !strcmp(st->special, "wanted_six")) {
            if (wanted_six(m, pid) != 0) return -1;
            continue;
        }
        if (st->special && (!strcmp(st->special, "cash_redraw") || !strcmp(st->special, "cash_bindings"))) {
            if (cash_redraw(m, pid, !strcmp(st->special, "cash_bindings")) != 0) return -1;
            continue;
        }
        if (st->special && (!strcmp(st->special, "ped_nearby") || !strcmp(st->special, "ped_restore"))) {
            if (ped_switch(m, pid, !strcmp(st->special, "ped_restore")) != 0) return -1;
            continue;
        }
        if (!hook_ready) { if (nc_ensure_hook(p, pid) != 0) return -1; hook_ready = 1; }
        if (st->special) {   /* built-in step that is not a native call */
            if (!strcmp(st->special, "stamina_max") || !strcmp(st->special, "stamina_restore")) {
                if (stamina_max(p, pid, st->sval, !strcmp(st->special, "stamina_restore")) != 0) return -1;
                continue;
            }
            mods_log("  x unknown special step %s", st->special); return -1;
        }
        for (int k = 0; k < st->nargs && na < 15; k++) {
            const char *t = st->args[k];
            if (!t) continue;
            if (!strcmp(t, "$value")) a[na++] = (uint64_t)(int64_t)value;
            else if (!strcmp(t, "$h")) a[na++] = (uint64_t)((int64_t)value / 60);
            else if (!strcmp(t, "$m")) a[na++] = (uint64_t)((int64_t)value % 60);
            else if (t[0] == '$') {
                char nm[32]; int idx = -1; const char *dot = strchr(t + 1, '.');
                size_t L = dot ? (size_t)(dot - t - 1) : strlen(t + 1); if (L > 31) L = 31; memcpy(nm, t + 1, L); nm[L] = 0;
                if (dot) idx = atoi(dot + 1);
                int s = -1; for (int q = 0; q < ns; q++) if (!strcmp(sn[q], nm)) s = q;
                if (s < 0) { mods_log("  x unknown value %s", t); return -1; }
                if (idx >= 0) a[na++] = sv[s][idx & 3]; else { a[na++] = sv[s][0]; a[na++] = sv[s][1]; }   /* no index = full 16-byte handle (2 slots) */
            } else if (!strncmp(t, "f:", 2)) {     /* float argument, e.g. "f:1.0" (stamina fraction) */
                float fl = (float)atof(t + 2); uint32_t u; memcpy(&u, &fl, 4); a[na++] = u;
            } else if (!strncmp(t, "*u32:", 5)) {   /* read a u32 from game memory (base-relative offset), e.g. a handle */
                uint32_t v = 0;
                if (rpc_read(pid, p->base + parse_hex_u64(t + 5), &v, 4) != 0) { mods_log("  x reading %s failed", t); return -1; }
                a[na++] = v;
            } else if (!strncmp(t, "*u64:", 5)) {   /* read a pointer from game memory (base-relative offset), e.g. the player ped; must not be null */
                uint64_t v = 0;
                if (rpc_read(pid, p->base + parse_hex_u64(t + 5), &v, 8) != 0) { mods_log("  x reading %s failed", t); return -1; }
                if (!v) { mods_log("  - nothing there yet (not in story mode?)"); return -1; }
                a[na++] = v;
            } else a[na++] = parse_hex_u64(t);
        }
        uint64_t out[4] = {0};
        if (st->cfunc) {   /* ordinary function: needs the spawner card's call stub */
            Mod *sm = NULL;
            for (int q = 0; q < g_nmods; q++) if (g_mods[q].pack == p && g_mods[q].type == MT_VSPAWN) sm = &g_mods[q];
            if (!sm || na > 8) { mods_log("  x this step needs the call stub (vehicle spawner definitions)"); return -1; }
            if (vs_ensure_thunk(sm, pid) != 0 || vs_call(sm, pid, st->fn, a, na, out) != 0) return -1;
        } else {
        if (st->script && nc_ensure_script_hook(p, pid) != 0) return -1;
        if (nc_call(p, pid, st->fn, a, na, st->ok0 && st->nret < 1 ? 1 : st->nret, out, st->script ? 5 : 1, 0) != 0) return -1;
        }
        if (st->ok0 && (uint32_t)out[0] != 0) { mods_log("  x the call returned 0x%08X", (unsigned)(uint32_t)out[0]); return -1; }
        if (st->save && ns < 8) { sn[ns] = st->save; memcpy(sv[ns], out, sizeof out); ns++; }
        if (st->needs && !out[0] && !out[1]) { mods_log("  - nothing to apply (%s is empty)", st->save ? st->save : "result"); return 0; }
    }
    return 0;
}

/* ---------- vspawn: vehicle spawner ----------
 * Model loading follows XeMo's Basic Menu (basic-menu-src, src/Engine.cpp: LookupModel, StartSpawn, StepSpawn):
 *   model = archetype map lookup of the 64-bit model hash          (memory reads only)
 *   StreamRequest(&req, &model, StreamCtx, 0, 9, 1, 0, aux)        request the model
 *   wait until (req & 0x3FFF) && StreamReadyA(&req) && StreamReadyB(&req), at most timeout_ms
 *   LastCheatVeh = 0x1FFFF; SpawnVehicle(hash)                     the game's own cheat spawn, next to the player
 *   StreamRelease(&req)                                            on success AND on timeout
 *
 * Why a call stub: the mailbox cave only does fn(ctx), the script-native ABI (one pointer to {args*, ret*, ...}).
 * The five functions above are ordinary SysV functions (up to 8 arguments, two of them on the stack), and the
 * native DB has no usable native for the spawn (its CREATE_VEHICLE needs a script struct handle) or for the
 * release. So one more stub goes into the zero padding at the end of the game code, like the 120Hz stub of the
 * frame-rate card, but generic: the mailbox calls stub(ctx), and the stub calls args[0](args[1] .. args[8]).
 *
 *   53                push rbx
 *   48 89 FB          mov  rbx, rdi          ; ctx
 *   48 8B 03          mov  rax, [rbx]        ; args
 *   FF 70 40          push qword [rax+0x40]  ; 8th argument
 *   FF 70 38          push qword [rax+0x38]  ; 7th argument
 *   48 8B 78 08       mov  rdi, [rax+0x08]
 *   48 8B 70 10       mov  rsi, [rax+0x10]
 *   48 8B 50 18       mov  rdx, [rax+0x18]
 *   48 8B 48 20       mov  rcx, [rax+0x20]
 *   4C 8B 40 28       mov  r8,  [rax+0x28]
 *   4C 8B 48 30       mov  r9,  [rax+0x30]
 *   48 8B 00          mov  rax, [rax]        ; target
 *   FF D0             call rax               ; rsp is 16-byte aligned here (entry +8, three pushes)
 *   48 83 C4 10       add  rsp, 16
 *   48 8B 4B 08       mov  rcx, [rbx+8]      ; ret
 *   48 89 01          mov  [rcx], rax
 *   5B                pop  rbx
 *   C3                ret
 * The stub reads nothing from itself (game code is execute-only). test/thunk_test.c runs these exact bytes.
 *
 * Scratch memory: the request handle must stay at one address from the request to the release (Basic Menu keeps
 * it in a static). It lives in mailbox arg slots 10..15 (mailbox +0x90..+0xBF): stub calls use slots 0..8 only and
 * are sent with keep_tail, and no other card can run while a spawn is in flight (one job at a time, plus vs_active).
 *   +0x00 u16 request handle | +0x08 u32 model | +0x10 aux[16] | +0x20 u64 model hash | +0x28 u32 'VSPN'
 * If a spawn was cut off before its release (tool or connection died), the next spawn finds the marker and
 * releases that request first. A native call from another card in between wipes the slots; then that one request
 * stays loaded until the game restarts. */
#define VS_THUNK_LEN 55
static const unsigned char vs_thunk_code[VS_THUNK_LEN] = {
    0x53, 0x48,0x89,0xFB, 0x48,0x8B,0x03, 0xFF,0x70,0x40, 0xFF,0x70,0x38,
    0x48,0x8B,0x78,0x08, 0x48,0x8B,0x70,0x10, 0x48,0x8B,0x50,0x18, 0x48,0x8B,0x48,0x20,
    0x4C,0x8B,0x40,0x28, 0x4C,0x8B,0x48,0x30, 0x48,0x8B,0x00, 0xFF,0xD0,
    0x48,0x83,0xC4,0x10, 0x48,0x8B,0x4B,0x08, 0x48,0x89,0x01, 0x5B, 0xC3 };
const unsigned char *mods_vs_thunk(int *len) { *len = VS_THUNK_LEN; return vs_thunk_code; }

#define VS_SCRATCH   0x90        /* mailbox offset of the scratch block */
#define VS_SCR_LEN   0x30
#define VS_MAGIC     0x4E505356u /* 'VSPN' */
#define VS_NO_HANDLE 0x1FFFFu
static volatile int vs_active;

static int ranges_overlap(uint64_t a, uint64_t alen, uint64_t b, uint64_t blen) { return a < b + blen && b < a + alen; }

static int vs_parse(Pack *p, Mod *m, JNode *j) {
    if (!p->has_nh) { mods_log("! %s: vspawn needs nativehook in the file", m->name); return 1; }
    static const char *keys[] = { "thunk", "spawn", "request", "ready_a", "ready_b", "release", "stream_ctx", "archetype_map", "last_cheat_vehicle", "player_ped", "cheat_table" };
    uint64_t *dst[] = { &m->vs_thunk, &m->vs_spawn, &m->vs_request, &m->vs_ready_a, &m->vs_ready_b, &m->vs_release, &m->vs_ctx, &m->vs_archetypes, &m->vs_lastveh, &m->vs_player, &m->vs_cheat_table };
    for (int i = 0; i < 11; i++) {
        uint64_t v = parse_hex_u64(json_str(j, keys[i], "0"));
        if (!v) { mods_log("! %s: vspawn needs \"%s\"", m->name, keys[i]); return 1; }
        *dst[i] = p->base + v;
    }
    /* the stub must not sit on the other caves */
    if (ranges_overlap(m->vs_thunk, VS_THUNK_LEN, p->nh_cave, 85) || (p->nh_scave && ranges_overlap(m->vs_thunk, VS_THUNK_LEN, p->nh_scave, 91))) {
        mods_log("! %s: thunk overlaps another cave", m->name); return 1;
    }
    JNode *cc = json_get(j, "cheat_check");
    for (int i = 0; cc && cc->t == J_ARR && i < cc->nk && m->vs_ncheck < 8; i++) {
        int idx = (int)json_num(cc->kids[i], "index", -1); uint64_t fn = parse_hex_u64(json_str(cc->kids[i], "fn", "0"));
        if (idx < 0 || idx > 15 || !fn) return 1;
        m->vs_check[m->vs_ncheck].index = idx; m->vs_check[m->vs_ncheck].fn = p->base + fn; m->vs_ncheck++;
    }
    JNode *pl = json_get(j, "place");   /* optional: move the spawned vehicle to the ground in front of the player */
    if (pl) {
        static const char *pk[] = { "batch", "table", "vehicle_pool", "script_lock", "lock_fn", "unlock_fn", "veh_physics", "veh_physics_sync" };
        uint64_t *pd[] = { &m->pl_batch, &m->pl_table, &m->pl_pool, &m->pl_lock, &m->pl_lockfn, &m->pl_unlockfn, &m->pl_phys, &m->pl_sync };
        for (int i = 0; i < 8; i++) {
            uint64_t v = parse_hex_u64(json_str(pl, pk[i], "0"));
            if (!v) { mods_log("! %s: place needs \"%s\"", m->name, pk[i]); return 1; }
            *pd[i] = p->base + v;
        }
        m->pl_vt_set = parse_hex_u64(json_str(pl, "vt_set_matrix", "0"));
        m->pl_dist = (float)json_num(pl, "distance", 6); m->pl_lift = (float)json_num(pl, "lift", 0.5);
        int blen; mods_vs_batch(&blen);
        if (!m->pl_vt_set || ranges_overlap(m->pl_batch, blen, m->vs_thunk, VS_THUNK_LEN) || ranges_overlap(m->pl_batch, blen, p->nh_cave, 85) ||
            (p->nh_scave && ranges_overlap(m->pl_batch, blen, p->nh_scave, 91))) { mods_log("! %s: bad place block", m->name); return 1; }
    }
    m->vs_timeout = (int)json_num(j, "timeout_ms", 6000);
    if (m->vs_timeout < 500 || m->vs_timeout > 60000) return 1;
    JNode *vl = json_get(j, "vehicles");
    if (!vl || vl->t != J_ARR || !vl->nk) { mods_log("! %s: vspawn needs a vehicles list", m->name); return 1; }
    m->veh = calloc(vl->nk, sizeof(VehModel));
    for (int i = 0; i < vl->nk; i++) {
        VehModel *v = &m->veh[m->nveh];
        v->model = json_str(vl->kids[i], "model", NULL);
        v->display = json_str(vl->kids[i], "display", NULL);
        v->hash = parse_hex_u64(json_str(vl->kids[i], "hash", "0"));
        if (!v->model || !v->hash) { mods_log("! %s: vehicle %d needs model and hash", m->name, i); return 1; }
        m->nveh++;
    }
    m->vs_sel = -1;
    return 0;
}

static void vs_phase(Mod *m, int phase) { m->vs_phase = phase; mods_progress(m); }
static int vs_fail(Mod *m, int result) { m->vs_result = result; mods_progress(m); return -1; }

static int vs_ensure_thunk(Mod *m, uint32_t pid) {
    unsigned char cur[VS_THUNK_LEN];
    if (rpc_read(pid, m->vs_thunk, cur, VS_THUNK_LEN) != 0) { mods_log("  x call stub: area not readable"); return -1; }
    if (!memcmp(cur, vs_thunk_code, VS_THUNK_LEN)) return 0;
    for (int i = 0; i < VS_THUNK_LEN; i++) if (cur[i]) { mods_log("  x call stub: the area is not empty (another patch?) - nothing written"); return -1; }
    if (rpc_write_verified(pid, m->vs_thunk, vs_thunk_code, VS_THUNK_LEN) != 0) { mods_log("  x call stub: writing failed"); return -1; }
    mods_log("  call stub installed (%d bytes)", VS_THUNK_LEN);
    return 0;
}

/* target(a[0] .. a[n-1]) on the pad-read game thread (where Basic Menu runs its spawn), through the stub */
static int vs_call(Mod *m, uint32_t pid, uint64_t target, const uint64_t *a, int n, uint64_t *ret) {
    uint64_t args[9] = { target, 0, 0, 0, 0, 0, 0, 0, 0 }, out[4] = {0};
    for (int i = 0; i < n && i < 8; i++) args[1 + i] = a[i];
    if (nc_call(m->pack, pid, m->vs_thunk, args, 9, 1, out, 1, 1) != 0) return -1;
    if (ret) *ret = out[0];
    return 0;
}

/* Basic Menu LookupModel: 0 = found, 1 = not a model of this game build, -1 = the map cannot be read */
static int vs_lookup(Mod *m, uint32_t pid, uint64_t hash, uint32_t *model) {
    uint64_t map = m->vs_archetypes; uint32_t buckets = 0; unsigned char B[0x58];
    if (rpc_read(pid, map + 4, &buckets, 4) != 0 || !buckets) return -1;
    if (rpc_read(pid, map + 8 + (hash % buckets) * 0x58, B, sizeof B) != 0) return -1;
    uint32_t n, ex, v = 0; uint64_t keys, vals, exl, arr; uint16_t cnt; int found = 0;
    memcpy(&n, B + 4, 4); memcpy(&keys, B + 8, 8); memcpy(&vals, B + 0x18, 8);
    memcpy(&ex, B + 0x24, 4); memcpy(&exl, B + 0x28, 8); memcpy(&arr, B + 0x48, 8); memcpy(&cnt, B + 0x50, 2);
    if (n && n <= 0x10000 && keys && vals) {
        uint64_t *k = malloc(8ull * n); uint32_t *vv = malloc(4ull * n);
        if (k && vv && rpc_read(pid, keys, k, 8 * n) == 0 && rpc_read(pid, vals, vv, 4 * n) == 0)
            for (uint32_t i = 0; i < n && !found; i++) if (k[i] == hash) { v = vv[i]; found = 1; }
        free(k); free(vv);
    }
    if (!found && arr && cnt) {
        unsigned char *e = malloc(16u * cnt);
        if (e && rpc_read(pid, arr, e, 16u * cnt) == 0)
            for (uint32_t i = 0; i < cnt && !found; i++) { uint64_t kk; memcpy(&kk, e + 16 * i, 8); if (kk == hash) { memcpy(&v, e + 16 * i + 8, 4); found = 1; } }
        free(e);
    }
    if (!found) return 1;
    if (ex && ex <= 0x10000 && exl) {   /* excluded entries */
        uint32_t *x = malloc(4ull * ex); int hit = 0;
        if (x && rpc_read(pid, exl, x, 4 * ex) == 0) for (uint32_t i = 0; i < ex; i++) if (((v ^ x[i]) & 0x3FFFFF) == 0) hit = 1;
        free(x);
        if (hit) return 1;
    }
    *model = v;
    return 0;
}

/* release the request in the scratch block (if it holds one) and clear the block. -1 = the release call did not run */
static int vs_release(Mod *m, uint32_t pid, uint64_t scr) {
    unsigned char z[VS_SCR_LEN] = {0}; uint16_t req = 0;
    if (rpc_read(pid, scr, &req, 2) != 0) return -1;
    if (req & 0x3FFF) {
        uint64_t a[1] = { scr };
        if (vs_call(m, pid, m->vs_release, a, 1, NULL) != 0) { mods_log("  x the model request could not be released now; the next spawn releases it"); return -1; }
        mods_log("  model request released");
    }
    return rpc_write_raw(pid, scr, z, sizeof z) != 0 ? -1 : 0;
}

/* ---------- placing a spawned vehicle ----------
 * The game's cheat spawn leaves the vehicle hanging in the air above the player (seen on a console). This moves it
 * to the ground in front of the player, the way Basic Menu v1.1 moves entities (src/Engine.cpp: ResolveVehicle,
 * GetPos, SetPos):
 *   vehicle object = pool base + (handle & 0x1FFFF) * stride, checked by its handle at +0x9C     (memory reads)
 *   position       = floats at +0x70/+0x74/+0x78, x and y relative to 32 m sectors (int16 at +0x7C/+0x7E)
 *   move           = lock(script lock); vtable[0x178](entity, matrix, 1, 1, 0);
 *                    physics = VehPhysics(handle); if (physics) VehPhysicsSync(physics); unlock
 * The lock, the three calls and the unlock have to happen in one game-thread visit, so they go through the batch
 * stub (tools/stub/batch.c): the call table sits in unused bss, the 64-byte matrix in mailbox arg slots 8..15.
 * Runs after the model request was released (it needs those arg slots). If anything does not look as expected,
 * nothing is called and the vehicle simply stays where the game put it. */
#include "stub_batch.h"
const unsigned char *mods_vs_batch(int *len) { *len = (int)sizeof vs_batch_code; return vs_batch_code; }

static int vs_ensure_code(uint32_t pid, uint64_t addr, const unsigned char *code, int len, const char *what) {
    unsigned char cur[2048];
    if (len > (int)sizeof cur || rpc_read(pid, addr, cur, len) != 0) { mods_log("  x %s: area not readable", what); return -1; }
    if (!memcmp(cur, code, len)) return 0;
    for (int i = 0; i < len; i++) if (cur[i]) { mods_log("  x %s: the area is not empty (another patch?) - nothing written", what); return -1; }
    if (rpc_write_verified(pid, addr, code, len) != 0) { mods_log("  x %s: writing failed", what); return -1; }
    mods_log("  %s installed (%d bytes)", what, len);
    return 0;
}

#include "stub_cash.h"
#include "stub_cash_bindings.h"
#define CASH_BINDINGS_CAVE 0x8F69400ULL
const unsigned char *mods_cash_stub(int *len) { *len = (int)sizeof cash_refresh_code; return cash_refresh_code; }

/* Read-only samples around the call, not a claim about the exact instant of
 * emission or whether the HUD consumed an event. Offsets from this eboot's
 * event queue, listener registration and bridge callback disassembly. */
static void cash_event_sample(Pack *p, uint32_t pid, const char *when) {
    unsigned char gate = 0; uint64_t manager = 0, pool = 0; uint32_t routes = 0, used = 0, cap = 0;
    if (rpc_read(pid, p->base + 0xc354f30, &gate, 1) || rpc_read(pid, p->base + 0xdcecd10, &manager, 8) ||
        rpc_read(pid, p->base + 0xc3551f8, &pool, 8)) {
        mods_log("  cash event sample %s: globals unreadable", when); return;
    }
    int route_ok = manager && !rpc_read(pid, manager + 0x4f4 + 0x9a * 0x10, &routes, 4);
    int pool_ok = pool && !rpc_read(pid, pool + 0xc, &cap, 4) && !rpc_read(pid, pool + 0x10, &used, 4);
    mods_log("  cash event sample %s: bridge %u, manager %s, routes %s%u, pool %s%u/%u",
             when, gate, manager ? "present" : "absent", route_ok ? "" : "unavailable/", routes,
             pool_ok ? "" : "unavailable/", used, cap);
}

/* Explicit experimental action; quantity writes never trigger it automatically.
 * All balances are read inside one game-thread visit, using the same helpers as 0x01EDD780.
 * Event only calls the emitter. Run also traverses live listener bindings under
 * the native lock and invokes their normal typed setter callbacks synchronously.
 */
static int cash_redraw(Mod *m, uint32_t pid, int bindings) {
    Pack *p = m->pack;
    if (!p->cash_refresh) { mods_log("  - cash redraw is not configured for this build"); return -1; }
    if (p->verified != 1 || !p->has_nh || !p->nh_shook || !p->nh_scave) {
        mods_log("  - cash redraw skipped (build/script hook not verified)"); return -1;
    }
    static const char *keys[] = { "player", "component", "total", "amount", "emit" };
    uint64_t a[7], out[8] = {0};
    uint64_t caveoff = parse_hex_u64(json_str(p->cash_refresh, "cave", "0"));
    uint64_t cave = p->base + caveoff;
    if (caveoff < 0x8F69400 || caveoff > 0x8F6A180 - sizeof cash_refresh_code) {
        mods_log("  - cash redraw skipped (invalid stub location)"); return -1;
    }
    if (bindings && (sizeof cash_bindings_code > 0x400 ||
        ranges_overlap(p->base + CASH_BINDINGS_CAVE, sizeof cash_bindings_code, cave, sizeof cash_refresh_code))) {
        mods_log("  - cash bindings skipped (invalid code range)"); return -1;
    }
    for (int i = 0; i < 5; i++) {
        uint64_t off = parse_hex_u64(json_str(p->cash_refresh, keys[i], "0"));
        if (!off) { mods_log("  - cash redraw skipped (missing %s)", keys[i]); return -1; }
        a[i] = p->base + off;
    }
    /* Do not share code bytes with any installed hook or spawner stub. */
    if (ranges_overlap(cave, sizeof cash_refresh_code, p->nh_cave, NC_CAVE_LEN) ||
        ranges_overlap(cave, sizeof cash_refresh_code, p->nh_scave, SC_CAVE_LEN) ||
        (bindings && (ranges_overlap(p->base + CASH_BINDINGS_CAVE, sizeof cash_bindings_code, p->nh_cave, NC_CAVE_LEN) ||
                      ranges_overlap(p->base + CASH_BINDINGS_CAVE, sizeof cash_bindings_code, p->nh_scave, SC_CAVE_LEN)))) {
        mods_log("  - cash redraw skipped (stub overlaps hook)"); return -1;
    }
    for (int i = 0; i < g_nmods; i++) {
        Mod *s = &g_mods[i];
        if (s->pack == p && s->type == MT_VSPAWN &&
            (ranges_overlap(cave, sizeof cash_refresh_code, s->vs_thunk, VS_THUNK_LEN) ||
             (s->pl_batch && ranges_overlap(cave, sizeof cash_refresh_code, s->pl_batch, sizeof vs_batch_code)) ||
             (bindings && (ranges_overlap(p->base + CASH_BINDINGS_CAVE, sizeof cash_bindings_code, s->vs_thunk, VS_THUNK_LEN) ||
                           (s->pl_batch && ranges_overlap(p->base + CASH_BINDINGS_CAVE, sizeof cash_bindings_code, s->pl_batch, sizeof vs_batch_code)))))) {
            mods_log("  - cash redraw skipped (stub overlaps spawner)"); return -1;
        }
    }
    /* Install/verify code before making the script entry point reachable. No pad hook needed. */
    a[5] = p->base; a[6] = cave;
    uint64_t entry = bindings ? p->base + CASH_BINDINGS_CAVE : cave;
    cash_event_sample(p, pid, "before");
    if (vs_ensure_code(pid, cave, cash_refresh_code, sizeof cash_refresh_code, "cash refresh stub") != 0 ||
        (bindings && vs_ensure_code(pid, entry, cash_bindings_code, sizeof cash_bindings_code, "cash binding stub") != 0) ||
        nc_ensure_script_hook(p, pid) != 0 || nc_call(p, pid, entry, a, bindings ? 7 : 5, bindings ? 8 : 5, out, 5, 1) != 0) {
        mods_log("  - cash redraw call did not complete"); return -1;
    }
    cash_event_sample(p, pid, "after");
    if (bindings && out[5] == 4) { mods_log("  - cash bindings: property manager absent"); return -1; }
    if (out[0] != 1) { mods_log("  - cash redraw found no player inventory"); return -1; }
    if (bindings) {
        const char *reason = out[5] == 1 ? "dispatched" : out[5] == 2 ? "bridge disabled" :
                             out[5] == 3 ? "property storage inactive" : out[5] == 5 ? "cash listener absent" :
                             out[5] == 6 ? "routing scan limit" : "unknown status";
        mods_log("  cash bindings: %s; listeners %llu; accepted combined=%u wallet=%u stash=%u other=%u",
                 reason, (unsigned long long)out[7], !!(out[6] & 1), !!(out[6] & 2), !!(out[6] & 4), !!(out[6] & 8));
    }
    mods_log("  cash refresh call completed (wallet %lld, stash %lld); HUD redraw unconfirmed",
             (long long)out[2], (long long)out[3]);
    return bindings && (out[5] != 1 || !(out[6] & 2)) ? -1 : 0;
}

static int pl_ok(float v) { return v == v && v > -100000.0f && v < 100000.0f; }
static void pl_pos(const unsigned char *ent, float *x, float *y, float *z) {   /* ent = the first 0xA0 bytes of an entity */
    float fx, fy, fz; int16_t sx, sy;
    memcpy(&fx, ent + 0x70, 4); memcpy(&fy, ent + 0x74, 4); memcpy(&fz, ent + 0x78, 4); memcpy(&sx, ent + 0x7C, 2); memcpy(&sy, ent + 0x7E, 2);
    *x = fx + 32.0f * sx; *y = fy + 32.0f * sy; *z = fz;
}

#include "stub_ped.h"
#include "ped_signatures.h"
const unsigned char *mods_ped_stub(int *len) { *len = (int)sizeof ped_switch_code; return ped_switch_code; }

static int ped_result(Mod *m, const char *text, int ok) {
    snprintf(m->rtext, sizeof m->rtext, "%s", text); m->status = ST_ON;
    mods_log("  %s", text); return ok ? 0 : -1;
}

/* Selection is read-only RPC; generation/identity and component checks are repeated
 * inside the locked script-thread stub before the real reference is constructed. */
static int ped_switch(Mod *m, uint32_t pid, int restore) {
    return ped_switch_target(m, pid, restore, 0);
}

static int ped_switch_target(Mod *m, uint32_t pid, int restore, uint64_t selected) {
    Pack *p = m->pack;
    if (p->verified != 1 || !p->has_nh || !p->nh_shook || !p->nh_scave)
        return ped_result(m, "Build not verified", 0);
    unsigned char sig[24];
    for (unsigned i = 0; i < sizeof ped_signatures / sizeof ped_signatures[0]; i++) {
        if (rpc_read(pid, p->base + ped_signatures[i].off, sig, sizeof sig) || memcmp(sig, ped_signatures[i].bytes, sizeof sig)) {
            mods_log("  x ped helper signature differs at module offset %llX", (unsigned long long)ped_signatures[i].off);
            return ped_result(m, "Ped build check failed", 0);
        }
    }
    uint64_t player = 0, pool = 0, objects = 0, controls = 0; uint32_t h[2], mask = 0, component_id = 0, ph = 0;
    unsigned char P[0xa0], E[0xa0];
    if (rpc_read(pid, p->base + PED_PLAYER, &player, 8) || !player || rpc_read(pid, player, P, sizeof P))
        return ped_result(m, "No player in story mode", 0);
    memcpy(&component_id, P + 0x9c, 4);
    if (rpc_read(pid, p->base + PED_POOL, &pool, 8) || !pool || rpc_read(pid, pool, &objects, 8) ||
        rpc_read(pid, pool + 8, h, 8) || rpc_read(pid, pool + 0x20, &controls, 8) || rpc_read(pid, pool + 0x28, &mask, 4) ||
        !objects || !controls || !mask || h[0] < sizeof E || h[0] > 0x10000 || !h[1] || h[1] > PED_MAX_CAP ||
        (component_id & 0x1ffff) >= h[1] || (component_id & 0x3e0000) != 0x60000 ||
        objects + (uint64_t)(component_id & 0x1ffff) * h[0] != player || P[0x30] != 3)
        return ped_result(m, "Ped pool invalid", 0);
    uint32_t player_state = 0;
    if (rpc_read(pid, controls + (uint64_t)(component_id & 0x1ffff) * 4, &player_state, 4) || (~player_state & mask))
        return ped_result(m, "Current ped slot inactive", 0);
    ph = (player_state & 0x7fe0000) | (component_id & 0x1ffff);
    mods_log("  ped pool: capacity %u, stride %X, active mask %X; player component %X, pool handle %X", h[1], h[0], mask, component_id, ph);

    struct { uint64_t ptr; uint32_t handle; float distance; } pick[8]; int npick = 0;
    if (restore) {
        if (p->ped_pid != pid || !p->ped_original)
            return ped_result(m, "No original character saved", 0);
        if (player == p->ped_original && ph == p->ped_original_handle)
            return ped_result(m, "Already original character", 1);
        pick[0].ptr = p->ped_original; pick[0].handle = p->ped_original_handle; pick[0].distance = 0; npick = 1;
    } else if (selected) {
        if (selected < objects || (selected - objects) % h[0] || (selected - objects) / h[0] >= h[1])
            return ped_result(m, "Created ped not in pool", 0);
        uint32_t slot = (uint32_t)((selected - objects) / h[0]), state = 0;
        if (rpc_read(pid, controls + slot * 4, &state, 4) || (~state & mask))
            return ped_result(m, "Created ped inactive", 0);
        pick[0].ptr = selected; pick[0].handle = (state & 0x7fe0000) | slot;
        pick[0].distance = 0; npick = 1;
    } else {
        float px, py, pz; pl_pos(P, &px, &py, &pz);
        if (!pl_ok(px) || !pl_ok(py) || !pl_ok(pz)) return ped_result(m, "Player position invalid", 0);
        uint32_t *state = malloc((size_t)h[1] * 4);
        if (!state || rpc_read(pid, controls, state, h[1] * 4)) { free(state); return ped_result(m, "Ped pool unreadable", 0); }
        unsigned active = 0, unreadable = 0, wrong_type = 0, wrong_id = 0, bad_pos = 0, outside = 0, in_range = 0;
        for (unsigned i = 0; i < h[1]; i++) {
            uint64_t ptr = objects + (uint64_t)i * h[0]; uint32_t id = 0;
            if (ptr == player || (~state[i] & mask)) continue;
            active++;
            if (rpc_read(pid, ptr, E, sizeof E)) { unreadable++; continue; }
            memcpy(&id, E + 0x9c, 4);
            if (E[0x30] != 3) { wrong_type++; continue; }
            if ((id & 0x1ffff) != i || (id & 0x3e0000) != 0x60000) { wrong_id++; continue; }
            /* Pool generation is independent of the component ID above. */
            uint32_t handle = (state[i] & 0x7fe0000) | i;
            float x, y, z; pl_pos(E, &x, &y, &z);
            if (!pl_ok(x) || !pl_ok(y) || !pl_ok(z)) { bad_pos++; continue; }
            float dx = x - px, dy = y - py, dz = z - pz, d = dx * dx + dy * dy + dz * dz;
            if (!(d <= 900.0f)) { outside++; continue; }
            in_range++;
            int k = npick;
            if (k == 8) { if (d >= pick[7].distance) continue; k = 7; } else npick++;
            while (k > 0 && d < pick[k - 1].distance) { pick[k] = pick[k - 1]; k--; }
            pick[k].ptr = ptr; pick[k].handle = handle; pick[k].distance = d;
        }
        free(state);
        mods_log("  ped scan: %u active others, %u unreadable, %u wrong type, %u bad component IDs, %u bad positions, %u outside 30m, %u nearby", active, unreadable, wrong_type, wrong_id, bad_pos, outside, in_range);
        mods_log("  player position: %.2f %.2f %.2f; selected %d candidates", px, py, pz, npick);
        if (!npick) return ped_result(m, "No nearby ped within 30 m", 0);
    }
    uint64_t cave = p->base + PED_CAVE;
    if (sizeof ped_switch_code > PED_CAVE_LIMIT - PED_CAVE ||
        ranges_overlap(cave, sizeof ped_switch_code, p->nh_cave, NC_CAVE_LEN) ||
        ranges_overlap(cave, sizeof ped_switch_code, p->nh_scave, SC_CAVE_LEN)) return ped_result(m, "Ped stub area invalid", 0);
    if (p->cash_refresh && ranges_overlap(cave, sizeof ped_switch_code,
        p->base + parse_hex_u64(json_str(p->cash_refresh, "cave", "0")), sizeof cash_refresh_code))
        return ped_result(m, "Ped/cash stub overlap", 0);
    for (int i = 0; i < g_nmods; i++) {
        Mod *s = &g_mods[i];
        if (s->pack == p && s->type == MT_VSPAWN &&
            (ranges_overlap(cave, sizeof ped_switch_code, s->vs_thunk, VS_THUNK_LEN) ||
             (s->pl_batch && ranges_overlap(cave, sizeof ped_switch_code, s->pl_batch, sizeof vs_batch_code))))
            return ped_result(m, "Ped/spawner stub overlap", 0);
    }
    if (vs_ensure_code(pid, cave, ped_switch_code, sizeof ped_switch_code, "ped switch stub") || nc_ensure_script_hook(p, pid))
        return ped_result(m, "Ped hook not installed", 0);
    for (int i = 0; i < npick; i++) {
        uint64_t a[4] = {p->base, pick[i].handle, player, pick[i].ptr}, out[8] = {0};
        mods_log("  ped target handle %X (%s), flags 0 0 0", pick[i].handle, restore ? "original" : "nearby");
        /* Remember before dispatch too: an uncertain timeout can complete later.
         * A rejected attempt leaves restore reporting "Already original". */
        if (!restore && (!p->ped_original || p->ped_pid != pid)) {
            p->ped_original = player; p->ped_original_handle = ph; p->ped_pid = pid;
        }
        if (nc_call(p, pid, cave, a, 4, 6, out, 5, 1)) return ped_result(m, "Ped call did not complete", 0);
        if (out[0] == PED_SWITCH_OK && out[1] == player && out[2] == pick[i].ptr && out[3] == ph && out[4] == pick[i].handle) {
            uint64_t actual = 0;
            if (rpc_read(pid, p->base + PED_PLAYER, &actual, 8) || actual != pick[i].ptr)
                return ped_result(m, "Player change unconfirmed", 0);
            return ped_result(m, restore ? "Original character restored" : "Player changed", 1);
        }
        mods_log("  ped refused: status %llu, detail %llu", (unsigned long long)out[0], (unsigned long long)out[5]);
        if (out[0] == PED_COMPONENTS || out[0] == PED_STALE || out[0] == PED_IN_VEHICLE) continue;
        return ped_result(m, out[0] == PED_REJECTED ? "Switch rejected by game" : "Ped validation failed", 0);
    }
    return ped_result(m, restore ? "Original unavailable/on vehicle" : "No compatible on-foot ped", 0);
}

/* 0 = moved, 1 = left where it is (logged why), -1 = the call did not run */
static int vs_place(Mod *m, uint32_t pid, uint64_t ped, uint32_t vh) {
    Pack *p = m->pack;
    if (!m->pl_batch) return 1;
    uint64_t pool = 0, pbase = 0; uint32_t hdr[2] = {0}; unsigned char E[0xA0], P[0xA0];
    if (rpc_read(pid, m->pl_pool, &pool, 8) != 0 || !pool || rpc_read(pid, pool, &pbase, 8) != 0 || rpc_read(pid, pool + 8, hdr, 8) != 0) { mods_log("  - not moved: vehicle pool not readable"); return 1; }
    uint32_t stride = hdr[0], cap = hdr[1], slot = vh & 0x1FFFF, h2 = 0;
    if (!pbase || !stride || stride > 0x10000 || slot >= cap) { mods_log("  - not moved: vehicle handle outside the pool"); return 1; }
    uint64_t veh = pbase + (uint64_t)slot * stride, vt = 0, setfn = 0;
    if (rpc_read(pid, veh, E, sizeof E) != 0) { mods_log("  - not moved: vehicle object not readable"); return 1; }
    memcpy(&h2, E + 0x9C, 4); memcpy(&vt, E, 8);
    if (h2 != vh) { mods_log("  - not moved: the pool slot does not hold this vehicle"); return 1; }
    int ncalls = E[0x30] == 2 ? 3 : 1;   /* Basic Menu syncs the vehicle physics only for entity type 2 */
    if (vt < p->base || vt >= p->nh_mb || rpc_read(pid, vt + m->pl_vt_set, &setfn, 8) != 0 || setfn < p->base + 0x1000 || setfn >= p->nh_cave) { mods_log("  - not moved: unexpected vehicle function table"); return 1; }
    if (rpc_read(pid, ped, P, sizeof P) != 0) { mods_log("  - not moved: player not readable"); return 1; }

    float px, py, pz, vx, vy, vz, fwd[3], M[16];
    pl_pos(P, &px, &py, &pz); pl_pos(E, &vx, &vy, &vz); memcpy(fwd, P + 0x50, 12); memcpy(M, E + 0x40, 64);
    float len2 = fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2];
    if (!pl_ok(px) || !pl_ok(py) || !pl_ok(pz) || !pl_ok(vx) || !pl_ok(vy) || !pl_ok(vz) || !(len2 > 0.5f && len2 < 1.5f)) { mods_log("  - not moved: positions do not look right"); return 1; }
    float tx = px + m->pl_dist * fwd[0], ty = py + m->pl_dist * fwd[1], tz = pz + m->pl_lift;
    int sx = (int)(tx / 32.0f), sy = (int)(ty / 32.0f); int16_t s16[2] = { (int16_t)sx, (int16_t)sy };
    M[12] = tx - 32.0f * sx; M[13] = ty - 32.0f * sy; M[14] = tz; memcpy(&M[15], s16, 4);
    mods_log("  vehicle is at %.1f %.1f %.1f, you are at %.1f %.1f %.1f", vx, vy, vz, px, py, pz);

    if (vs_ensure_code(pid, m->pl_batch, vs_batch_code, (int)sizeof vs_batch_code, "batch stub") != 0) return 1;
    uint64_t T[21] = { setfn, veh, p->nh_mb + 0x80, 1, 1, 0, 0,           /* set matrix (entity, matrix, 1, 1, 0) */
                       m->pl_phys, vh, 0, 0, 0, 0, 0,                     /* physics = VehPhysics(handle) */
                       m->pl_sync, 0, 0, 0, 0, 0, 3 };                    /* VehPhysicsSync(physics), skipped when null */
    if (rpc_write_verified(pid, m->pl_table, T, sizeof T) != 0) { mods_log("  - not moved: could not write the call table"); return 1; }
    uint64_t a[16] = { m->pl_table, (uint64_t)ncalls, m->pl_lock, m->pl_lockfn, m->pl_unlockfn, 0, 0, 0 }, out[4] = {0};
    memcpy(&a[8], M, 64);
    int cr = nc_call(p, pid, m->pl_batch, a, 16, 2, out, 1, 0);
    /* the matrix sat in the arg slots the model request uses as scratch: clear them, so the next spawn cannot
     * mistake matrix bytes for a leftover request */
    { unsigned char z[VS_SCR_LEN] = {0}; if (rpc_connected()) rpc_write_raw(pid, p->nh_mb + VS_SCRATCH, z, sizeof z); }
    if (cr != 0) return -1;
    Sleep(200);
    if (rpc_read(pid, veh, E, sizeof E) == 0) { pl_pos(E, &vx, &vy, &vz); mods_log("  ✓ moved in front of you: now at %.1f %.1f %.1f (%d calls ran)", vx, vy, vz, (int)out[1]); }
    return 0;
}

/* Steps 1-5 of the model load, shared by the vehicle spawner (sm == m) and the ped card (sm = the spawner card,
 * which holds the streaming addresses; m = the card that shows progress and gets the result).
 * Returns  1 = model loaded      (a request is live: the caller must call vs_finish)
 *          0 = timed out         (m->vs_result set; a request is live: call vs_finish)
 *         -1 = broke off after the request was made (m->vs_result set; call vs_finish)
 *         -2 = stopped before any request was made  (m->vs_result set; nothing to release) */
static int vs_load(Mod *sm, Mod *m, uint32_t pid, uint64_t hash, uint64_t *ped_out, uint32_t *handle_out) {
    Pack *p = sm->pack; uint64_t scr = p->nh_mb + VS_SCRATCH;

    /* 1. the same checks Basic Menu makes before it touches anything: its cheat table entries, and a player ped */
    uint64_t tab[16], ped = 0; uint32_t handle = 0;
    if (rpc_read(pid, sm->vs_cheat_table, tab, sizeof tab) != 0) { mods_log("  x cheat table not readable"); m->vs_result = VS_BUILD_MISMATCH; return -2; }
    for (int i = 0; i < sm->vs_ncheck; i++) if (tab[sm->vs_check[i].index] != sm->vs_check[i].fn) { mods_log("  x cheat table mismatch: not the supported game build"); m->vs_result = VS_BUILD_MISMATCH; return -2; }
    if (rpc_read(pid, sm->vs_player, &ped, 8) != 0 || !ped || rpc_read(pid, ped + 0x9C, &handle, 4) != 0) { mods_log("  - no player yet: load into story mode first"); m->vs_result = VS_NOT_IN_GAME; return -2; }
    *ped_out = ped; *handle_out = handle;

    /* 2. model hash -> model id */
    uint32_t model = 0; int lk = vs_lookup(sm, pid, hash, &model);
    if (!rpc_connected()) { m->vs_result = VS_ERROR; return -2; }
    if (lk != 0) { mods_log(lk > 0 ? "  x the game does not know this model" : "  x model table not readable"); m->vs_result = lk > 0 ? VS_UNKNOWN_MODEL : VS_ERROR; return -2; }

    /* 3. hook + stub, then a request left over from a spawn that was cut off */
    if (nc_ensure_hook(p, pid) != 0 || vs_ensure_thunk(sm, pid) != 0) { m->vs_result = VS_ERROR; return -2; }
    struct { uint64_t req, model; unsigned char aux[16]; uint64_t hash; uint32_t magic, pad; } s;
    if (rpc_read(pid, scr, &s, sizeof s) != 0) { m->vs_result = VS_ERROR; return -2; }
    if (s.magic == VS_MAGIC && (s.req & 0x3FFF)) {
        mods_log("  releasing a request left by an interrupted spawn");
        if (vs_release(sm, pid, scr) != 0) { m->vs_result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR; return -2; }
    }

    /* 4. request the model */
    memset(&s, 0, sizeof s); s.model = model; s.hash = hash; s.magic = VS_MAGIC;
    if (rpc_write_verified(pid, scr, &s, sizeof s) != 0) { mods_log("  x could not prepare the request"); m->vs_result = VS_ERROR; return -2; }
    vs_phase(m, VS_LOADING);
    {
        uint64_t a[8] = { scr, scr + 8, sm->vs_ctx, 0, 9, 1, 0, scr + 0x10 };
        if (vs_call(sm, pid, sm->vs_request, a, 8, NULL) != 0) {
            unsigned char z[VS_SCR_LEN] = {0}; rpc_write_raw(pid, scr, z, sizeof z);   /* the request never ran: nothing to release */
            m->vs_result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR; return -2;
        }
    }

    /* 5. wait until both ready checks pass, or the timeout */
    int loaded = 0, broken = 0; DWORD t0 = GetTickCount();
    for (;;) {
        uint16_t req = 0; uint64_t a[1] = { scr }, ra = 0, rb = 0;
        if (rpc_read(pid, scr, &req, 2) != 0) { broken = 1; break; }
        if (req & 0x3FFF) {
            if (vs_call(sm, pid, sm->vs_ready_a, a, 1, &ra) != 0) { broken = 1; break; }
            if ((ra & 0xFF) && vs_call(sm, pid, sm->vs_ready_b, a, 1, &rb) != 0) { broken = 1; break; }
            if ((ra & 0xFF) && (rb & 0xFF)) { loaded = 1; break; }
        }
        m->vs_ms = GetTickCount() - t0; mods_progress(m);
        if (m->vs_ms >= (unsigned)m->vs_timeout) break;
        Sleep(100);
    }
    m->vs_ms = GetTickCount() - t0;
    if (loaded) return 1;
    if (broken) { m->vs_result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR; return -1; }
    mods_log("  x the model did not load within %d ms", m->vs_timeout);
    m->vs_result = VS_TIMEOUT;
    return 0;
}

/* always release: after a spawn, after a timeout, and after an error if the game still answers */
static void vs_finish(Mod *sm, Mod *m, uint32_t pid) {
    vs_phase(m, VS_RELEASING);
    if (rpc_connected()) vs_release(sm, pid, sm->pack->nh_mb + VS_SCRATCH);
}

static int vs_run(Mod *m, uint32_t pid, int idx) {
    if (idx < 0 || idx >= m->nveh) return -1;
    if (__sync_lock_test_and_set(&vs_active, 1)) { mods_log("  x a spawn is already running"); return vs_fail(m, VS_BUSY); }
    VehModel *vm = &m->veh[idx];
    int rc = -1; uint64_t ped = 0; uint32_t handle = 0, placed_h = VS_NO_HANDLE;
    m->vs_sel = idx; m->vs_result = VS_NONE; m->vs_ms = 0;
    vs_phase(m, VS_PREPARING);
    mods_log("  vehicle: %s", vm->display ? vm->display : vm->model);

    int ld = vs_load(m, m, pid, vm->hash, &ped, &handle);

    /* 6. spawn */
    if (ld == 1) {
        vs_phase(m, VS_SPAWNING);
        uint32_t none = VS_NO_HANDLE, now = VS_NO_HANDLE; uint64_t a[1] = { vm->hash }; int broken = 0;
        if (rpc_write_verified(pid, m->vs_lastveh, &none, 4) != 0) { mods_log("  x could not reset the last cheat vehicle"); broken = 1; }   /* keeps the previous vehicle */
        else if (vs_call(m, pid, m->vs_spawn, a, 1, NULL) != 0) broken = 1;
        else {
            for (int i = 0; i < 6 && now == VS_NO_HANDLE; i++) { if (rpc_read(pid, m->vs_lastveh, &now, 4) != 0) break; if (now == VS_NO_HANDLE) Sleep(100); }
            m->vs_result = now != VS_NO_HANDLE ? VS_OK : VS_OK_UNCONFIRMED;
            mods_log(now != VS_NO_HANDLE ? "  ✓ spawned after %u ms" : "  ? spawn call ran after %u ms, but the game did not record a new vehicle", m->vs_ms);
            rc = 0; placed_h = now;
        }
        if (broken) m->vs_result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR;
    }
    if (ld >= -1) vs_finish(m, m, pid);   /* 7. release */
    /* 8. bring the vehicle down in front of the player (after the release: it uses the same mailbox slots) */
    if (rc == 0 && placed_h != VS_NO_HANDLE && rpc_connected()) {
        int pr = vs_place(m, pid, ped, placed_h);
        if (pr > 0) m->vs_result = VS_OK_FLOATING;
        else if (pr < 0) { mods_log("  - the move call did not run"); m->vs_result = VS_OK_FLOATING; }
    }
    vs_phase(m, VS_IDLE);
    __sync_lock_release(&vs_active);
    return rc;
}

/* ---------- pspawn: model picker and raw creation queue (experimental) ---------- */
static int ps_parse(Pack *p, Mod *m, JNode *j) {
    if (!p->has_nh || !p->nh_shook || !p->nh_scave) { mods_log("! %s: pspawn needs nativehook with script_hook/script_cave", m->name); return 1; }
    m->vs_timeout = (int)json_num(j, "timeout_ms", 6000);
    if (m->vs_timeout < 500 || m->vs_timeout > 60000) return 1;
    JNode *vl = json_get(j, "peds");
    if (!vl || vl->t != J_ARR || !vl->nk) { mods_log("! %s: pspawn needs a peds list", m->name); return 1; }
    m->veh = calloc(vl->nk, sizeof(VehModel));
    for (int i = 0; i < vl->nk; i++) {
        VehModel *v = &m->veh[m->nveh];
        v->model = json_str(vl->kids[i], "model", NULL);
        v->display = json_str(vl->kids[i], "display", NULL);
        v->group = json_str(vl->kids[i], "group", NULL);
        v->hash = parse_hex_u64(json_str(vl->kids[i], "hash", "0"));
        if (!v->model || !v->hash) { mods_log("! %s: ped %d needs model and hash", m->name, i); return 1; }
        m->nveh++;
    }
    m->vs_sel = -1;
    return 0;
}

#include "stub_ped_create.h"
#include "ped_create.h"
#include "ped_create_signatures.h"

static void pc_u32(unsigned char *b, unsigned off, uint32_t x) { memcpy(b + off, &x, 4); }
static void pc_u64(unsigned char *b, unsigned off, uint64_t x) { memcpy(b + off, &x, 8); }
/* All ordinary C calls for creation use the existing SysV thunk on the script
 * entry, preserving the model request in mailbox slots 10..15. */
static int pc_cfunc(Mod *sm, uint32_t pid, uint64_t fn, uint64_t x, uint64_t y, uint64_t *out) {
    uint64_t a[9] = {fn, x, y};
    return nc_call(sm->pack, pid, sm->vs_thunk, a, 9, 1, out, 5, 1);
}

static int ps_run(Mod *m, uint32_t pid, int idx, int opts) {
    Pack *p = m->pack; Mod *sm = NULL;
    if (idx < 0 || idx >= m->nveh || opts != 1) return -1;
    m->vs_sel = idx; m->vs_ms = 0;
    if (p->verified != 1) return vs_fail(m, VS_BUILD_MISMATCH);
    /* Validate both creation and the proven swap before any game call. */
    unsigned char sig[24];
    for (unsigned i = 0; i < sizeof ped_create_signatures / sizeof ped_create_signatures[0]; i++)
        if (rpc_read(pid, p->base + ped_create_signatures[i].off, sig, 24) || memcmp(sig, ped_create_signatures[i].bytes, 24)) {
            mods_log("  x ped creation helper signature differs"); return vs_fail(m, VS_BUILD_MISMATCH);
        }
    for (unsigned i = 0; i < sizeof ped_signatures / sizeof ped_signatures[0]; i++)
        if (rpc_read(pid, p->base + ped_signatures[i].off, sig, 24) || memcmp(sig, ped_signatures[i].bytes, 24))
            return vs_fail(m, VS_BUILD_MISMATCH);
    for (int q = 0; q < g_nmods; q++) if (g_mods[q].pack == p && g_mods[q].type == MT_VSPAWN) sm = &g_mods[q];
    if (!sm) return vs_fail(m, VS_ERROR);
    if (__sync_lock_test_and_set(&vs_active, 1)) return vs_fail(m, VS_BUSY);
    int rc = -1, ld = -2, uncertain = 0; uint64_t ped = 0, block = 0, out[8] = {0}; uint32_t handle = 0;
    VehModel *vm = &m->veh[idx]; m->vs_sel = idx; m->vs_result = VS_NONE; m->vs_ms = 0;
    vs_phase(m, VS_PREPARING);
    mods_log("  model: %s; spawn and become (raw creation queue)", vm->display ? vm->display : vm->model);
    uint64_t cave = p->base + PC_CAVE;
    if (sizeof ped_create_code > PC_LIMIT - PC_CAVE ||
        ranges_overlap(cave, sizeof ped_create_code, sm->vs_thunk, VS_THUNK_LEN) ||
        ranges_overlap(cave, sizeof ped_create_code, sm->pl_batch, sizeof vs_batch_code) ||
        ranges_overlap(cave, sizeof ped_create_code, p->nh_cave, NC_CAVE_LEN) ||
        ranges_overlap(cave, sizeof ped_create_code, p->nh_scave, SC_CAVE_LEN) ||
        ranges_overlap(cave, sizeof ped_create_code, p->base + PED_CAVE, sizeof ped_switch_code) ||
        (p->cash_refresh && ranges_overlap(cave, sizeof ped_create_code,
          p->base + parse_hex_u64(json_str(p->cash_refresh, "cave", "0")), sizeof cash_refresh_code))) goto done;
    ld = vs_load(sm, m, pid, vm->hash, &ped, &handle);
    if (ld != 1) goto done;
    if (vs_ensure_code(pid, cave, ped_create_code, sizeof ped_create_code, "ped creation adapter") || nc_ensure_script_hook(p, pid)) goto done;
    unsigned char player[0xa0], b[PC_SIZE] = {0}; float x, y, z, fwd[3];
    uint64_t current = 0;
    if (rpc_read(pid, p->base + PED_PLAYER, &current, 8) || current != ped ||
        rpc_read(pid, ped, player, sizeof player)) {
        mods_log("  x player changed while loading the model"); goto done;
    }
    pl_pos(player, &x, &y, &z); memcpy(fwd, player + 0x50, 12);
    float len2 = fwd[0]*fwd[0] + fwd[1]*fwd[1] + fwd[2]*fwd[2];
    if (!pl_ok(x) || !pl_ok(y) || !pl_ok(z) || !(len2 > 0.5f && len2 < 1.5f)) {
        mods_log("  x player position/orientation invalid"); goto done;
    }
    uint64_t encoded_model = 0;
    if (rpc_read(pid, p->nh_mb + VS_SCRATCH + 8, &encoded_model, 8)) goto done;
    if (pc_cfunc(sm, pid, p->base + PC_ALLOC, PC_SIZE, 16, &block) || !block) goto done;
    pc_u64(b, 0, p->base); pc_u32(b, 20, 1); pc_u64(b, 32, block);
    unsigned char *d = b + PC_DESC;
    d[0] = 1; pc_u32(d, 4, 7); d[8] = 6; pc_u32(d, 12, (uint32_t)encoded_model);
    memcpy(d + 0x10, player + 0x40, 48);
    float pos[4] = {x + 1.5f*fwd[0], y + 1.5f*fwd[1], z + 0.15f, 0}; memcpy(d + 0x40, pos, 16);
    d[0x61]=d[0x62]=d[0x63]=d[0x64]=d[0x6d]=d[0x73]=1;
    pc_u64(d, 0x78, 0xdffffffffULL); pc_u64(d, 0xa4, 0x10);
    pc_u32(d, 0x10c, 0x1ffff); pc_u64(d, 0x128, 0xffffffff0001ffffULL);
    memcpy(d + 0x15c, ped_create_tail, 16);
    /* First closure captures the exact entity delivered by the engine. Copy and
     * destructor callbacks retain/release this heap block. Other callbacks are
     * empty except an unconditional ready predicate; no VM result is fabricated. */
    unsigned char *cb = b + PC_CALLBACKS;
    pc_u64(cb, 0, block + 32); pc_u64(cb, 8, cave + PC_CREATED);
    pc_u64(cb, 16, cave + PC_COPY); pc_u64(cb, 24, cave + PC_DROP);
    pc_u64(cb, 0x48, cave + PC_READY);
    if (rpc_write_verified(pid, block, b, sizeof b)) {
        pc_cfunc(sm, pid, p->base + PC_FREE, block, 0, out); block = 0; goto done;
    }
    uint64_t a[3] = {p->base, 0, block};
    vs_phase(m, VS_SPAWNING);
    if (nc_call(p, pid, cave, a, 3, 1, out, 5, 1)) { uncertain = 1; goto done; }
    if ((uint32_t)out[0] == 0xffffffff) { mods_log("  x creation queue rejected the model"); goto done; }
    mods_log("  ped creation queued; waiting for the engine's entity callback");
    DWORD t0 = GetTickCount(); uint32_t status = 0; uint64_t target = 0;
    for (;;) {
        unsigned char result[32];
        if (rpc_read(pid, block, result, sizeof result)) goto done;
        memcpy(&status, result + 16, 4); memcpy(&target, result + 8, 8);
        if (status) break;
        if (GetTickCount() - t0 >= 10000) break;
        Sleep(100);
    }
    if (status != 1 || !target) {
        mods_log("  x creation not confirmed within 10 s; a pending job may still complete later");
        m->vs_result = VS_OK_UNCONFIRMED; goto done;
    }
    mods_log("  ped creation callback received; validating the new character");
    if (ped_switch_target(m, pid, 0, target)) {
        mods_log("  x ped was created, but character switch was refused"); m->vs_result = VS_OK_UNCONFIRMED; goto done;
    }
    m->vs_result = VS_OK; rc = 0;
    mods_log("  selected model created and current player verified");
done:
    if (block && !uncertain && rpc_connected()) {
        uint64_t a[3] = {p->base, 1, block};
        if (nc_call(p, pid, cave, a, 3, 1, out, 5, 1)) mods_log("  ped job host reference retained after uncertain cleanup");
    }
    if (uncertain) mods_log("  ped creation call uncertain; result storage retained for a possible late callback");
    if (ld >= -1) vs_finish(sm, m, pid);
    if (m->vs_result == VS_NONE) m->vs_result = rpc_connected() ? VS_ERROR : VS_NOT_PICKED_UP;
    vs_phase(m, VS_IDLE); __sync_lock_release(&vs_active); return rc;
}

#include "wanted_clear.h"
#include "wanted_clear_signatures.h"
#include "stub_wanted_clear.h"
#include "wanted_six.h"
#include "wanted_six_signatures.h"
#include "stub_wanted_six.h"

static int wanted_six(Mod *m, uint32_t pid) {
    Pack *p=m->pack;
    if (p->verified!=1 || !p->has_nh || !p->nh_shook || !p->nh_scave) return -1;
    unsigned char signature[24];
    for (unsigned index=0; index<sizeof wanted_six_signatures/sizeof wanted_six_signatures[0]; index++) {
        if (rpc_read(pid,p->base+wanted_six_signatures[index].off,signature,sizeof signature) ||
            memcmp(signature,wanted_six_signatures[index].bytes,sizeof signature)) {
            mods_log("  x six stars: helper signature mismatch"); return -1;
        }
    }
    uint64_t player=0,cave=p->base+WS_CAVE;
    if (rpc_read(pid,p->base+WS_PLAYER,&player,8) || !player) {
        mods_log("  x six stars: no player in story mode"); return -1;
    }
    if (sizeof wanted_six_code>WS_LIMIT-WS_CAVE ||
        ranges_overlap(cave,sizeof wanted_six_code,p->nh_cave,NC_CAVE_LEN) ||
        ranges_overlap(cave,sizeof wanted_six_code,p->nh_scave,SC_CAVE_LEN) ||
        ranges_overlap(cave,sizeof wanted_six_code,p->base+PED_CAVE,sizeof ped_switch_code) ||
        ranges_overlap(cave,sizeof wanted_six_code,p->base+PC_CAVE,sizeof ped_create_code) ||
        ranges_overlap(cave,sizeof wanted_six_code,p->base+WC_CAVE,sizeof wanted_clear_code) ||
        ranges_overlap(cave,sizeof wanted_six_code,p->base+0x8F6A180,0x480) ||
        ranges_overlap(cave,sizeof wanted_six_code,p->base+CASH_BINDINGS_CAVE,sizeof cash_bindings_code) ||
        (p->cash_refresh && ranges_overlap(cave,sizeof wanted_six_code,
            p->base+parse_hex_u64(json_str(p->cash_refresh,"cave","0")),sizeof cash_refresh_code))) return -1;
    for (int index=0; index<g_nmods; index++) {
        Mod *other=&g_mods[index];
        if (other->pack==p && other->type==MT_VSPAWN &&
            (ranges_overlap(cave,sizeof wanted_six_code,other->vs_thunk,VS_THUNK_LEN) ||
             (other->pl_batch && ranges_overlap(cave,sizeof wanted_six_code,other->pl_batch,sizeof vs_batch_code)))) return -1;
    }
    uint64_t args[2]={p->base,player},out[8]={0};
    if (vs_ensure_code(pid,cave,wanted_six_code,sizeof wanted_six_code,"six-star stub") ||
        nc_ensure_script_hook(p,pid) || nc_call(p,pid,cave,args,2,8,out,5,1)) {
        snprintf(m->rtext,sizeof m->rtext,"Six stars unconfirmed");
        mods_log("  x six stars: script call unconfirmed"); return -1;
    }
    mods_log("  six stars: status %llu, threshold %llu, point ceiling %llu, max level %llu",
        (unsigned long long)out[0],(unsigned long long)out[1],(unsigned long long)out[2],(unsigned long long)out[7]);
    if (out[0]!=WS_SUBMITTED || !out[1] || out[2]<out[1] || out[7]<6 || out[5]!=player || !out[6]) {
        snprintf(m->rtext,sizeof m->rtext,"Six stars not verified"); return -1;
    }
    DWORD started=GetTickCount();
    do {
        uint64_t actual=0,owner=0; uint32_t wanted[2]={0},cap=0;
        if (rpc_read(pid,p->base+WS_PLAYER,&actual,8) || actual!=player ||
            rpc_read(pid,out[6]+8,&owner,8) || (owner&~15ULL)!=player ||
            rpc_read(pid,out[6]+0x5ef8,wanted,sizeof wanted) ||
            rpc_read(pid,p->base+WS_ACTIVE_CAP,&cap,4)) break;
        if (wanted[1]==6 && wanted[0]>=out[1] && cap>=out[1]) {
            snprintf(m->rtext,sizeof m->rtext,"6 stars verified"); m->status=ST_ON;
            mods_log("  six stars verified: %u stars, %u points; point ceiling %u",wanted[1],wanted[0],cap);
            return 0;
        }
        Sleep(25);
    } while (GetTickCount()-started<2000);
    snprintf(m->rtext,sizeof m->rtext,"Six stars unconfirmed");
    mods_log("  x six stars: engine did not reach six stars within readback window"); return -1;
}

static int wanted_clear(Mod *m, uint32_t pid) {
    Pack *p = m->pack;
    if (p->verified != 1 || !p->has_nh || !p->nh_shook || !p->nh_scave) {
        mods_log("  x wanted clear: build/script entry not verified"); return -1;
    }
    unsigned char sig[24];
    for (unsigned i = 0; i < sizeof wanted_clear_signatures / sizeof wanted_clear_signatures[0]; i++)
        if (rpc_read(pid, p->base + wanted_clear_signatures[i].off, sig, 24) ||
            memcmp(sig, wanted_clear_signatures[i].bytes, 24)) {
            mods_log("  x wanted clear: helper signature differs at %llX", (unsigned long long)wanted_clear_signatures[i].off); return -1;
        }
    uint64_t player = 0, cave = p->base + WC_CAVE;
    unsigned char ent[0xa0]; uint32_t id = 0;
    if (rpc_read(pid, p->base + WC_PLAYER, &player, 8) || !player || rpc_read(pid, player, ent, sizeof ent)) {
        mods_log("  x wanted clear: no player in story mode"); return -1;
    }
    memcpy(&id, ent + 0x9c, 4);
    if (ent[0x30] != 3 || (id & 0x3e0000) != 0x60000 || (id & 0x1ffff) == 0x1ffff) {
        mods_log("  x wanted clear: invalid player identity"); return -1;
    }
    /* Pool generations differ from the typed component ID at ped+0x9c.
     * The recognition map keeps all upper control bits (0xfffe0000),
     * unlike the 0x07fe0000 native handle used by ped switching. */
    uint64_t pool=0, objects=0, controls=0; uint32_t h[2], mask=0, state=0;
    uint32_t slot=id&0x1ffff;
    if (rpc_read(pid,p->base+WC_POOL,&pool,8) || !pool ||
        rpc_read(pid,pool,&objects,8) || rpc_read(pid,pool+8,h,8) ||
        rpc_read(pid,pool+0x20,&controls,8) || rpc_read(pid,pool+0x28,&mask,4) ||
        !objects || !controls || !mask || h[0]<sizeof ent || h[0]>0x10000 ||
        !h[1] || h[1]>PED_MAX_CAP || slot>=h[1] || objects+(uint64_t)slot*h[0]!=player ||
        rpc_read(pid,controls+(uint64_t)slot*4,&state,4) || (~state&mask)) {
        mods_log("  x wanted clear: player pool invalid"); return -1;
    }
    uint32_t handle=(state&0xfffe0000)|slot;
    if (sizeof wanted_clear_code > WC_LIMIT - WC_CAVE ||
        ranges_overlap(cave, sizeof wanted_clear_code, p->nh_cave, NC_CAVE_LEN) ||
        ranges_overlap(cave, sizeof wanted_clear_code, p->nh_scave, SC_CAVE_LEN) ||
        ranges_overlap(cave, sizeof wanted_clear_code, p->base + PED_CAVE, sizeof ped_switch_code) ||
        ranges_overlap(cave, sizeof wanted_clear_code, p->base + PC_CAVE, sizeof ped_create_code) ||
        ranges_overlap(cave, sizeof wanted_clear_code, p->base + CASH_BINDINGS_CAVE, sizeof cash_bindings_code) ||
        (p->cash_refresh && ranges_overlap(cave, sizeof wanted_clear_code,
          p->base + parse_hex_u64(json_str(p->cash_refresh, "cave", "0")), sizeof cash_refresh_code))) {
        mods_log("  x wanted clear: code range overlaps another feature"); return -1;
    }
    for (int i = 0; i < g_nmods; i++) {
        Mod *s = &g_mods[i];
        if (s->pack == p && s->type == MT_VSPAWN &&
            (ranges_overlap(cave, sizeof wanted_clear_code, s->vs_thunk, VS_THUNK_LEN) ||
             (s->pl_batch && ranges_overlap(cave, sizeof wanted_clear_code, s->pl_batch, sizeof vs_batch_code)))) return -1;
    }
    uint64_t a[3] = {p->base, player, handle}, out[8] = {0};
    if (vs_ensure_code(pid, cave, wanted_clear_code, sizeof wanted_clear_code, "wanted clear stub") ||
        nc_ensure_script_hook(p, pid) || nc_call(p, pid, cave, a, 3, 8, out, 5, 1)) {
        mods_log("  x wanted clear: script call did not complete; reset unconfirmed"); return -1;
    }
    if (out[0]!=WC_OK && out[0]!=WC_UNCONFIRMED) {
        mods_log("  x wanted clear: reset not verified (status %llu)",(unsigned long long)out[0]); return -1;
    }
    mods_log("  wanted reset: stars %llu -> %llu, points %llu -> %llu; stored search records remaining %llu/3",
             (unsigned long long)out[1], (unsigned long long)out[3], (unsigned long long)out[2],
             (unsigned long long)out[4], (unsigned long long)(out[5]&0xff));
    mods_log("  tracked recognition associations: %s", (out[5]>>8) ? "still present" : "none reported");
    if (out[0] != WC_OK || out[3] || out[4] || out[5] || !out[6] || out[7] != player) {
        mods_log("  x wanted clear: reset not verified (status %llu)", (unsigned long long)out[0]); return -1;
    }
    /* Do not equate empty incident handles with forgotten appearance. The
     * appearance consumers test two profile-valid bytes per region and report
     * counts in three separate banks. These are read-only RPC checks. */
    unsigned flags=0, reports=0; unsigned char rec[0xe0], count;
    for (unsigned i=0; i<3; i++) {
        uint32_t incident=0;
        if (rpc_read(pid,out[6]+0x56c0+i*0x1e0,rec,sizeof rec) ||
            rpc_read(pid,out[6]+0x5f81+i*0x2290,&count,1)) {
            mods_log("  x wanted clear: recognition readback unreadable"); return -1;
        }
        memcpy(&incident,rec,4);
        if (incident!=0x1ffff) { mods_log("  x wanted clear: search record changed during readback"); return -1; }
        flags+=(rec[0x7e]!=0)+(rec[0xde]!=0); reports+=count;
    }
    mods_log("  local appearance flags remaining %u/6; witness reports %u",flags,reports);
    uint64_t actual=0, owner=0, live_pool=0; uint32_t live_state=0, wanted[2];
    if (flags || reports || rpc_read(pid,out[6]+8,&owner,8) || (owner&~15ULL)!=player ||
        rpc_read(pid,out[6]+0x5ef8,wanted,8) || wanted[0] || wanted[1] ||
        rpc_read(pid,p->base+WC_POOL,&live_pool,8) || live_pool!=pool ||
        rpc_read(pid,controls+(uint64_t)slot*4,&live_state,4) ||
        (~live_state&mask) || ((live_state&0xfffe0000)|slot)!=handle ||
        rpc_read(pid,p->base+WC_PLAYER,&actual,8) || actual!=player) {
        mods_log("  x wanted clear: recognition reset not verified after readback"); return -1;
    }
    mods_log("  wanted clear: zero stars/points, empty search records verified; local appearance/report state clear and tracked lookup empty; appearance HUD effect needs console testing");
    return 0;
}

#include "weapon_give.h"
#include "weapon_grants.h"
#include "weapon_give_signatures.h"
#include "stub_weapon_give.h"

static int weapon_result(Mod *m, const char *text, int ok) {
    snprintf(m->rtext,sizeof m->rtext,"%s",text); m->status=ST_ON;
    mods_log("  weapon: %s",text); return ok ? 0 : -1;
}

static int weapon_give(Mod *m, uint32_t pid, uint32_t item) {
    Pack *p=m->pack;
    if (p->verified!=1 || !p->has_nh || !p->nh_shook || !p->nh_scave)
        return weapon_result(m,"Build not verified",0);
    const WeaponGrant *grant=NULL;
    for (unsigned i=0; i<sizeof weapon_grants/sizeof weapon_grants[0]; i++)
        if (weapon_grants[i].spec==item) { grant=&weapon_grants[i]; break; }
    if (!grant) {
        mods_log("  weapon spec %08X: no verified standalone grant action",item);
        return weapon_result(m,"No standalone grant available",0);
    }
    unsigned char sig[24],ent[0xa0]; uint64_t player=0; uint32_t id=0;
    for (unsigned i=0; i<sizeof weapon_give_signatures/sizeof weapon_give_signatures[0]; i++)
        if (rpc_read(pid,p->base+weapon_give_signatures[i].off,sig,24) || memcmp(sig,weapon_give_signatures[i].bytes,24))
            return weapon_result(m,"Helper signature mismatch",0);
    if (rpc_read(pid,p->base+WG_PLAYER,&player,8) || !player || rpc_read(pid,player,ent,sizeof ent))
        return weapon_result(m,"No player in story mode",0);
    memcpy(&id,ent+0x9c,4);
    if (ent[0x30]!=3 || (id&0x3e0000)!=0x60000 || (id&0x1ffff)==0x1ffff)
        return weapon_result(m,"Invalid player identity",0);
    /* Engine MOVZX at 0x1ADC3A1/0x1ADC811 reads only a 16-bit count.
     * The next word belongs to other table metadata, not this count. */
    uint64_t table=0; uint16_t count=0; uint32_t lo=0,hi;
    int table_rc=rpc_read(pid,p->base+WG_TABLE,&table,8);
    int count_rc=rpc_read(pid,p->base+WG_COUNT,&count,sizeof count);
    mods_log("  weapon item %08X: give table %s, count(u16) %u, reads table=%d count=%d",item,
        table ? "present" : "missing",(unsigned)count,table_rc,count_rc);
    if (table_rc || !table || count_rc || !count || count>8192)
        return weapon_result(m,"Item table unavailable",0);
    hi=count;
    while (lo<hi) {
        uint32_t mid=lo+(hi-lo)/2,key=0;
        if (rpc_read(pid,table+(uint64_t)mid*24,&key,4)) return weapon_result(m,"Item table unreadable",0);
        if (key<grant->action) lo=mid+1; else hi=mid;
    }
    unsigned char row[24]; uint32_t key=0; uint64_t entries=0; uint16_t nentries=0;
    if (lo>=count) return weapon_result(m,"Standalone grant not in table",0);
    if (rpc_read(pid,table+(uint64_t)lo*24,row,sizeof row)) return weapon_result(m,"Item table unreadable",0);
    memcpy(&key,row,4); memcpy(&entries,row+8,8); memcpy(&nentries,row+16,2);
    if (key!=grant->action || !entries || nentries!=1) return weapon_result(m,"Standalone grant not in table",0);
    uint64_t operation=0,vt=0,predicate=0; unsigned char op[48]; uint32_t fields[4];
    if (rpc_read(pid,entries,&operation,8) || !operation || rpc_read(pid,operation,op,sizeof op))
        return weapon_result(m,"Grant action unreadable",0);
    memcpy(&vt,op,8); memcpy(&predicate,op+16,8); memcpy(fields,op+24,sizeof fields);
    if (vt!=p->base+WG_ADD_VTABLE || predicate || fields[0]!=grant->direct || fields[1]!=grant->preset ||
        fields[2]!=grant->kit || fields[3]!=grant->quantity || op[40]!=grant->flags)
        return weapon_result(m,"Grant action changed",0);
    mods_log("  weapon spec %08X: standalone grant %08X",item,grant->action);
    uint64_t cave=p->base+WG_CAVE;
    if (sizeof weapon_give_code>WG_LIMIT-WG_CAVE ||
        ranges_overlap(cave,sizeof weapon_give_code,p->nh_cave,NC_CAVE_LEN) ||
        ranges_overlap(cave,sizeof weapon_give_code,p->nh_scave,SC_CAVE_LEN) ||
        ranges_overlap(cave,sizeof weapon_give_code,p->base+PED_CAVE,sizeof ped_switch_code) ||
        ranges_overlap(cave,sizeof weapon_give_code,p->base+PC_CAVE,sizeof ped_create_code) ||
        ranges_overlap(cave,sizeof weapon_give_code,p->base+WC_CAVE,sizeof wanted_clear_code) ||
        ranges_overlap(cave,sizeof weapon_give_code,p->base+CASH_BINDINGS_CAVE,sizeof cash_bindings_code) ||
        (p->cash_refresh && ranges_overlap(cave,sizeof weapon_give_code,
            p->base+parse_hex_u64(json_str(p->cash_refresh,"cave","0")),sizeof cash_refresh_code)))
        return weapon_result(m,"Weapon stub overlap",0);
    for (int i=0; i<g_nmods; i++) {
        Mod *s=&g_mods[i];
        if (s->pack==p && s->type==MT_VSPAWN &&
            (ranges_overlap(cave,sizeof weapon_give_code,s->vs_thunk,VS_THUNK_LEN) ||
             (s->pl_batch && ranges_overlap(cave,sizeof weapon_give_code,s->pl_batch,sizeof vs_batch_code))))
            return weapon_result(m,"Weapon stub overlap",0);
    }
    uint64_t args[8]={p->base,player,item,grant->action,operation,
        grant->direct|((uint64_t)grant->preset<<32),grant->kit|((uint64_t)grant->quantity<<32),grant->flags};
    uint64_t out[7]={0},actual=0;
    snprintf(m->rtext,sizeof m->rtext,"Requesting...");
    if (vs_ensure_code(pid,cave,weapon_give_code,sizeof weapon_give_code,"weapon grant stub") ||
        nc_ensure_script_hook(p,pid) || nc_call(p,pid,cave,args,8,7,out,5,1))
        return weapon_result(m,"Request unconfirmed; see log",0);
    mods_log("  weapon item %08X: status %llu, transaction %08X, failure sentinel %08X",item,
        (unsigned long long)out[0],(unsigned)(uint32_t)out[2],(unsigned)(uint32_t)out[3]);
    mods_log("  weapon inventory %08X: local transaction route",(unsigned)(uint32_t)out[6]);
    if (out[0]==WG_ACCEPTED && out[1]==item && out[2]!=out[3] && out[4]==player && out[5] &&
        !rpc_read(pid,p->base+WG_PLAYER,&actual,8) && actual==player) {
        mods_log("  inventory request accepted; check the weapon wheel. Possession/equipping is not verified.");
        return weapon_result(m,"Request accepted",1);
    }
    const char *reason=out[0]==WG_NO_INVENTORY ? "No character inventory" :
        out[0]==WG_INVALID_INVENTORY ? "Inventory identity invalid" :
        out[0]==WG_NOT_READY ? "Inventory not ready" :
        out[0]==WG_UNKNOWN_ITEM ? "Standalone grant not in table" :
        out[0]==WG_WRONG_ACTION ? "Grant target not verified" :
        out[0]==WG_REJECTED ? "Game rejected request" : "Request not verified";
    return weapon_result(m,reason,0);
}

/* ---------- invitem: كمية عنصر في مخزون اللاعب (الكاش والمخزن في GTA VI) ----------
 * العنصر يتعرّف من جدول العناصر العام: G=[item_table]، الجدول=[G+0xB0]، العدد=u16 [G+0xB8]، 0x20 لكل مدخل {u32 hash,...}.
 * الـ instance نلقاه بنقطة تنفيذ مؤقتة على hook (داخل callback الجمع): r14 = مدخل العنصر+8، وr10 = الـ instance.
 * الكمية = qword [inst+0x18] (عادي). نتحقق قبل أي قراءة أو كتابة: [[inst+0x38]+8] = الفئة، و vtable نفسه. */
static int iv_valid(Mod *m, uint32_t pid, uint64_t inst) {
    unsigned char b[0x48]; uint64_t cp = 0, vt = 0; uint32_t cat = 0;
    if (!inst || rpc_read(pid, inst, b, sizeof b) != 0) return 0;
    memcpy(&vt, b, 8); memcpy(&cp, b + 0x38, 8);
    if (!cp || rpc_read(pid, cp + 8, &cat, 4) != 0 || cat != (uint32_t)m->iv_cat) return 0;
    if (m->iv_vt && vt != m->iv_vt) return 0;
    if (m->iv_var) { uint32_t var; memcpy(&var, b + 0x40, 4); if (var != m->iv_var) return 0; }
    return 1;
}
static int iv_locate(Mod *m, uint32_t pid);
static int iv_adopt(Mod *m, uint32_t pid, uint64_t inst) {
    m->iv_vt = 0; m->iv_var = 0; m->iv_uid = 0;
    if (!iv_valid(m, pid, inst)) { mods_log("  ✗ instance 0x%llX failed the check", (unsigned long long)inst); return -1; }
    rpc_read(pid, inst, &m->iv_vt, 8); rpc_read(pid, inst + 0x40, &m->iv_var, 4);
    m->iv_inst = inst;
    mods_log("  ✓ instance 0x%llX", (unsigned long long)inst);
    return 0;
}
/* العنصر الجار: نفس vtable والفئة والـ variant، في ±1MB حول instance المود الثاني، ومرشّح واحد بالضبط */
static int iv_locate_sibling(Mod *m, uint32_t pid) {
    Mod *o = find_mod(m->pack, m->iv_sib);
    if (!o || o->type != MT_INVITEM) { mods_log("  ✗ sibling mod \"%s\" missing", m->iv_sib); return -1; }
    if (iv_locate(o, pid) != 0) return -1;
    const uint32_t R = 0x100000; uint64_t base = o->iv_inst - R;
    unsigned char *buf = malloc(2 * R + 0x48); uint64_t cand = 0; int nc = 0;
    if (!buf || rpc_read(pid, base, buf, 2 * R + 0x48) != 0) { free(buf); mods_log("  ✗ cannot read around the sibling"); return -1; }
    for (uint32_t k = 0; k + 0x48 <= 2 * R + 0x48; k += 8) {
        uint64_t a = base + k, vt, cp; uint32_t var;
        if (a == o->iv_inst) continue;
        memcpy(&vt, buf + k, 8); if (vt != o->iv_vt) continue;
        memcpy(&var, buf + k + 0x40, 4); if (var != o->iv_var) continue;
        memcpy(&cp, buf + k + 0x38, 8);
        uint64_t ocp; rpc_read(pid, o->iv_inst + 0x38, &ocp, 8); if (cp != ocp) continue;
        cand = a; nc++;
    }
    free(buf);
    if (nc != 1) { mods_log("  ✗ expected exactly 1 candidate next to %s, found %d", o->name, nc); return -1; }
    return iv_adopt(m, pid, cand);
}
static int iv_locate(Mod *m, uint32_t pid) {
    if (m->iv_inst && iv_valid(m, pid, m->iv_inst)) return 0;
    m->iv_inst = 0;
    if (m->iv_sib) return iv_locate_sibling(m, pid);
    uint64_t G = 0, tab = 0; uint16_t n = 0;
    if (rpc_read(pid, m->iv_table, &G, 8) || !G || rpc_read(pid, G + 0xB0, &tab, 8) || rpc_read(pid, G + 0xB8, &n, 2) || !tab || !n || n > 4096) {
        mods_log("  ✗ item table not readable"); return -1; }
    unsigned char *T = malloc((size_t)n * 0x20); uint64_t entry = 0;
    if (T && rpc_read(pid, tab, T, (uint32_t)n * 0x20) == 0)
        for (int i = 0; i < n; i++) { uint32_t h; memcpy(&h, T + 0x20 * i, 4); if (h == (uint32_t)m->iv_item) { entry = tab + 0x20 * i; break; } }
    free(T);
    if (!entry) { mods_log("  ✗ item %08llX not in the item table", (unsigned long long)m->iv_item); return -1; }
    char err[96]; uint64_t inst = 0;
    mods_log("  locating item instance (breakpoint, up to 15 s)...");
    DWORD t0 = GetTickCount();
    int bpr = rpc_bp_catch(pid, m->iv_hook, 1, entry + 8, 5, 15000, 200, &inst, err, sizeof err);
    mods_log("  breakpoint done in %lu ms", (unsigned long)(GetTickCount() - t0));
    if (bpr != 0) { mods_log("  ✗ %s", err); return -1; }
    return iv_adopt(m, pid, inst);
}

void mod_refresh(Mod *m, uint32_t pid) {
    if (!rpc_connected() || !pid) { m->status = ST_NC; return; }
    if (m->pack->verified < 0) { m->status = ST_NA; return; }   /* ملف لعبة ثانية: لا نقرأ عناوينه */
    /* لو متطلّب مو مفعّل، المود نفسه يُعتبر مطفّي (بياناته غالبًا غير موجودة بعد) */
    if (m->type == MT_CHECK && m->nreq) {
        for (int k = 0; k < m->nreq; k++) {
            Mod *r = find_mod(m->pack, m->req[k]);
            if (r && r != m) { mod_refresh(r, pid); if (r->status != ST_ON) { m->status = ST_OFF; return; } }
        }
    }
    switch (m->type) {
    case MT_CHECK: m->status = mem_state(m->pack, m->mem, m->nmem, pid); break;
    case MT_LIST:
        m->status = ST_OFF; m->curopt = -1;
        for (int k = 0; k < m->nopt; k++) {
            int s = mem_state(m->pack, m->opt[k].mem, m->opt[k].nmem, pid);
            if (s == ST_ERR) { m->status = ST_ERR; break; }
            if (s == ST_ON) { m->status = ST_ON; m->curopt = k; break; }
        }
        break;
    case MT_VALUE: m->status = read_value(m, pid, &m->curval) == 0 ? ST_ON : ST_ERR; break;
    case MT_INVITEM: {   /* نقرأ العنوان المحفوظ بس (ما ندوّر هنا) */
        uint64_t q = 0;
        /* no automatic locating here: it attaches the debugger (exec breakpoint), and on 2026-11-27 doing that on Connect froze the PS5. We locate only when the user applies a value. */
        if (m->iv_inst && iv_valid(m, pid, m->iv_inst) && rpc_read(pid, m->iv_inst + 0x18, &q, 8) == 0) { m->curval = (double)(int64_t)q; m->status = ST_ON; }
        else { m->iv_inst = 0; m->status = ST_NA; }
        break; }
    case MT_VSPAWN: case MT_PSPAWN: m->status = ST_NA; break;   /* the result of the last spawn is in vs_result */
    case MT_NCALL:   /* most calls have no readable state; "read" names a read-only probe */
        if (m->rkind && !strcmp(m->rkind, "action")) break; /* explicit action result, retained for the UI */
        m->status = ST_NA; m->rtext[0] = 0;
        if (m->rkind && !strcmp(m->rkind, "clock")) m->status = clock_state(pid, m->rtext, sizeof m->rtext);
        else if (m->rkind && !strcmp(m->rkind, "stamina")) {
            m->status = stamina_state(pid);
            if (m->status == ST_ON || m->status == ST_OFF) {   /* select the matching button */
                const char *want = m->status == ST_ON ? "On" : "Off";
                for (int k = 0; k < m->nopt; k++) if (!strcmp(m->opt[k].name, want)) m->curopt = k;
            }
        }
        break;
    }
}

const char *mod_status_text(Mod *m, char *buf, int len) {
    switch (m->status) {
    case ST_NC: return "—";
    case ST_ERR: return "read error";
    case ST_PARTIAL: return "PARTIAL";
    }
    if (m->type == MT_LIST) return m->curopt >= 0 ? m->opt[m->curopt].name : "other";
    if (m->type == MT_VALUE) { snprintf(buf, len, "%.4g", m->curval); return buf; }
    if (m->type == MT_INVITEM) {
        if (m->status != ST_ON) { snprintf(buf, len, "—"); return buf; }
        char d[32]; snprintf(d, sizeof d, "%lld", (long long)m->curval); int n = (int)strlen(d), o = 0; buf[o++] = '$';
        for (int i = 0; i < n && o < len - 2; i++) { if (i && (n - i) % 3 == 0) buf[o++] = ','; buf[o++] = d[i]; }
        buf[o] = 0; return buf; }
    if (m->type == MT_NCALL && m->rtext[0]) return m->rtext;
    if (m->type == MT_NCALL && m->rkind && (m->status == ST_ON || m->status == ST_OFF)) return m->status == ST_ON ? "ON" : "OFF";
    if (m->type == MT_NCALL) return m->curopt >= 0 && m->curopt < m->nopt ? m->opt[m->curopt].name : "action";
    return m->status == ST_ON ? "ON" : "OFF";
}

/* ---------- التطبيق ---------- */

static Mod *find_mod(Pack *p, const char *id) {
    for (int i = 0; i < g_nmods; i++) if (g_mods[i].pack == p && !strcmp(g_mods[i].id, id)) return &g_mods[i];
    return NULL;
}

static int ensure_reqs(Mod *m, uint32_t pid, int depth) {
    for (int i = 0; i < m->nreq; i++) {
        Mod *r = find_mod(m->pack, m->req[i]);
        if (!r) { mods_log("  ! requirement \"%s\" not found", m->req[i]); return -1; }
        mod_refresh(r, pid);
        if (r->status == ST_ON && (r->type != MT_LIST || r->curopt == 0)) continue;   /* a list requirement means its first option */
        if (depth > 4) return -1;
        mods_log("  → enabling requirement: %s", r->name);
        if (mod_apply(r, pid, 0, 0) != 0) return -1;
    }
    return 0;
}

static int write_entries(Pack *p, MemE *m, int n, uint32_t pid) {
    unsigned char buf[2048];
    for (int i = 0; i < n; i++) {
        uint64_t a = p->base + m[i].off;
        if (m[i].lon <= (int)sizeof buf && rpc_read(pid, a, buf, m[i].lon) == 0 && !memcmp(buf, m[i].on, m[i].lon)) {
            mods_log("  = 0x%llX already set (%d bytes)", (unsigned long long)a, m[i].lon);
            continue;
        }
        int r = rpc_write_verified(pid, a, m[i].on, m[i].lon);
        if (r != 0) {
            mods_log("  ✗ write 0x%llX (%d bytes) %s — stopped, later entries NOT written",
                     (unsigned long long)a, m[i].lon, r == -2 ? "verify mismatch" : "failed");
            return -1;
        }
        mods_log("  ✓ 0x%llX ← %d bytes (verified)", (unsigned long long)a, m[i].lon);
    }
    return 0;
}

static int unhook_entries(Pack *p, MemE *m, int n, uint32_t pid, int only_if_on) {
    unsigned char buf[2048];
    for (int i = n - 1; i >= 0; i--) {
        if (!m[i].offb || !memcmp(m[i].on, m[i].offb, m[i].lon)) continue;  /* كهوف تبقى */
        uint64_t a = p->base + m[i].off;
        if (only_if_on && (m[i].lon > (int)sizeof buf || rpc_read(pid, a, buf, m[i].lon) != 0 || memcmp(buf, m[i].on, m[i].lon))) continue;
        if (rpc_write_verified(pid, a, m[i].offb, m[i].lon) != 0) { mods_log("  ✗ restore 0x%llX failed", (unsigned long long)a); return -1; }
        mods_log("  ✓ 0x%llX restored (%d bytes)", (unsigned long long)a, m[i].lon);
    }
    return 0;
}

int mod_apply(Mod *m, uint32_t pid, int opt, double value) {
    if (!rpc_connected() || !pid) { mods_log("Not connected."); return -1; }
    if (m->pack->verified < 0) { mods_log("✗ %s: game version does not match %s (v%s) — blocked", m->name, m->pack->file, m->pack->version); return -1; }
    mods_log("▶ %s", m->name);
    if (ensure_reqs(m, pid, 0) != 0) { mods_log("  ✗ requirements failed"); return -1; }
    int r = -1;
    switch (m->type) {
    case MT_CHECK:
        mod_refresh(m, pid);
        if (m->status == ST_PARTIAL) {
            mods_log("  partial state: unhooking first");
            if (unhook_entries(m->pack, m->mem, m->nmem, pid, 1) != 0) return -1;
            Sleep(150);
        }
        r = write_entries(m->pack, m->mem, m->nmem, pid);
        break;
    case MT_LIST:
        if (opt < 0 || opt >= m->nopt) return -1;
        mods_log("  option: %s", m->opt[opt].name);
        r = write_entries(m->pack, m->opt[opt].mem, m->opt[opt].nmem, pid);
        if (r == 0 && m->opt[opt].nns) r = nc_run(m, pid, opt, value);   /* list options may run steps after their memory writes */
        if (r == 0 && m->opt[opt].nafter) r = write_entries(m->pack, m->opt[opt].after, m->opt[opt].nafter, pid);   /* memory written only after the steps succeeded */
        break;
    case MT_VALUE: {
        if (value < m->vmin) value = m->vmin;
        if (value > m->vmax) value = m->vmax;
        unsigned char b[4]; int sz = 4;
        if (!strcmp(m->fmt, "f32")) { float f = (float)value; memcpy(b, &f, 4); }
        else if (!strcmp(m->fmt, "u8")) { b[0] = (unsigned char)value; sz = 1; }
        else { int32_t x = (int32_t)(long long)value; memcpy(b, &x, 4); }
        r = rpc_write_verified(pid, m->voff, b, sz);
        mods_log(r == 0 ? "  ✓ 0x%llX = %g (verified)" : "  ✗ write 0x%llX failed", (unsigned long long)m->voff, value);
        break;
    }
    case MT_NCALL:
        if (opt < 0 || opt >= m->nopt) return -1;
        mods_log("  option: %s", m->opt[opt].name);
        r = nc_run(m, pid, opt, value);
        if (r == 0) m->curopt = opt;
        break;
    case MT_VSPAWN:
        r = vs_run(m, pid, opt);
        break;
    case MT_PSPAWN:
        r = ps_run(m, pid, opt, (int)value);   /* value carries the option bits, see ps_run */
        break;
    case MT_INVITEM: {
        if (value < m->vmin) value = m->vmin;
        if (value > m->vmax) value = m->vmax;
        /* قبل الكتابة نلقاه من جديد دائمًا (الكاش والمخزن لهم نفس النوع، والعنوان المحفوظ ممكن يصير لعنصر ثاني) */
        m->iv_inst = 0;
        if (m->iv_sib) { Mod *o = find_mod(m->pack, m->iv_sib); if (o) o->iv_inst = 0; }
        if (iv_locate(m, pid) != 0) return -1;
        int64_t q = (int64_t)value;
        r = rpc_write_verified(pid, m->iv_inst + 0x18, &q, 8);
        mods_log(r == 0 ? "  ✓ quantity = %lld (verified)" : "  ✗ write failed (%lld)", (long long)q);
        break; }
    }
    mod_refresh(m, pid);
    return r;
}

int mod_remove(Mod *m, uint32_t pid) {
    if (!rpc_connected() || !pid) return -1;
    if (m->type != MT_CHECK) return -1;
    if (m->pack->verified < 0) { mods_log("✗ %s: game does not match %s — blocked", m->name, m->pack->file); return -1; }
    mods_log("■ disable %s", m->name);
    /* أطفئ المعتمدين عليه أولًا */
    for (int i = 0; i < g_nmods; i++) {
        Mod *d = &g_mods[i];
        if (d->pack != m->pack || d == m || d->type != MT_CHECK) continue;
        for (int k = 0; k < d->nreq; k++) if (!strcmp(d->req[k], m->id)) {
            mod_refresh(d, pid);
            if (d->status == ST_ON || d->status == ST_PARTIAL) { mods_log("  → disabling dependent: %s", d->name); if (mod_remove(d, pid)) return -1; }
        }
    }
    int r = unhook_entries(m->pack, m->mem, m->nmem, pid, 0);
    mod_refresh(m, pid);
    return r;
}

void pack_verify_all(uint32_t pid) {
    for (int i = 0; i < g_npacks; i++) {
        Pack *p = &g_packs[i];
        if (!p->nverify) { p->verified = 0; continue; }
        p->verified = 1;
        for (int k = 0; k < p->nverify; k++) {
            unsigned char b[256];
            if (p->verify[k].lon > 256 || rpc_read(pid, p->base + p->verify[k].off, b, p->verify[k].lon) || memcmp(b, p->verify[k].on, p->verify[k].lon)) p->verified = -1;
        }
        mods_log(p->verified > 0 ? "✓ %s: game version %s confirmed" : "✗ %s: game is NOT version %s — mods blocked", p->file, p->version);
    }
}

/* ---------- التصدير إلى OnionHEN ---------- */

static void w_mem_entry(FILE *f, const char *off, const char *on, const char *of, int last) {
    fputs("        {\"offset\": ", f); json_write_str(f, off);
    fputs(", \"on\": ", f); json_write_str(f, on);
    fputs(", \"off\": ", f); json_write_str(f, of ? of : on);
    fputs(last ? "}\n" : "},\n", f);
}

int mods_export_onionhen(const char *path, int *count) {
    *count = 0;
    if (!g_npacks) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    Pack *h = g_packs[0].root ? &g_packs[0] : NULL;
    for (int i = 0; i < g_nmods; i++) if (g_mods[i].exportsel) { h = g_mods[i].pack; break; }
    fputs("{\n  \"name\": ", f); json_write_str(f, h->name);
    fputs(",\n  \"id\": ", f); json_write_str(f, h->id);
    fputs(",\n  \"version\": ", f); json_write_str(f, h->version);
    fputs(",\n  \"process\": ", f); json_write_str(f, h->process);
    fputs(",\n  \"mods\": [\n", f);
    int first = 1;
#define SEP() do { if (!first) fputs(",\n", f); first = 0; } while (0)
    for (int i = 0; i < g_nmods; i++) {
        Mod *m = &g_mods[i];
        if (!m->exportsel) continue;
        if (strcmp(m->pack->id, h->id) || strcmp(m->pack->version, h->version)) continue;
        if (m->onionhen && m->onionhen->t == J_ARR) {
            for (int k = 0; k < m->onionhen->nk; k++) { SEP(); fputs("    ", f); json_write(f, m->onionhen->kids[k], 2); (*count)++; }
            continue;
        }
        if (m->type == MT_CHECK) {
            SEP();
            fputs("    {\n      \"name\": ", f); json_write_str(f, m->name);
            fputs(",\n      \"type\": \"checkbox\",\n      \"memory\": [\n", f);
            for (int k = 0; k < m->nmem; k++) w_mem_entry(f, m->mem[k].soff, m->mem[k].son, m->mem[k].sof, k + 1 == m->nmem);
            fputs("      ]\n    }", f); (*count)++;
        } else if (m->type == MT_LIST) {
            for (int o = 0; o < m->nopt; o++) {
                SEP();
                char nm[300]; snprintf(nm, sizeof nm, "%s: %s", m->name, m->opt[o].name);
                fputs("    {\n      \"name\": ", f); json_write_str(f, nm);
                fputs(",\n      \"type\": \"checkbox\",\n      \"memory\": [\n", f);
                for (int k = 0; k < m->opt[o].nmem; k++) w_mem_entry(f, m->opt[o].mem[k].soff, m->opt[o].mem[k].son, m->opt[o].mem[k].sof, k + 1 == m->opt[o].nmem);
                fputs("      ]\n    }", f); (*count)++;
            }
        }
    }
    fputs("\n  ],\n  \"credits\": [", f);
    /* اتحاد أسماء المساهمين من كل الملفات */
    const char *seen[64]; int ns = 0;
    for (int i = 0; i < g_npacks; i++) {
        JNode *c = json_get(g_packs[i].root, "credits");
        for (int k = 0; c && c->t == J_ARR && k < c->nk; k++) {
            if (c->kids[k]->t != J_STR) continue;
            int dup = 0; for (int q = 0; q < ns; q++) if (!strcmp(seen[q], c->kids[k]->s)) dup = 1;
            if (dup || ns >= 64) continue;
            if (ns) fputs(", ", f);
            json_write_str(f, c->kids[k]->s); seen[ns++] = c->kids[k]->s;
        }
    }
    fputs("]\n}\n", f);
    fclose(f);
    return 0;
}
