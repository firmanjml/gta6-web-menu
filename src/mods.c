/* mods.c: the definition loader and the card engine.
 *
 * A definition file is JSON: {name, id, version, process, base, verify[], nativehook{}, mods[]}. Each entry
 * of "mods" is a card:
 *   "checkbox"  memory[{offset, on, off}]                       bytes written for on, restored for off
 *   "list"      options[{name, memory[]}]                       one of several byte patches
 *   "ncall"     options[{name, steps[]}]                        script natives and built-in steps
 *   "invitem"   hook, item_table, item, item_category           quantity of an inventory item
 *   "vspawn"    the vehicle spawner (vehicle.c)
 *   "pspawn"    the ped models (ped.c)
 * A file with "extends": "<pack id>" adds its cards to a pack that is already loaded.
 *
 * Safety rules for memory patches:
 *   - every write is read back, and a failure stops the sequence at once
 *   - an entry whose bytes are already "on" is not written again
 *   - a partly applied card is restored first, then applied
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "game.h"
#include "ps5rpc.h"

#define MAX_PACKS 32
#define SETTLE_MS 150   /* after restoring a partly applied card, before writing it again */

Pack g_packs[MAX_PACKS];
int  g_npacks;
Mod *g_mods;
int  g_nmods;

static void nolog(const char *fmt, ...) { (void)fmt; }
static void noprogress(Mod *m) { (void)m; }
void (*mods_log)(const char *fmt, ...) = nolog;
void (*mods_progress)(Mod *m) = noprogress;

/* ---------- small parsers ---------- */

uint64_t parse_hex_u64(const char *s) {
    if (!s) return 0;
    while (*s == ' ') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    return strtoull(s, NULL, 16);
}

/* "48 8B 05" or "488B05" -> bytes. Returns the length, or -1 on a bad digit or an odd count. */
static int parse_hex_bytes(const char *s, unsigned char **out) {
    *out = NULL;
    if (!s) return 0;
    unsigned char *b = malloc(strlen(s) / 2 + 1);
    int n = 0, hi = -1;
    for (const char *p = s; *p; p++) {
        int v;
        if (*p >= '0' && *p <= '9') v = *p - '0';
        else if (*p >= 'a' && *p <= 'f') v = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') v = *p - 'A' + 10;
        else if (*p == ' ' || *p == '-') continue;
        else { free(b); return -1; }
        if (hi < 0) {
            hi = v;
        } else {
            b[n++] = (unsigned char)(hi << 4 | v);
            hi = -1;
        }
    }
    if (hi >= 0) { free(b); return -1; }
    *out = b;
    return n;
}

int json_true(const JNode *n, const char *key) {
    JNode *v = json_get(n, key);
    return v && v->t == J_BOOL && v->b;
}

Mod *find_mod(Pack *p, const char *id) {
    for (int i = 0; i < g_nmods; i++)
        if (g_mods[i].pack == p && !strcmp(g_mods[i].id, id)) return &g_mods[i];
    return NULL;
}

Mod *find_mod_of_type(Pack *p, int type) {
    for (int i = 0; i < g_nmods; i++)
        if (g_mods[i].pack == p && g_mods[i].type == type) return &g_mods[i];
    return NULL;
}

/* ---------- loading ---------- */

static int parse_mem(JNode *arr, MemE **out, int *n) {
    *out = NULL;
    *n = 0;
    if (!arr || arr->t != J_ARR) return 0;
    MemE *m = calloc(arr->nk ? arr->nk : 1, sizeof *m);
    for (int i = 0; i < arr->nk; i++) {
        JNode *e = arr->kids[i];
        const char *offset = json_str(e, "offset", NULL), *on = json_str(e, "on", NULL);
        if (!offset || !on) {
            mods_log("  ! memory entry %d: missing offset/on", i);
            free(m);
            return -1;
        }
        m[i].off = parse_hex_u64(offset);
        m[i].len = parse_hex_bytes(on, &m[i].on);
        int off_len = parse_hex_bytes(json_str(e, "off", NULL), &m[i].offb);
        if (m[i].len <= 0 || off_len < 0 || (off_len && off_len != m[i].len)) {
            mods_log("  ! memory entry %d (offset %s): bad hex or on/off length mismatch", i, offset);
            free(m);
            return -1;
        }
    }
    *out = m;
    *n = arr->nk;
    return 0;
}

