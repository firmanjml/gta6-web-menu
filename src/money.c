/* money.c: cash and home stash ("invitem" cards), and the experimental cash HUD redraw.
 *
 * The amounts are quantities of inventory items. An item is identified in the game's item table:
 *   G = [item_table], table = [G + 0xB0], count = u16 [G + 0xB8], 0x20 bytes per entry {u32 hash, ...}
 * Its instance is found with a temporary execution breakpoint inside the inventory sum callback ("hook"):
 * there r14 = the item's table entry + 8 and r10 = the instance. The quantity is the qword at
 * instance + 0x18. Before any read or write the instance is checked: its category, vtable and variant.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "ps5rpc.h"
#include "stubs/cash.h"
#include "stubs/cash_bindings.h"

/* item table */
#define ITEMS_TABLE     0xB0
#define ITEMS_COUNT     0xB8
#define ITEM_ENTRY_SIZE 0x20
#define ITEMS_MAX       4096
/* item instance */
#define INST_HEAD       0x48
#define INST_QUANTITY   0x18
#define INST_CATEGORY   0x38    /* pointer; the category hash is at +8 of what it points to */
#define INST_VARIANT    0x40
/* ps5debug register order: r14 is 1, r10 is 5 */
#define REG_R14 1
#define REG_R10 5
#define BREAK_TIMEOUT_MS 15000
#define BREAK_MAX_HITS   200
#define SIBLING_RANGE    0x100000u   /* a sibling's instance lies within this distance */

/* cash redraw: where its stubs may go (image offsets), and the globals it samples */
#define CASH_AREA          0x8F69400ULL
#define CASH_AREA_END      0x8F6A180ULL
#define CASH_BINDINGS_END  (CASH_AREA + 0x400)
#define CASH_GATE          0xC354F30ULL     /* u8: the event bridge is enabled */
#define CASH_MANAGER       0xDCECD10ULL     /* pointer: property manager */
#define CASH_EVENT_POOL    0xC3551F8ULL     /* pointer: event pool, capacity +0xC, used +0x10 */
#define CASH_ROUTES        (0x4F4 + 0x9A * 0x10)   /* in the manager: route count of the cash property */

const Stub cash_bindings_stub = { "cash binding stub", CASH_AREA, CASH_BINDINGS_END, cash_bindings_code,
                                  sizeof cash_bindings_code };

const unsigned char *mods_cash_stub(int *len) {
    *len = (int)sizeof cash_code;
    return cash_code;
}

/* ---------- definition ---------- */

/* file level: "cash_refresh" names the functions of the redraw and the place of its stub */
int money_parse_pack(Pack *p, JNode *root) {
    p->cash_refresh = json_get(root, "cash_refresh");
    if (!p->cash_refresh) return 0;
    uint64_t off = parse_hex_u64(json_str(p->cash_refresh, "cave", "0"));
    if (off < CASH_AREA || off > CASH_AREA_END - sizeof cash_code) return 0;   /* refused when it is run */
    if (cave_add(p, "cash refresh stub", p->base + off, sizeof cash_code) != 0) return -1;
    p->cash_cave = p->base + off;
    return 0;
}

int invitem_parse(Pack *p, Mod *m, JNode *j) {
    m->inv.hook = p->base + parse_hex_u64(json_str(j, "hook", "0"));
    m->inv.table = p->base + parse_hex_u64(json_str(j, "item_table", "0"));
    m->inv.item = parse_hex_u64(json_str(j, "item", "0"));
    m->inv.cat = parse_hex_u64(json_str(j, "item_category", "0"));
    m->inv.min = json_num(j, "min", 0);
    m->inv.max = json_num(j, "max", 999999999);
    m->inv.def = json_num(j, "default", 10000);
    m->inv.sibling = json_str(j, "sibling_of", NULL);
    if (m->inv.hook == p->base || m->inv.table == p->base || !m->inv.item || !m->inv.cat) {
        mods_log("! %s: invitem needs hook, item_table, item, item_category", m->name);
        return 1;
    }
    return 0;
}

