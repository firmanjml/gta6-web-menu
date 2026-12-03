/* wanted.c: wanted level "None" and six stars.
 *
 * Both run in a stub on the script thread (tools/stub/wanted_clear.c, wanted_six.c). The stub does the
 * work under the script lock and reports what it saw; this file checks the game before the call and reads
 * the result back afterwards, and only then reports success.
 */
#include <stdio.h>
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "game.h"
#include "ps5rpc.h"
#include "wanted.h"
#include "stubs/wanted_clear.h"
#include "stubs/wanted_six.h"

/* the player's wanted component (its address comes back from the stubs) */
#define WANTED_OWNER       0x08     /* u64: the ped it belongs to; the low 4 bits are flags */
#define WANTED_LEVEL       0x5EF8   /* two u32: points, stars */
#define WANTED_SEARCH      0x56C0   /* three search records ... */
#define WANTED_SEARCH_STEP 0x1E0
#define WANTED_SEARCH_READ 0xE0     /* ... of which this much is read: incident handle +0, flags +0x7E, +0xDE */
#define WANTED_REPORTS     0x5F81   /* u8 witness report count, one per bank ... */
#define WANTED_REPORT_STEP 0x2290
#define SIX_READBACK_MS    2000
#define SIX_POLL_MS        25

/* The first bytes of each game function the clear stub calls, from the supported eboot. */
static const Sig wanted_clear_signatures[] = {
    {0x53ACD60, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0xd8,0x01,0x00,0x00,0x48,0x8b,0x05,0x2d}},
    {0x6BBAD60, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x53,0x48,0x83,0xec,0x18,0x4c,0x8b,0x3d,0x34,0xf2,0x82,0x03,0x48,0x89,0xfb,0x49}},
    {0x2F549C0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x48,0x89,0xfb,0x8b,0xbf,0x50,0xc7}},
    {0x55529C0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x18,0x4c,0x8b,0x2d,0xb0,0xaa,0xdc,0x06}},
    {0x27626B0, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x23,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0x81}},
    {0x8962F0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x48,0x8b,0x05,0xa0,0x3c,0xb5,0x09}},
    {0x6CCC70, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x48,0x8b,0x0d,0x20,0xd3,0xd1,0x09}},
    {0x1050, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x50,0x44,0x8b,0x6f,0x1c,0x4c,0x8b,0x3f,0x4c,0x8b,0x67}},
    {0x1000, {0x48,0x8b,0x07,0x4c,0x8b,0x47,0x08,0xff,0x4f,0x18,0x75,0x37,0x49,0x89,0xc1,0x48,0x8d,0x70,0xff,0x48,0xc7,0xc1,0xff,0xff}},
    {0x5553480, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x50,0x89,0x7d,0xd4,0x48,0x8d,0x3d,0x98,0x87,0x78,0x08}},
    {0x5548510, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0x88,0x00,0x00,0x00,0x8b,0x07,0x4c,0x8b}},
    {0x2CBD3F0, {0xb9,0xe4,0xc1,0x0f,0xa0,0x41,0xb8,0x17,0x00,0x00,0x00,0x48,0xba,0xff,0xff,0x01,0x00,0x10,0x00,0x00,0x00,0xc4,0xe2,0x79}},
};

/* The first bytes of each game function the six-star stub calls, from the supported eboot. */
static const Sig wanted_six_signatures[] = {
    {0x3DC8D60, {0x55,0x48,0x89,0xe5,0x41,0x56,0x53,0x89,0xfb,0x85,0xff,0x0f,0x88,0x89,0x00,0x00,0x00,0xbf,0x06,0x00,0x00,0x00,0x89,0x1d}},
    {0x3DC8E60, {0x8b,0x15,0xf2,0xcd,0xd5,0x08,0x31,0xc0,0x85,0xd2,0x0f,0x84,0xa1,0x00,0x00,0x00,0x89,0xf9,0xff,0xca,0xc1,0xe9,0x10,0x31}},
    {0x53ACD60, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0xd8,0x01,0x00,0x00,0x48,0x8b,0x05,0x2d}},
    {0x27626B0, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x23,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0x81}},
    {0x1050, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x50,0x44,0x8b,0x6f,0x1c,0x4c,0x8b,0x3f,0x4c,0x8b,0x67}},
    {0x1000, {0x48,0x8b,0x07,0x4c,0x8b,0x47,0x08,0xff,0x4f,0x18,0x75,0x37,0x49,0x89,0xc1,0x48,0x8d,0x70,0xff,0x48,0xc7,0xc1,0xff,0xff}}
};

