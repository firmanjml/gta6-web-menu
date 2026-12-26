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
int  g_active_pack;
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
        m[i].oneshot = json_true(e, "oneshot");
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

int pack_feature_on(const Pack *p, uint32_t flag) {
    if (!p || p->scaffold) return 0;
    return (p->features & flag) == flag;
}

static int addr_in_range(uint64_t addr, uint32_t len, uint64_t lo, uint64_t hi) {
    if (lo >= hi || addr < lo) return 0;
    uint64_t span = hi - lo;
    return (uint64_t)len <= span && addr - lo <= span - (uint64_t)len;
}

int pack_layout_check_code(const Pack *p, uint64_t addr, uint32_t len) {
    if (!p || !p->layout.has_text) return 1;
    return addr_in_range(addr, len, p->base + p->layout.text_cave_min, p->base + p->layout.text_cave_max);
}

int pack_layout_check_data(const Pack *p, uint64_t addr, uint32_t len) {
    if (!p || !p->layout.has_bss) return 1;
    return addr_in_range(addr, len, p->base + p->layout.bss_scratch_min, p->base + p->layout.bss_scratch_max);
}

static void parse_layout(Pack *p, JNode *r) {
    JNode *l = json_get(r, "layout");
    if (!l || l->t != J_OBJ) return;

    const char *te = json_str(l, "text_end", NULL);
    const char *tc0 = json_str(l, "text_cave_min", NULL);
    const char *tc1 = json_str(l, "text_cave_max", NULL);
    if (te || tc0 || tc1) {
        p->layout.text_end = parse_hex_u64(te);
        p->layout.text_cave_min = parse_hex_u64(tc0);
        p->layout.text_cave_max = parse_hex_u64(tc1);
        if (!tc0 || !tc1 || p->layout.text_cave_min >= p->layout.text_cave_max ||
            (te && p->layout.text_end > p->layout.text_cave_min)) {
            mods_log("! %s: invalid layout text cave bounds", p->file);
            p->cave_conflict = 1;
        } else {
            p->layout.has_text = 1;
        }
    }

    const char *rs = json_str(l, "relro_start", NULL);
    const char *re = json_str(l, "relro_end", NULL);
    const char *pg = json_str(l, "pltgot", NULL);
    const char *gs = json_str(l, "got_start", NULL);
    const char *ge = json_str(l, "got_end", NULL);
    if (rs || re || pg || gs || ge) {
        p->layout.relro_start = parse_hex_u64(rs);
        p->layout.relro_end = parse_hex_u64(re);
        p->layout.pltgot = parse_hex_u64(pg);
        p->layout.got_start = parse_hex_u64(gs);
        p->layout.got_end = parse_hex_u64(ge);
        int bad = (rs && re && p->layout.relro_start >= p->layout.relro_end) ||
                  (gs && ge && p->layout.got_start >= p->layout.got_end) ||
                  (rs && re && gs && ge &&
                   (p->layout.got_start < p->layout.relro_start || p->layout.got_end > p->layout.relro_end));
        if (bad) {
            mods_log("! %s: invalid layout RELRO/GOT bounds", p->file);
            p->cave_conflict = 1;
        } else {
            p->layout.has_relro = 1;
        }
    }

    const char *bs = json_str(l, "bss_start", NULL);
    const char *be = json_str(l, "bss_end", NULL);
    const char *sc0 = json_str(l, "bss_scratch_min", NULL);
    const char *sc1 = json_str(l, "bss_scratch_max", NULL);
    if (bs || be || sc0 || sc1) {
        p->layout.bss_start = parse_hex_u64(bs);
        p->layout.bss_end = parse_hex_u64(be);
        p->layout.bss_scratch_min = parse_hex_u64(sc0);
        p->layout.bss_scratch_max = parse_hex_u64(sc1);
        int bad = !sc0 || !sc1 || p->layout.bss_scratch_min >= p->layout.bss_scratch_max ||
                  (bs && p->layout.bss_scratch_min < p->layout.bss_start) ||
                  (be && p->layout.bss_scratch_max > p->layout.bss_end);
        if (bad) {
            mods_log("! %s: invalid layout BSS scratch bounds", p->file);
            p->cave_conflict = 1;
        } else {
            p->layout.has_bss = 1;
        }
    }
}