static int parse_step(Pack *p, Mod *m, JNode *e, NStep *st) {
    st->special = json_str(e, "special", NULL);
    st->sval = json_num(e, "value", 5000);
    st->nret = (int)json_num(e, "nret", 0);
    st->save = json_str(e, "save", NULL);
    st->needs = json_true(e, "needs");
    st->script = json_true(e, "script");
    if (st->special) {
        if (nc_special_known(st->special)) return 0;
        mods_log("! %s: unknown special step \"%s\"", m->name, st->special);
        return 1;
    }
    st->fn = p->base + parse_hex_u64(json_str(e, "native", "0"));
    if (st->fn == p->base || st->nret < 0 || st->nret > 4) return 1;
    if (st->script && (!p->nh_shook || !p->nh_scave)) {
        mods_log("! %s: script step needs script_hook/script_cave", m->name);
        return 1;
    }
    JNode *args = json_get(e, "args");
    for (int i = 0; args && args->t == J_ARR && i < args->nk && i < COUNT(st->args); i++)
        st->args[st->nargs++] = args->kids[i]->s;
    return 0;
}

/* the options of a list card (memory) or an ncall card (steps) */
static int parse_options(Pack *p, Mod *m, JNode *j) {
    JNode *options = json_get(j, "options");
    if (!options || options->t != J_ARR || !options->nk) return 1;
    if (m->type == MT_NCALL && !p->has_nh) {
        mods_log("! %s: ncall mod needs nativehook in the file", m->name);
        return 1;
    }
    m->opt = calloc(options->nk, sizeof(Opt));
    m->nopt = options->nk;
    for (int k = 0; k < options->nk; k++) {
        JNode *o = options->kids[k];
        Opt *opt = &m->opt[k];
        opt->name = json_str(o, "name", "?");
        if (m->type == MT_LIST) {
            if (parse_mem(json_get(o, "memory"), &opt->mem, &opt->nmem) != 0 || !opt->nmem) return 1;
            continue;
        }
        JNode *steps = json_get(o, "steps");
        if (!steps || steps->t != J_ARR || !steps->nk) return 1;
        opt->step = calloc(steps->nk, sizeof(NStep));
        opt->nstep = steps->nk;
        for (int q = 0; q < steps->nk; q++)
            if (parse_step(p, m, steps->kids[q], &opt->step[q])) return 1;
    }
    return 0;
}

static int type_of(const char *name) {
    static const struct { const char *name; int type; } types[] = {
        { "checkbox", MT_CHECK }, { "list", MT_LIST }, { "invitem", MT_INVITEM },
        { "ncall", MT_NCALL }, { "vspawn", MT_VSPAWN }, { "pspawn", MT_PSPAWN } };
    for (int i = 0; i < COUNT(types); i++)
        if (!strcmp(types[i].name, name)) return types[i].type;
    return -1;
}

/* Reads one entry of "mods" into *m. Returns 0 = a card, 1 = skipped. */
static int parse_mod(Pack *p, Mod *m, JNode *j, const char *file) {
    memset(m, 0, sizeof *m);
    m->pack = p;
    m->node = j;
    m->curopt = -1;
    m->name = json_str(j, "name", "(unnamed)");
    m->id = json_str(j, "id", m->name);
    m->cat = json_str(j, "category", "Other");
    const char *type = json_str(j, "type", "checkbox");
    m->type = type_of(type);
    if (m->type < 0) {
        mods_log("! %s: unsupported type \"%s\" - skipped", m->name, type);
        return 1;
    }
    int bad = 0;
    switch (m->type) {
    case MT_CHECK:   bad = parse_mem(json_get(j, "memory"), &m->mem, &m->nmem) != 0 || m->nmem == 0; break;
    case MT_LIST:    bad = parse_options(p, m, j); break;
    case MT_NCALL:   bad = parse_options(p, m, j); m->rkind = json_str(j, "read", NULL); break;
    case MT_INVITEM: bad = invitem_parse(p, m, j); break;
    case MT_VSPAWN:  bad = vehicle_parse(p, m, j); break;
    case MT_PSPAWN:  bad = ped_parse(p, m, j); break;
    }
    if (bad) {
        mods_log("! %s: skipped mod \"%s\" (bad definition)", file, m->name);
        return 1;
    }
    return 0;
}