/* ---------- locating the item instance ---------- */

static int instance_valid(const Mod *m, uint32_t pid, uint64_t inst) {
    unsigned char head[INST_HEAD];
    uint64_t category = 0, vtable = 0;
    uint32_t cat = 0, variant;
    if (!inst || rpc_read(pid, inst, head, sizeof head) != 0) return 0;
    memcpy(&vtable, head, 8);
    memcpy(&category, head + INST_CATEGORY, 8);
    memcpy(&variant, head + INST_VARIANT, 4);
    if (!category || rpc_read(pid, category + 8, &cat, 4) != 0 || cat != (uint32_t)m->inv.cat) return 0;
    if (m->inv.vtable && vtable != m->inv.vtable) return 0;
    if (m->inv.variant && variant != m->inv.variant) return 0;
    return 1;
}

static int instance_adopt(Mod *m, uint32_t pid, uint64_t inst) {
    m->inv.vtable = 0;
    m->inv.variant = 0;
    if (!instance_valid(m, pid, inst)) {
        mods_log("  ✗ instance 0x%llX failed the check", (unsigned long long)inst);
        return -1;
    }
    rpc_read(pid, inst, &m->inv.vtable, 8);
    rpc_read(pid, inst + INST_VARIANT, &m->inv.variant, 4);
    m->inv.inst = inst;
    mods_log("  ✓ instance 0x%llX", (unsigned long long)inst);
    return 0;
}

static int instance_locate(Mod *m, uint32_t pid);

/* The stash sits next to the cash: same vtable, category and variant, within SIBLING_RANGE of the other
 * card's instance, and there must be exactly one such candidate. */
static int instance_locate_sibling(Mod *m, uint32_t pid) {
    Mod *o = find_mod(m->pack, m->inv.sibling);
    if (!o || o->type != MT_INVITEM) {
        mods_log("  ✗ sibling mod \"%s\" missing", m->inv.sibling);
        return -1;
    }
    if (instance_locate(o, pid) != 0) return -1;
    const uint32_t span = 2 * SIBLING_RANGE + INST_HEAD;
    uint64_t base = o->inv.inst - SIBLING_RANGE, candidate = 0, category = 0;
    unsigned char *buf = malloc(span);
    int found = 0;
    if (!buf || rpc_read(pid, base, buf, span) != 0 || rpc_read(pid, o->inv.inst + INST_CATEGORY, &category, 8) != 0) {
        free(buf);
        mods_log("  ✗ cannot read around the sibling");
        return -1;
    }
    for (uint32_t k = 0; k + INST_HEAD <= span; k += 8) {
        uint64_t vtable, cat;
        uint32_t variant;
        memcpy(&vtable, buf + k, 8);
        memcpy(&cat, buf + k + INST_CATEGORY, 8);
        memcpy(&variant, buf + k + INST_VARIANT, 4);
        if (base + k == o->inv.inst) continue;
        if (vtable != o->inv.vtable || variant != o->inv.variant || cat != category) continue;
        candidate = base + k;
        found++;
    }
    free(buf);
    if (found != 1) {
        mods_log("  ✗ expected exactly 1 candidate next to %s, found %d", o->name, found);
        return -1;
    }
    return instance_adopt(m, pid, candidate);
}

