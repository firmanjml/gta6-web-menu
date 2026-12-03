/* stamina.c: unlimited stamina (part of "Invincible + stamina").
 *
 * The stamina values live in encoded modifier records, 0x44 bytes each, that belong to a component of the
 * player's ped. The game sums them every frame, so raising one record raises the maximum:
 *
 *   component = pool base + slot * stride, with slot looked up from the ped's id (see stamina_records)
 *   records   = count at component + 0x1C, array at component + 0x20
 *   a record  = current part (+0x04, key +0x08), base (+0x0C, key +0x10), cap (+0x14, key +0x18),
 *               scale (+0x1C, key +0x20); each value is a float scrambled with its key
 *
 * One record is re-encoded with its own keys. A reload rebuilds the records.
 *
 * The original words of that record are kept inside the game, in unused bss at the end of the image
 * (STAMINA_SAVE): {u64 record address, u32 original +0x0C, u32 original +0x14}. So "off" still works after
 * this program was restarted, and the game clears it when it closes.
 */
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "game.h"
#include "ps5rpc.h"

/* image offsets */
#define STAMINA_SLOT_STRIDE 0xDCECE4CULL    /* u32: multiplier of the slot table index */
#define STAMINA_SLOT_TABLE  0xDCECE58ULL    /* pointer: u16 component slot per ped */
#define STAMINA_COMPONENTS  0xDCECE68ULL    /* pointer: component pool base at +0x440, stride at +0x448 */
#define STAMINA_SAVE        0xE7C7FF0ULL

#define COMPONENT_STRIDE 0xD8
#define REC_SIZE         0x44
#define REC_MAX          16
#define REC_CURRENT      0x04
#define REC_BASE         0x0C
#define REC_CAP          0x14
#define RECOMPUTE_MS     400    /* the game needs a few frames to recompute the maximum */

typedef struct { uint64_t addr; uint32_t base, cap; } Saved;   /* what STAMINA_SAVE holds */

static void nolog(const char *fmt, ...) { (void)fmt; }

/* ---- record encoding ---- */
static uint32_t rol(uint32_t x, unsigned c) { c &= 31; return c ? (x << c) | (x >> (32 - c)) : x; }
static uint32_t ror(uint32_t x, unsigned c) { return rol(x, 32 - (c & 31)); }
static uint32_t word(const unsigned char *r, int off) { uint32_t v; memcpy(&v, r + off, 4); return v; }
static float    as_float(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }
static uint32_t as_bits(float f) { uint32_t bits; memcpy(&bits, &f, 4); return bits; }

static float dec_base(const unsigned char *r) {
    uint32_t k = ror(word(r, 0x10), 18);
    return as_float(~ror(rol(word(r, REC_BASE) ^ k, (k & 0xF) + 3), 16));
}
static float dec_cap(const unsigned char *r) {
    uint32_t k = ror(word(r, 0x18), 17);
    return as_float(~rol(ror(word(r, REC_CAP) ^ k, 16), (k & 0xF) + 4));
}
static float dec_scale(const unsigned char *r) {
    uint32_t k = ror(word(r, 0x20), 17);
    return as_float(~ror(rol(word(r, 0x1C) ^ k, (k & 0xF) + 5), 16));
}
static uint32_t enc_base(const unsigned char *r, float v) {
    uint32_t k = ror(word(r, 0x10), 18);
    return ror(rol(~as_bits(v), 16), (k & 0xF) + 3) ^ k;
}
static uint32_t enc_cap(const unsigned char *r, float v) {
    uint32_t k = ror(word(r, 0x18), 17);
    return rol(ror(~as_bits(v), (k & 0xF) + 4), 16) ^ k;
}
static uint32_t enc_current(const unsigned char *r, float v) {
    uint32_t k = ror(word(r, 0x08), 18);
    return rol(ror(~as_bits(v), (k & 0xF) + 2), 16) ^ k;
}