static Pack *find_pack(const char *id, const char *version) {
    for (int i = 0; i < g_npacks; i++)
        if (!strcmp(g_packs[i].id, id) && !strcmp(g_packs[i].version, version)) return &g_packs[i];
    return NULL;
}

static Pack *new_pack(JNode *r, const char *file) {
    Pack *p = &g_packs[g_npacks];
    memset(p, 0, sizeof *p);
    snprintf(p->file, sizeof p->file, "%s", file);
    p->root = r;
    p->name = json_str(r, "name", "?");
    p->id = json_str(r, "id", "?");
    p->version = json_str(r, "version", "?");
    p->process = json_str(r, "process", "eboot.bin");
    p->base = parse_hex_u64(json_str(r, "base", "400000"));

    JNode *verify = json_get(r, "verify");
    if (verify && verify->t == J_ARR) {
        p->verify = calloc(verify->nk + 1, sizeof(MemE));
        for (int i = 0; i < verify->nk; i++) {
            p->verify[i].off = parse_hex_u64(json_str(verify->kids[i], "offset", "0"));
            p->verify[i].len = parse_hex_bytes(json_str(verify->kids[i], "bytes", ""), &p->verify[i].on);
        }
        p->nverify = verify->nk;
    }
    JNode *nh = json_get(r, "nativehook");
    if (nh) {
        p->has_nh = 1;
        p->nh_got = p->base + parse_hex_u64(json_str(nh, "got", "0"));
        p->nh_cave = p->base + parse_hex_u64(json_str(nh, "cave", "0"));
        p->nh_mb = p->base + parse_hex_u64(json_str(nh, "mailbox", "0"));
        if (json_str(nh, "script_hook", NULL)) p->nh_shook = p->base + parse_hex_u64(json_str(nh, "script_hook", "0"));
        if (json_str(nh, "script_cave", NULL)) p->nh_scave = p->base + parse_hex_u64(json_str(nh, "script_cave", "0"));
        caves_add_fixed(p);
    }
    money_parse_pack(p, r);
    return p;
}

static int load_text(const char *text, const char *file) {
    char err[160];
    JNode *r = json_parse(text, err, sizeof err);
    if (!r) {
        mods_log("! %s: %s", file, err);
        return -1;
    }
    const char *extends = json_str(r, "extends", NULL), *version = json_str(r, "version", "?");
    Pack *p;
    if (extends) {
        p = find_pack(extends, version);
        if (!p) {
            mods_log("! %s: extends %s v%s, which is not loaded", file, extends, version);
            json_free(r);
            return -1;
        }
    } else {
        if (g_npacks >= MAX_PACKS) {
            json_free(r);
            return -1;
        }
        p = new_pack(r, file);
    }

    JNode *mods = json_get(r, "mods");
    int added = 0;
    if (mods && mods->t == J_ARR) {
        g_mods = realloc(g_mods, (g_nmods + mods->nk) * sizeof(Mod));
        for (int i = 0; i < mods->nk; i++) {
            if (parse_mod(p, &g_mods[g_nmods], mods->kids[i], file)) continue;
            g_nmods++;
            added++;
        }
    }
    mods_log("Loaded %s: %s %s v%s - %d mods", file, p->id, p->name, p->version, added);
    if (!extends) g_npacks++;
    return 0;
}

int mods_load_text(const char *text, const char *name) {
    load_text(text, name);
    return g_nmods;
}

/* Frees the parsed trees and the card table (not the small per-entry allocations). */
void mods_free(void) {
    for (int i = 0; i < g_npacks; i++) json_free(g_packs[i].root);
    free(g_mods);
    g_mods = NULL;
    g_nmods = 0;
    g_npacks = 0;
    mods_session_reset();
}