static int instance_locate(Mod *m, uint32_t pid) {
    if (m->inv.inst && instance_valid(m, pid, m->inv.inst)) return 0;
    m->inv.inst = 0;
    if (m->inv.sibling) return instance_locate_sibling(m, pid);

    uint64_t items = 0, table = 0, entry = 0, inst = 0;
    uint16_t n = 0;
    if (rpc_read(pid, m->inv.table, &items, 8) || !items || rpc_read(pid, items + ITEMS_TABLE, &table, 8) ||
        rpc_read(pid, items + ITEMS_COUNT, &n, 2) || !table || !n || n > ITEMS_MAX) {
        mods_log("  ✗ item table not readable");
        return -1;
    }
    unsigned char *rows = malloc((size_t)n * ITEM_ENTRY_SIZE);
    if (rows && rpc_read(pid, table, rows, (uint32_t)n * ITEM_ENTRY_SIZE) == 0)
        for (int i = 0; i < n && !entry; i++) {
            uint32_t hash;
            memcpy(&hash, rows + ITEM_ENTRY_SIZE * i, 4);
            if (hash == (uint32_t)m->inv.item) entry = table + ITEM_ENTRY_SIZE * i;
        }
    free(rows);
    if (!entry) {
        mods_log("  ✗ item %08llX not in the item table", (unsigned long long)m->inv.item);
        return -1;
    }
    char err[96];
    mods_log("  locating item instance (breakpoint, up to 15 s)...");
    DWORD t0 = GetTickCount();
    int caught = rpc_bp_catch(pid, m->inv.hook, REG_R14, entry + 8, REG_R10, BREAK_TIMEOUT_MS, BREAK_MAX_HITS,
                              &inst, err, sizeof err);
    mods_log("  breakpoint done in %lu ms", (unsigned long)(GetTickCount() - t0));
    if (caught != 0) {
        mods_log("  ✗ %s", err);
        return -1;
    }
    return instance_adopt(m, pid, inst);
}

/* ---------- state and apply ---------- */

/* Reads the remembered instance only. It is never located here: that attaches the debugger, and doing so on
 * connect once froze the console. The instance is located when the user applies a value. */
void invitem_refresh(Mod *m, uint32_t pid) {
    uint64_t quantity = 0;
    if (m->inv.inst && instance_valid(m, pid, m->inv.inst) &&
        rpc_read(pid, m->inv.inst + INST_QUANTITY, &quantity, 8) == 0) {
        m->inv.cur = (double)(int64_t)quantity;
        m->status = ST_ON;
    } else {
        m->inv.inst = 0;
        m->status = ST_NA;
    }
}

int invitem_apply(Mod *m, uint32_t pid, double value) {
    if (value < m->inv.min) value = m->inv.min;
    if (value > m->inv.max) value = m->inv.max;
    /* always locate again before a write: cash and stash have the same type, and a remembered address can
     * come to belong to another item */
    m->inv.inst = 0;
    if (m->inv.sibling) {
        Mod *o = find_mod(m->pack, m->inv.sibling);
        if (o) o->inv.inst = 0;
    }
    if (instance_locate(m, pid) != 0) return -1;
    int64_t quantity = (int64_t)value;
    int r = rpc_write_verified(pid, m->inv.inst + INST_QUANTITY, &quantity, 8);
    mods_log(r == 0 ? "  ✓ quantity = %lld (verified)" : "  ✗ write failed (%lld)", (long long)quantity);
    return r;
}

const char *mod_money_text(const Mod *m, char *buf, int len) {
    char digits[32];
    int n = snprintf(digits, sizeof digits, "%lld", (long long)m->inv.cur), o = 0;
    buf[o++] = '$';
    for (int i = 0; i < n && o < len - 2; i++) {
        if (i && (n - i) % 3 == 0) buf[o++] = ',';
        buf[o++] = digits[i];
    }
    buf[o] = 0;
    return buf;
}

/* ---------- cash HUD redraw (experimental) ----------
 * An explicit action; setting a quantity never triggers it. All balances are read inside one game-thread
 * visit. "Event only" calls the emitter. "Run" also walks the live listener bindings under the native lock
 * and invokes their setter callbacks. */