const Stub wanted_clear_stub = { "wanted clear stub", WC_CAVE, WC_LIMIT, wanted_clear_code, sizeof wanted_clear_code };
const Stub wanted_six_stub = { "six-star stub", WS_CAVE, WS_LIMIT, wanted_six_code, sizeof wanted_six_code };

/* ---------- six stars ---------- */

/* step "wanted_six": raises the active star limit to the sixth threshold and sets six stars */
int wanted_six_step(Mod *m, uint32_t pid, const NStep *st) {
    (void)st;
    Pack *p = m->pack;
    uint64_t player = 0;
    if (!script_ready(p)) return -1;
    if (!signatures_match(p, pid, wanted_six_signatures, COUNT(wanted_six_signatures), NULL)) {
        mods_log("  x six stars: helper signature mismatch");
        return -1;
    }
    if (rpc_read(pid, p->base + GAME_PLAYER, &player, 8) || !player) {
        mods_log("  x six stars: no player in story mode");
        return -1;
    }
    /* out: status, sixth threshold, point ceiling, -, -, player, wanted component, max level */
    uint64_t args[2] = { p->base, player }, out[8] = {0};
    if (script_stub_call(p, pid, &wanted_six_stub, args, 2, 8, out) != 0) {
        snprintf(m->rtext, sizeof m->rtext, "Six stars unconfirmed");
        mods_log("  x six stars: script call unconfirmed");
        return -1;
    }
    uint64_t threshold = out[1], ceiling = out[2], component = out[6], max_level = out[7];
    mods_log("  six stars: status %llu, threshold %llu, point ceiling %llu, max level %llu", (unsigned long long)out[0],
             (unsigned long long)threshold, (unsigned long long)ceiling, (unsigned long long)max_level);
    if (out[0] != WS_SUBMITTED || !threshold || ceiling < threshold || max_level < 6 || out[5] != player ||
        !component) {
        snprintf(m->rtext, sizeof m->rtext, "Six stars not verified");
        return -1;
    }
    /* the engine applies the level on a later frame: read it back until it shows */
    DWORD started = GetTickCount();
    do {
        uint64_t now = 0, owner = 0;
        uint32_t level[2] = {0}, cap = 0;   /* points, stars */
        if (rpc_read(pid, p->base + GAME_PLAYER, &now, 8) || now != player ||
            rpc_read(pid, component + WANTED_OWNER, &owner, 8) || (owner & ~15ULL) != player ||
            rpc_read(pid, component + WANTED_LEVEL, level, sizeof level) ||
            rpc_read(pid, p->base + WS_ACTIVE_CAP, &cap, 4))
            break;
        if (level[1] == 6 && level[0] >= threshold && cap >= threshold) {
            snprintf(m->rtext, sizeof m->rtext, "6 stars verified");
            m->status = ST_ON;
            mods_log("  six stars verified: %u stars, %u points; point ceiling %u", level[1], level[0], cap);
            return 0;
        }
        Sleep(SIX_POLL_MS);
    } while (GetTickCount() - started < SIX_READBACK_MS);
    snprintf(m->rtext, sizeof m->rtext, "Six stars unconfirmed");
    mods_log("  x six stars: engine did not reach six stars within readback window");
    return -1;
}

/* ---------- None ---------- */

/* Empty incident handles do not mean the appearance was forgotten: the consumers test two profile flags per
 * search record and a report count in each of three banks. Read only. Returns 0 when all are clear. */