void pack_verify_all(uint32_t pid) {
    for (int i = 0; i < g_npacks; i++) {
        Pack *p = &g_packs[i];
        if (!p->nverify) {
            p->verified = 0;
            continue;
        }
        p->verified = 1;
        for (int k = 0; k < p->nverify; k++) {
            unsigned char cur[256];
            const MemE *v = &p->verify[k];
            if (v->len > (int)sizeof cur || rpc_read(pid, p->base + v->off, cur, v->len) || memcmp(cur, v->on, v->len))
                p->verified = -1;
        }
        mods_log(p->verified > 0 ? "✓ %s: game version %s confirmed"
                                 : "✗ %s: game is NOT version %s - mods blocked", p->file, p->version);
    }
}

/* ---------- memory patches ---------- */

/* ST_ON = every entry holds its "on" bytes, ST_OFF = every entry that has distinct "off" bytes holds them,
 * ST_PARTIAL = neither */
static int mem_state(Pack *p, const MemE *m, int n, uint32_t pid) {
    int all_on = 1, all_off = 1, differing = 0;
    unsigned char buf[2048];
    for (int i = 0; i < n; i++) {
        unsigned char *cur = m[i].len <= (int)sizeof buf ? buf : malloc(m[i].len);
        if (rpc_read(pid, p->base + m[i].off, cur, m[i].len) != 0) {
            if (cur != buf) free(cur);
            return ST_ERR;
        }
        if (memcmp(cur, m[i].on, m[i].len)) all_on = 0;
        if (m[i].offb && memcmp(m[i].on, m[i].offb, m[i].len)) {
            differing = 1;
            if (memcmp(cur, m[i].offb, m[i].len)) all_off = 0;
        }
        if (cur != buf) free(cur);
    }
    if (all_on) return ST_ON;
    if (!differing) return ST_OFF;
    return all_off ? ST_OFF : ST_PARTIAL;
}

static int write_entries(Pack *p, const MemE *m, int n, uint32_t pid) {
    unsigned char buf[2048];
    for (int i = 0; i < n; i++) {
        uint64_t addr = p->base + m[i].off;
        if (m[i].len <= (int)sizeof buf && rpc_read(pid, addr, buf, m[i].len) == 0 && !memcmp(buf, m[i].on, m[i].len)) {
            mods_log("  = 0x%llX already set (%d bytes)", (unsigned long long)addr, m[i].len);
            continue;
        }
        int r = rpc_write_verified(pid, addr, m[i].on, m[i].len);
        if (r != 0) {
            mods_log("  ✗ write 0x%llX (%d bytes) %s - stopped, later entries NOT written", (unsigned long long)addr,
                     m[i].len, r == -2 ? "verify mismatch" : "failed");
            return -1;
        }
        mods_log("  ✓ 0x%llX ← %d bytes (verified)", (unsigned long long)addr, m[i].len);
    }
    return 0;
}

/* Restores the "off" bytes, last entry first. only_if_on: skip entries that do not hold their "on" bytes. */
static int restore_entries(Pack *p, const MemE *m, int n, uint32_t pid, int only_if_on) {
    unsigned char buf[2048];
    for (int i = n - 1; i >= 0; i--) {
        if (!m[i].offb || !memcmp(m[i].on, m[i].offb, m[i].len)) continue;   /* nothing to undo */
        uint64_t addr = p->base + m[i].off;
        if (only_if_on && (m[i].len > (int)sizeof buf || rpc_read(pid, addr, buf, m[i].len) != 0 ||
                           memcmp(buf, m[i].on, m[i].len)))
            continue;
        if (rpc_write_verified(pid, addr, m[i].offb, m[i].len) != 0) {
            mods_log("  ✗ restore 0x%llX failed", (unsigned long long)addr);
            return -1;
        }
        mods_log("  ✓ 0x%llX restored (%d bytes)", (unsigned long long)addr, m[i].len);
    }
    return 0;
}

/* ---------- state ---------- */