static void parse_features(Pack *p, JNode *r) {
    static const struct { const char *key; uint32_t flag; } table[] = {
        { "memory_patches",  PF_MEMORY },
        { "nativehook",      PF_NATIVEHOOK },
        { "script_hook",     PF_SCRIPT_HOOK },
        { "stamina",         PF_STAMINA },
        { "money",           PF_MONEY },
        { "vehicle_spawner", PF_VSPAWN },
        { "ped_spawner",     PF_PSPAWN },
        { "weapons",         PF_WEAPONS },
        { "wanted",          PF_WANTED },
    };
    p->features = PF_ALL;
    p->has_features = 0;
    JNode *f = json_get(r, "features");
    if (!f || f->t != J_OBJ) return;
    p->has_features = 1;
    p->features = 0;
    for (int i = 0; i < COUNT(table); i++)
        if (json_true(f, table[i].key)) p->features |= table[i].flag;
}

static uint32_t mod_feature_flag(const Mod *m) {
    switch (m->type) {
    case MT_CHECK:
    case MT_LIST:    return PF_MEMORY;
    case MT_INVITEM: return PF_MONEY;
    case MT_VSPAWN:  return PF_VSPAWN;
    case MT_PSPAWN:  return PF_PSPAWN;
    case MT_NCALL: {
        uint32_t flags = PF_NATIVEHOOK;
        for (int k = 0; k < m->nopt; k++) {
            for (int q = 0; q < m->opt[k].nstep; q++) {
                const NStep *st = &m->opt[k].step[q];
                if (st->script) flags |= PF_SCRIPT_HOOK;
                if (!st->special) continue;
                if (!strcmp(st->special, "stamina_max") || !strcmp(st->special, "stamina_restore"))
                    flags |= PF_STAMINA;
                else if (!strcmp(st->special, "cash_bindings") || !strcmp(st->special, "cash_redraw"))
                    flags |= PF_MONEY;
                else if (!strcmp(st->special, "wanted_clear") || !strcmp(st->special, "wanted_six"))
                    flags |= PF_WANTED;
                else if (!strcmp(st->special, "weapon_give"))
                    flags |= PF_WEAPONS;
                else if (!strcmp(st->special, "ped_nearby") || !strcmp(st->special, "ped_restore"))
                    flags |= PF_PSPAWN;
            }
        }
        return flags;
    }
    }
    return PF_ALL;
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
    p->status = json_str(r, "status", "verified");
    p->scaffold = !strcmp(p->status, "scaffold");
    p->base = parse_hex_u64(json_str(r, "base", "400000"));
    parse_layout(p, r);
    parse_features(p, r);

    JNode *verify = json_get(r, "verify");
    if (verify && verify->t == J_ARR) {
        p->verify = calloc(verify->nk + 1, sizeof(MemE));
        for (int i = 0; i < verify->nk; i++) {
            p->verify[i].off = parse_hex_u64(json_str(verify->kids[i], "offset", "0"));
            p->verify[i].len = parse_hex_bytes(json_str(verify->kids[i], "bytes", ""), &p->verify[i].on);
        }
        p->nverify = verify->nk;
    }
    JNode *vptrs = json_get(r, "verify_ptrs");
    if (vptrs && vptrs->t == J_ARR) {
        p->verify_ptrs = calloc(vptrs->nk + 1, sizeof(PtrCheck));
        for (int i = 0; i < vptrs->nk; i++) {
            p->verify_ptrs[i].off = parse_hex_u64(json_str(vptrs->kids[i], "offset", "0"));
            p->verify_ptrs[i].target = parse_hex_u64(json_str(vptrs->kids[i], "target", "0"));
        }
        p->nverify_ptrs = vptrs->nk;
    }
    JNode *nh = json_get(r, "nativehook");
    if (nh && pack_feature_on(p, PF_NATIVEHOOK)) {
        p->has_nh = 1;
        p->nh_got = p->base + parse_hex_u64(json_str(nh, "got", "0"));
        p->nh_cave = p->base + parse_hex_u64(json_str(nh, "cave", "0"));
        p->nh_mb = p->base + parse_hex_u64(json_str(nh, "mailbox", "0"));
        if (!pack_layout_check_data(p, p->nh_mb, 0x100)) {
            mods_log("! %s: nativehook mailbox is outside layout BSS scratch bounds", p->file);
            p->cave_conflict = 1;
        }
        if (p->layout.has_relro && p->layout.got_end > p->layout.got_start &&
            !addr_in_range(p->nh_got, 8, p->base + p->layout.got_start, p->base + p->layout.got_end)) {
            mods_log("! %s: nativehook GOT slot is outside layout GOT bounds", p->file);
            p->cave_conflict = 1;
        }
        if (json_str(nh, "script_hook", NULL)) p->nh_shook = p->base + parse_hex_u64(json_str(nh, "script_hook", "0"));
        if (json_str(nh, "script_cave", NULL)) p->nh_scave = p->base + parse_hex_u64(json_str(nh, "script_cave", "0"));
        caves_add_fixed(p);
    } else if (nh) {
        mods_log("- %s: nativehook disabled by profile features", p->file);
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
    if (mods && mods->t == J_ARR && mods->nk > 0) {
        g_mods = realloc(g_mods, (g_nmods + mods->nk) * sizeof(Mod));
        for (int i = 0; i < mods->nk; i++) {
            if (parse_mod(p, &g_mods[g_nmods], mods->kids[i], file)) continue;
            g_nmods++;
            added++;
        }
    }
    mods_log("Loaded %s: %s %s v%s (%s) - %d mods", file, p->id, p->name, p->version,
             p->scaffold ? "scaffold" : "verified", added);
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
    g_active_pack = 0;
    mods_session_reset();
}

static void rebase_u64(uint64_t *v, uint64_t old_base, uint64_t new_base) {
    if (*v) *v = (*v - old_base) + new_base;
}

void mods_set_base(uint64_t new_base) {
    if (!new_base) return;
    for (int i = 0; i < g_npacks; i++) {
        Pack *p = &g_packs[i];
        uint64_t old_base = p->base;
        if (new_base == old_base) continue;
        p->base = new_base;
        rebase_u64(&p->nh_got, old_base, new_base);
        rebase_u64(&p->nh_cave, old_base, new_base);
        rebase_u64(&p->nh_mb, old_base, new_base);
        rebase_u64(&p->nh_shook, old_base, new_base);
        rebase_u64(&p->nh_scave, old_base, new_base);
        rebase_u64(&p->thunk, old_base, new_base);
        rebase_u64(&p->cash_cave, old_base, new_base);
        for (int k = 0; k < p->ncave; k++) rebase_u64(&p->cave[k].addr, old_base, new_base);
        for (int m_i = 0; m_i < g_nmods; m_i++) {
            Mod *m = &g_mods[m_i];
            if (m->pack != p) continue;
            if (m->type == MT_INVITEM) {
                rebase_u64(&m->inv.hook, old_base, new_base);
                rebase_u64(&m->inv.table, old_base, new_base);
            } else if (m->type == MT_NCALL) {
                for (int k = 0; k < m->nopt; k++)
                    for (int q = 0; q < m->opt[k].nstep; q++)
                        if (!m->opt[k].step[q].special) rebase_u64(&m->opt[k].step[q].fn, old_base, new_base);
            } else if (m->type == MT_VSPAWN) {
                rebase_u64(&m->veh.spawn, old_base, new_base);
                rebase_u64(&m->veh.request, old_base, new_base);
                rebase_u64(&m->veh.ready_a, old_base, new_base);
                rebase_u64(&m->veh.ready_b, old_base, new_base);
                rebase_u64(&m->veh.release, old_base, new_base);
                rebase_u64(&m->veh.ctx, old_base, new_base);
                rebase_u64(&m->veh.archetypes, old_base, new_base);
                rebase_u64(&m->veh.last_vehicle, old_base, new_base);
                rebase_u64(&m->veh.player, old_base, new_base);
                rebase_u64(&m->veh.cheat_table, old_base, new_base);
                for (int k = 0; k < m->veh.ncheck; k++) rebase_u64(&m->veh.check[k].fn, old_base, new_base);
                if (m->place.batch) {
                    rebase_u64(&m->place.batch, old_base, new_base);
                    rebase_u64(&m->place.table, old_base, new_base);
                    rebase_u64(&m->place.pool, old_base, new_base);
                    rebase_u64(&m->place.lock, old_base, new_base);
                    rebase_u64(&m->place.lock_fn, old_base, new_base);
                    rebase_u64(&m->place.unlock_fn, old_base, new_base);
                    rebase_u64(&m->place.physics, old_base, new_base);
                    rebase_u64(&m->place.physics_sync, old_base, new_base);
                }
            }
        }
    }
    mods_session_reset();
}

static int detect_xom(const Pack *p, uint32_t pid) {
    unsigned char hdr[16];
    if (rpc_read(pid, p->base, hdr, sizeof hdr) != 0) return 0;
    for (size_t i = 0; i < sizeof hdr; i++)
        if (hdr[i] != 0) return 0;
    return 1;
}

static int is_text_offset(const Pack *p, uint64_t off) {
    if (p->layout.has_text && off < p->layout.text_cave_max) return 1;
    if (p->layout.has_relro && off < p->layout.relro_start) return 1;
    return 0;
}

void pack_verify_all(uint32_t pid) {
    for (int i = 0; i < g_npacks; i++) {
        Pack *p = &g_packs[i];
        p->xom = 0;
        if (p->scaffold || (!p->nverify && !p->nverify_ptrs)) {
            p->verified = 0;
            if (p->scaffold)
                mods_log("- %s: version %s is a scaffold profile (no verify signatures yet) - features disabled",
                         p->file, p->version);
            continue;
        }
        p->verified = 1;
        for (int k = 0; k < p->nverify; k++) {
            unsigned char cur[256];
            const MemE *v = &p->verify[k];
            if (v->len > (int)sizeof cur || rpc_read(pid, p->base + v->off, cur, v->len) || memcmp(cur, v->on, v->len))
                p->verified = -1;
        }
        for (int k = 0; k < p->nverify_ptrs; k++) {
            uint64_t ptr = 0;
            const PtrCheck *vp = &p->verify_ptrs[k];
            if (rpc_read(pid, p->base + vp->off, &ptr, sizeof ptr) || ptr != p->base + vp->target)
                p->verified = -1;
        }
        if (p->verified > 0 && detect_xom(p, pid)) {
            p->xom = 1;
            mods_log("! %s: execute-only .text (XOM) detected - .text writes blocked (data-only mode)", p->file);
        }
        mods_log(p->verified > 0 ? "✓ %s: game version %s confirmed%s"
                                 : "✗ %s: game is NOT version %s - mods blocked",
                 p->file, p->version, p->xom ? " (XOM data-only)" : "");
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
        if (p->xom && is_text_offset(p, m[i].off)) {
            mods_log("  ✗ write 0x%llX blocked (execute-only .text / XOM data-only mode)",
                     (unsigned long long)(p->base + m[i].off));
            return -1;
        }
        uint64_t addr = p->base + m[i].off;
        if (m[i].len <= (int)sizeof buf && rpc_read(pid, addr, buf, m[i].len) == 0 && !memcmp(buf, m[i].on, m[i].len)) {
            mods_log("  = 0x%llX already set (%d bytes)", (unsigned long long)addr, m[i].len);
            continue;
        }
        int r = m[i].oneshot ? rpc_write_raw(pid, addr, m[i].on, m[i].len)
                             : rpc_write_verified(pid, addr, m[i].on, m[i].len);
        if (r != 0) {
            mods_log("  ✗ write 0x%llX (%d bytes) %s - stopped, later entries NOT written", (unsigned long long)addr,
                     m[i].len, r == -2 ? "verify mismatch" : "failed");
            return -1;
        }
        mods_log(m[i].oneshot ? "  ✓ 0x%llX ← %d bytes (one-shot)" : "  ✓ 0x%llX ← %d bytes (verified)",
                 (unsigned long long)addr, m[i].len);
    }
    return 0;
}

/* Restores the "off" bytes, last entry first. only_if_on: skip entries that do not hold their "on" bytes. */
static int restore_entries(Pack *p, const MemE *m, int n, uint32_t pid, int only_if_on) {
    unsigned char buf[2048];
    for (int i = n - 1; i >= 0; i--) {
        if (m[i].oneshot || !m[i].offb || !memcmp(m[i].on, m[i].offb, m[i].len)) continue;   /* nothing to undo */
        if (p->xom && is_text_offset(p, m[i].off)) {
            mods_log("  ✗ restore 0x%llX blocked (execute-only .text / XOM data-only mode)",
                     (unsigned long long)(p->base + m[i].off));
            return -1;
        }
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
    if (m->pack->verified < 0 || m->pack->scaffold || !pack_feature_on(m->pack, mod_feature_flag(m))) {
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
    if (m->pack->scaffold) {
        mods_log("✗ %s: %s (v%s) is a scaffold profile - blocked", m->name, m->pack->file, m->pack->version);
        return -1;
    }
    if (m->pack->verified < 0) {
        mods_log("✗ %s: game version does not match %s (v%s) - blocked", m->name, m->pack->file, m->pack->version);
        return -1;
    }
    if (!pack_feature_on(m->pack, mod_feature_flag(m))) {
        mods_log("✗ %s: feature disabled in %s (v%s)", m->name, m->pack->file, m->pack->version);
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
    if (m->pack->scaffold) {
        mods_log("✗ %s: %s (v%s) is a scaffold profile - blocked", m->name, m->pack->file, m->pack->version);
        return -1;
    }
    if (m->pack->verified < 0) {
        mods_log("✗ %s: game does not match %s - blocked", m->name, m->pack->file);
        return -1;
    }
    if (!pack_feature_on(m->pack, mod_feature_flag(m))) {
        mods_log("✗ %s: feature disabled in %s (v%s)", m->name, m->pack->file, m->pack->version);
        return -1;
    }
    mods_log("■ disable %s", m->name);
    int r = restore_entries(m->pack, m->mem, m->nmem, pid, 0);
    mod_refresh(m, pid);
    return r;
}