/* Read-only samples around the call. They say nothing about whether the HUD consumed an event. */
static void cash_event_sample(Pack *p, uint32_t pid, const char *when) {
    unsigned char gate = 0;
    uint64_t manager = 0, pool = 0;
    uint32_t routes = 0, used = 0, cap = 0;
    if (rpc_read(pid, p->base + CASH_GATE, &gate, 1) || rpc_read(pid, p->base + CASH_MANAGER, &manager, 8) ||
        rpc_read(pid, p->base + CASH_EVENT_POOL, &pool, 8)) {
        mods_log("  cash event sample %s: globals unreadable", when);
        return;
    }
    int route_ok = manager && !rpc_read(pid, manager + CASH_ROUTES, &routes, 4);
    int pool_ok = pool && !rpc_read(pid, pool + 0xc, &cap, 4) && !rpc_read(pid, pool + 0x10, &used, 4);
    mods_log("  cash event sample %s: bridge %u, manager %s, routes %s%u, pool %s%u/%u", when, gate,
             manager ? "present" : "absent", route_ok ? "" : "unavailable/", routes,
             pool_ok ? "" : "unavailable/", used, cap);
}

static const char *bindings_status(uint64_t status) {
    switch (status) {
    case 1: return "dispatched";
    case 2: return "bridge disabled";
    case 3: return "property storage inactive";
    case 5: return "cash listener absent";
    case 6: return "routing scan limit";
    }
    return "unknown status";
}

/* steps "cash_redraw" (event only) and "cash_bindings" (the full refresh) */
int cash_step(Mod *m, uint32_t pid, const NStep *st) {
    Pack *p = m->pack;
    int bindings = !strcmp(st->special, "cash_bindings");
    if (!p->cash_refresh) {
        mods_log("  - cash redraw is not configured for this build");
        return -1;
    }
    if (!script_ready(p)) {
        mods_log("  - cash redraw skipped (build/script hook not verified)");
        return -1;
    }
    if (!p->cash_cave) {
        mods_log("  - cash redraw skipped (invalid stub location)");
        return -1;
    }
    static const char *const keys[] = { "player", "component", "total", "amount", "emit" };
    uint64_t args[7], out[8] = {0};
    for (int i = 0; i < COUNT(keys); i++) {
        uint64_t off = parse_hex_u64(json_str(p->cash_refresh, keys[i], "0"));
        if (!off) {
            mods_log("  - cash redraw skipped (missing %s)", keys[i]);
            return -1;
        }
        args[i] = p->base + off;
    }
    args[5] = p->base;
    args[6] = p->cash_cave;

    /* the refresh stub is always needed: the bindings stub calls into it */
    const Stub refresh = { "cash refresh stub", p->cash_cave - p->base, 0, cash_code,
                           sizeof cash_code };
    const Stub *entry = bindings ? &cash_bindings_stub : &refresh;
    int nargs = bindings ? 7 : 5, nret = bindings ? 8 : 5;
    cash_event_sample(p, pid, "before");
    if (stub_install(p, pid, &refresh) != 0 || script_stub_call(p, pid, entry, args, nargs, nret, out) != 0) {
        mods_log("  - cash redraw call did not complete");
        return -1;
    }
    cash_event_sample(p, pid, "after");

    /* out: inventory found, -, wallet, stash, -, bindings status, accepted mask, listeners */
    if (bindings && out[5] == 4) {
        mods_log("  - cash bindings: property manager absent");
        return -1;
    }
    if (out[0] != 1) {
        mods_log("  - cash redraw found no player inventory");
        return -1;
    }
    if (bindings)
        mods_log("  cash bindings: %s; listeners %llu; accepted combined=%u wallet=%u stash=%u other=%u",
                 bindings_status(out[5]), (unsigned long long)out[7], !!(out[6] & 1), !!(out[6] & 2), !!(out[6] & 4),
                 !!(out[6] & 8));
    mods_log("  cash refresh call completed (wallet %lld, stash %lld); HUD redraw unconfirmed", (long long)out[2],
             (long long)out[3]);
    return bindings && (out[5] != 1 || !(out[6] & 2)) ? -1 : 0;
}