/* an ncall card has no state of its own; "read" names a read-only probe, or keeps the result of an action */
static void ncall_refresh(Mod *m, uint32_t pid) {
    if (m->rkind && !strcmp(m->rkind, "action")) return;   /* the result of the last action stays on the card */
    m->status = ST_NA;
    m->rtext[0] = 0;
    if (!m->rkind) return;
    if (!strcmp(m->rkind, "clock")) {
        m->status = clock_state(m->pack, pid, m->rtext, sizeof m->rtext);
    } else if (!strcmp(m->rkind, "stamina")) {
        m->status = stamina_state(m->pack, pid);
        if (m->status != ST_ON && m->status != ST_OFF) return;
        const char *want = m->status == ST_ON ? "On" : "Off";   /* select the matching button */
        for (int k = 0; k < m->nopt; k++)
            if (!strcmp(m->opt[k].name, want)) m->curopt = k;
    }
}

void mod_refresh(Mod *m, uint32_t pid) {
    if (!rpc_connected() || !pid) {
        m->status = ST_NC;
        return;
    }
    if (m->pack->verified < 0) {   /* another game build: its addresses are not read */
        m->status = ST_NA;
        return;
    }
    switch (m->type) {
    case MT_CHECK:
        m->status = mem_state(m->pack, m->mem, m->nmem, pid);
        break;
    case MT_LIST:
        m->status = ST_OFF;
        m->curopt = -1;
        for (int k = 0; k < m->nopt; k++) {
            int s = mem_state(m->pack, m->opt[k].mem, m->opt[k].nmem, pid);
            if (s == ST_ERR) { m->status = ST_ERR; break; }
            if (s == ST_ON) { m->status = ST_ON; m->curopt = k; break; }
        }
        break;
    case MT_INVITEM:
        invitem_refresh(m, pid);
        break;
    case MT_NCALL:
        ncall_refresh(m, pid);
        break;
    case MT_VSPAWN:
    case MT_PSPAWN:
        m->status = ST_NA;   /* the result of the last spawn is in m->spawn */
        break;
    }
}

/* ---------- apply ---------- */

int mod_apply(Mod *m, uint32_t pid, int opt, double value) {
    if (!rpc_connected() || !pid) {
        mods_log("Not connected.");
        return -1;
    }
    if (m->pack->verified < 0) {
        mods_log("✗ %s: game version does not match %s (v%s) - blocked", m->name, m->pack->file, m->pack->version);
        return -1;
    }
    mods_log("▶ %s", m->name);
    if ((m->type == MT_LIST || m->type == MT_NCALL) && (opt < 0 || opt >= m->nopt)) return -1;
    int r = -1;
    switch (m->type) {
    case MT_CHECK:
        mod_refresh(m, pid);
        if (m->status == ST_PARTIAL) {
            mods_log("  partial state: restoring first");
            if (restore_entries(m->pack, m->mem, m->nmem, pid, 1) != 0) return -1;
            Sleep(SETTLE_MS);
        }
        r = write_entries(m->pack, m->mem, m->nmem, pid);
        break;
    case MT_LIST:
        mods_log("  option: %s", m->opt[opt].name);
        r = write_entries(m->pack, m->opt[opt].mem, m->opt[opt].nmem, pid);
        break;
    case MT_NCALL:
        mods_log("  option: %s", m->opt[opt].name);
        r = nc_run(m, pid, opt, value);
        if (r == 0) m->curopt = opt;
        break;
    case MT_INVITEM:
        r = invitem_apply(m, pid, value);
        if (r != 0 && !m->inv.inst) return -1;   /* not located: nothing to read back */
        break;
    case MT_VSPAWN:
        r = vehicle_run(m, pid, opt);
        break;
    case MT_PSPAWN:
        r = ped_run(m, pid, opt, (int)value);   /* value carries the mode, see ped_run */
        break;
    }
    mod_refresh(m, pid);
    return r;
}

int mod_remove(Mod *m, uint32_t pid) {
    if (!rpc_connected() || !pid || m->type != MT_CHECK) return -1;
    if (m->pack->verified < 0) {
        mods_log("✗ %s: game does not match %s - blocked", m->name, m->pack->file);
        return -1;
    }
    mods_log("■ disable %s", m->name);
    int r = restore_entries(m->pack, m->mem, m->nmem, pid, 0);
    mod_refresh(m, pid);
    return r;
}