/* Finds the player's stamina modifier records (read only). quiet: no log lines (the state read on connect). */
static int stamina_records(Pack *p, uint32_t pid, uint64_t *arr_out, uint32_t *cnt_out, int quiet) {
    void (*say)(const char *, ...) = quiet ? nolog : mods_log;
    uint64_t ped = 0, slots = 0, components = 0, base = 0, stride = 0, arr = 0, owner = 0;
    uint32_t id = 0, slot_stride = 0, cnt = 0;
    uint16_t slot = 0;
    if (rpc_read(pid, p->base + GAME_PLAYER, &ped, 8) || !ped || rpc_read(pid, ped + ENT_ID, &id, 4)) {
        say("  x stamina: player ped not readable");
        return -1;
    }
    if (!ID_IS_PED(id)) {
        say("  x stamina: unexpected ped id %X", id);
        return -1;
    }
    if (rpc_read(pid, p->base + STAMINA_SLOT_STRIDE, &slot_stride, 4) ||
        rpc_read(pid, p->base + STAMINA_SLOT_TABLE, &slots, 8) ||
        rpc_read(pid, p->base + STAMINA_COMPONENTS, &components, 8))
        return -1;
    if (rpc_read(pid, slots + ((uint64_t)ID_SLOT(id) * slot_stride + 0x44) * 2, &slot, 2) || slot == 0xFFFF) {
        say("  x stamina: no component");
        return -1;
    }
    if (rpc_read(pid, components + 0x440, &base, 8) || rpc_read(pid, components + 0x448, &stride, 8) ||
        !base || stride != COMPONENT_STRIDE) {
        say("  x stamina: component pool changed (stride %llX)", (unsigned long long)stride);
        return -1;
    }
    uint64_t comp = base + slot * stride;
    if (rpc_read(pid, comp + 8, &owner, 8) || owner != ped) {
        say("  x stamina: component does not belong to the player");
        return -1;
    }
    if (rpc_read(pid, comp + 0x1C, &cnt, 4) || rpc_read(pid, comp + 0x20, &arr, 8) ||
        cnt < 1 || cnt > REC_MAX || !arr) {
        say("  x stamina: no modifier records");
        return -1;
    }
    *arr_out = arr;
    *cnt_out = cnt;
    return 0;
}

/* ON when the record saved at STAMINA_SAVE is still one of the player's records and is still raised */
int stamina_state(Pack *p, uint32_t pid) {
    Saved sv = {0};
    uint64_t arr = 0;
    uint32_t cnt = 0, cur = 0;
    if (rpc_read(pid, p->base + STAMINA_SAVE, &sv, sizeof sv)) return ST_ERR;
    if (!sv.addr) return ST_OFF;
    if (stamina_records(p, pid, &arr, &cnt, 1)) return ST_NA;
    if (sv.addr < arr || sv.addr >= arr + (uint64_t)cnt * REC_SIZE || (sv.addr - arr) % REC_SIZE)
        return ST_OFF;   /* the records were rebuilt (reload) */
    if (rpc_read(pid, sv.addr + REC_BASE, &cur, 4)) return ST_ERR;
    return cur != sv.base ? ST_ON : ST_OFF;
}