static int recognition_clear(uint32_t pid, uint64_t component) {
    unsigned flags = 0, reports = 0;
    for (unsigned i = 0; i < 3; i++) {
        unsigned char rec[WANTED_SEARCH_READ], count;
        uint32_t incident = 0;
        if (rpc_read(pid, component + WANTED_SEARCH + i * WANTED_SEARCH_STEP, rec, sizeof rec) ||
            rpc_read(pid, component + WANTED_REPORTS + i * WANTED_REPORT_STEP, &count, 1)) {
            mods_log("  x wanted clear: recognition readback unreadable");
            return -1;
        }
        memcpy(&incident, rec, 4);
        if (incident != ID_NONE) {
            mods_log("  x wanted clear: search record changed during readback");
            return -1;
        }
        flags += (rec[0x7e] != 0) + (rec[0xde] != 0);
        reports += count;
    }
    mods_log("  local appearance flags remaining %u/6; witness reports %u", flags, reports);
    return flags || reports ? 1 : 0;
}

/* step "wanted_clear": clears the stars and the game's search and recognition records */
int wanted_clear_step(Mod *m, uint32_t pid, const NStep *st) {
    (void)st;
    Pack *p = m->pack;
    uint64_t bad = 0;
    if (!script_ready(p)) {
        mods_log("  x wanted clear: build/script entry not verified");
        return -1;
    }
    if (!signatures_match(p, pid, wanted_clear_signatures, COUNT(wanted_clear_signatures), &bad)) {
        mods_log("  x wanted clear: helper signature differs at %llX", (unsigned long long)bad);
        return -1;
    }
    Player pl;
    switch (player_read(p, pid, &pl, 1)) {
    case PLAYER_OK:       break;
    case PLAYER_NONE:     mods_log("  x wanted clear: no player in story mode"); return -1;
    case PLAYER_IDENTITY: mods_log("  x wanted clear: invalid player identity"); return -1;
    default:              mods_log("  x wanted clear: player pool invalid"); return -1;
    }
    /* the recognition map keeps all upper control bits, unlike the script handle used by ped switching */
    uint32_t handle = (pl.state & HANDLE_FULL) | pl.slot;

    /* out: status, stars before, points before, stars after, points after,
     *      records left (low byte) and associations (above), wanted component, player */
    uint64_t args[3] = { p->base, pl.ptr, handle }, out[8] = {0};
    if (script_stub_call(p, pid, &wanted_clear_stub, args, 3, 8, out) != 0) {
        mods_log("  x wanted clear: script call did not complete; reset unconfirmed");
        return -1;
    }
    uint64_t component = out[6];
    if (out[0] != WC_OK && out[0] != WC_UNCONFIRMED) {
        mods_log("  x wanted clear: reset not verified (status %llu)", (unsigned long long)out[0]);
        return -1;
    }
    mods_log("  wanted reset: stars %llu -> %llu, points %llu -> %llu; stored search records remaining %llu/3",
             (unsigned long long)out[1], (unsigned long long)out[3], (unsigned long long)out[2],
             (unsigned long long)out[4], (unsigned long long)(out[5] & 0xff));
    mods_log("  tracked recognition associations: %s", (out[5] >> 8) ? "still present" : "none reported");
    if (out[0] != WC_OK || out[3] || out[4] || out[5] || !component || out[7] != pl.ptr) {
        mods_log("  x wanted clear: reset not verified (status %llu)", (unsigned long long)out[0]);
        return -1;
    }

    int left = recognition_clear(pid, component);
    if (left < 0) return -1;
    /* and nothing moved under us: same player, same pool slot and generation, zero level */
    uint64_t now = 0, owner = 0, pool = 0;
    uint32_t state = 0, level[2];
    if (left || rpc_read(pid, component + WANTED_OWNER, &owner, 8) || (owner & ~15ULL) != pl.ptr ||
        rpc_read(pid, component + WANTED_LEVEL, level, sizeof level) || level[0] || level[1] ||
        rpc_read(pid, p->base + GAME_PED_POOL, &pool, 8) || pool != pl.pool ||
        rpc_read(pid, pl.controls + (uint64_t)pl.slot * 4, &state, 4) || (~state & pl.mask) ||
        ((state & HANDLE_FULL) | pl.slot) != handle ||
        rpc_read(pid, p->base + GAME_PLAYER, &now, 8) || now != pl.ptr) {
        mods_log("  x wanted clear: recognition reset not verified after readback");
        return -1;
    }
    mods_log("  wanted clear: zero stars/points, empty search records verified; local appearance/report state clear "
             "and tracked lookup empty; appearance HUD effect needs console testing");
    return 0;
}