static int stamina_restore(Pack *p, uint32_t pid, unsigned char rec[][REC_SIZE], uint64_t arr, uint32_t cnt, Saved sv) {
    const Saved none = {0};
    if (!sv.addr) {
        mods_log("  - stamina: nothing saved to restore (a reload already resets it)");
        return 0;
    }
    for (uint32_t i = 0; i < cnt; i++) {
        if (arr + i * REC_SIZE != sv.addr) continue;
        unsigned char *r = rec[i];
        memcpy(r + REC_BASE, &sv.base, 4);
        memcpy(r + REC_CAP, &sv.cap, 4);
        /* the current part goes back to its normal full value (otherwise it stays raised until drained) */
        float full = dec_base(r) * dec_scale(r);
        if (full > dec_cap(r)) full = dec_cap(r);
        uint32_t current = enc_current(r, full);
        if (rpc_write_verified(pid, sv.addr + REC_BASE, &sv.base, 4) ||
            rpc_write_verified(pid, sv.addr + REC_CAP, &sv.cap, 4) ||
            rpc_write_verified(pid, sv.addr + REC_CURRENT, &current, 4))
            return -1;
        rpc_write_verified(pid, p->base + STAMINA_SAVE, &none, sizeof none);
        mods_log("  ✓ stamina record restored (base/cap %.0f/%.0f, full %.1f)", dec_base(r), dec_cap(r), full);
        return 0;
    }
    rpc_write_verified(pid, p->base + STAMINA_SAVE, &none, sizeof none);
    mods_log("  - stamina: records were rebuilt (reload), nothing to restore");
    return 0;
}

static int stamina_raise(Pack *p, uint32_t pid, unsigned char rec[][REC_SIZE], uint64_t arr, uint32_t cnt, Saved sv,
                         float value) {
    /* the record with the highest cap among those that decode to sane values */
    int best = -1;
    float best_cap = -1;
    for (uint32_t i = 0; i < cnt; i++) {
        float cap = dec_cap(rec[i]), base = dec_base(rec[i]);
        if (base == base && cap == cap && base > 0 && base < 1e6f && cap > best_cap) {
            best_cap = cap;
            best = (int)i;
        }
    }
    if (best < 0) {
        mods_log("  x stamina: records do not decode");
        return -1;
    }
    unsigned char *r = rec[best];
    uint64_t addr = arr + (uint64_t)best * REC_SIZE;
    if (dec_base(r) >= value - 1) {
        mods_log("  = stamina already raised");
        return 0;
    }
    float scale = dec_scale(r);
    if (!(scale > 0 && scale <= 4)) scale = 1;
    uint32_t base = enc_base(r, value), cap = enc_cap(r, value);
    uint32_t current = enc_current(r, value * scale);   /* fill the current part to its new maximum at once */
    if (sv.addr != addr) {
        sv.addr = addr;
        sv.base = word(r, REC_BASE);
        sv.cap = word(r, REC_CAP);
        if (rpc_write_verified(pid, p->base + STAMINA_SAVE, &sv, sizeof sv)) {
            mods_log("  x stamina: could not save the original");
            return -1;
        }
    }
    if (rpc_write_verified(pid, addr + REC_BASE, &base, 4) || rpc_write_verified(pid, addr + REC_CAP, &cap, 4) ||
        rpc_write_verified(pid, addr + REC_CURRENT, &current, 4)) {
        mods_log("  x stamina: write failed");
        return -1;
    }
    mods_log("  ✓ stamina record %d: base/cap %.0f/%.0f -> %.0f (verified)", best, dec_base(r), dec_cap(r), value);
    Sleep(RECOMPUTE_MS);   /* before the following "fill" step uses the new maximum */
    return 0;
}

/* steps "stamina_max" (value = the new maximum) and "stamina_restore" */
int stamina_step(Mod *m, uint32_t pid, const NStep *st) {
    Pack *p = m->pack;
    static unsigned char rec[REC_MAX][REC_SIZE];
    uint64_t arr = 0;
    uint32_t cnt = 0;
    Saved sv = {0};
    if (stamina_records(p, pid, &arr, &cnt, 0)) return -1;
    if (rpc_read(pid, arr, rec, cnt * REC_SIZE)) return -1;
    if (rpc_read(pid, p->base + STAMINA_SAVE, &sv, sizeof sv)) return -1;
    if (!strcmp(st->special, "stamina_restore")) return stamina_restore(p, pid, rec, arr, cnt, sv);
    return stamina_raise(p, pid, rec, arr, cnt, sv, (float)st->sval);
}
