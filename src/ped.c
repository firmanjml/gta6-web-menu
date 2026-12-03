/* ped.c: ped models ("pspawn" card: create a ped and become it), "Become a nearby ped" and "Return to
 * original character".
 *
 * Switching runs in the ped switch stub (tools/stub/ped_switch.c) on the script thread. The target is chosen here
 * from memory reads; the stub repeats the identity and component checks under the script lock before it
 * builds the real reference and calls the game's change-player function.
 *
 * Creating goes through the game's own creation queue: a job block is allocated with the game's allocator,
 * the creation adapter (tools/stub/ped_create.c) queues it, and the engine calls back into the adapter with
 * the new entity. That exact entity, not the nearest ped, becomes the switch target.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "game.h"
#include "ps5rpc.h"
#include "ped.h"
#include "stubs/ped_switch.h"
#include "stubs/ped_create.h"

#define NEARBY_RADIUS    30.0f
#define NEARBY_MAX       8          /* candidates tried, nearest first */
#define CREATE_WAIT_MS   10000      /* for the engine's entity callback */
#define CREATE_POLL_MS   20

/* The first bytes of each game function the switch stub calls, from the supported eboot. */
static const Sig ped_signatures[] = {
    {0x8962F0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x48,0x8b,0x05,0xa0,0x3c,0xb5,0x09}},
    {0x6CCC70, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x48,0x8b,0x0d,0x20,0xd3,0xd1,0x09}},
    {0x6C7C7A0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x48,0x8b,0x05,0xf0,0xd7,0x76,0x03}},
    {0x1050, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x50,0x44,0x8b,0x6f,0x1c,0x4c,0x8b,0x3f,0x4c,0x8b,0x67}},
    {0x1000, {0x48,0x8b,0x07,0x4c,0x8b,0x47,0x08,0xff,0x4f,0x18,0x75,0x37,0x49,0x89,0xc1,0x48,0x8d,0x70,0xff,0x48,0xc7,0xc1,0xff,0xff}},
    {0x226D0, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x3a,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0x61}},
    {0x11360, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x3a,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0xd1}},
    {0x62F170, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x34,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0xc1}},
    {0x8DB50, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x3a,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0xe1}},
    {0x113B0, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x3a,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0x81}},
};

/* The first bytes of each game function the creation adapter calls, from the supported eboot. */
static const Sig ped_create_signatures[] = {
    {0x2AF2290, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x81,0xec,0x30,0x02,0x00,0x00,0x4c,0x8b,0x25,0xff,0x7c,0x8f}},
    {0x5D0100, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x64,0x48,0x8b,0x04,0x25,0x00,0x00,0x00,0x00,0x48,0x89,0xf3,0x49}},
    {0x3A4CA0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x83,0xec,0x20,0x4c,0x8b,0x3d,0xf2,0x52,0x04,0x0a,0x49,0x8b}},
};

/* the last 16 bytes of a creation descriptor */
static const unsigned char ped_create_tail[16] = {0xff,0xff,0x01,0x00,0x00,0x00,0x00,0x00,0xff,0xff,0x01,0x00,0xff,0xff,0xff,0xff};

const Stub ped_switch_stub = { "ped switch stub", PED_CAVE, PED_CAVE_LIMIT, ped_switch_code, sizeof ped_switch_code };
const Stub ped_create_stub = { "ped creation adapter", PC_CAVE, PC_LIMIT, ped_create_code, sizeof ped_create_code };

const unsigned char *mods_ped_stub(int *len) {
    *len = (int)sizeof ped_switch_code;
    return ped_switch_code;
}

int ped_parse(Pack *p, Mod *m, JNode *j) {
    if (!p->has_nh || !p->nh_shook || !p->nh_scave) {
        mods_log("! %s: pspawn needs nativehook with script_hook/script_cave", m->name);
        return 1;
    }
    return spawn_parse_models(m, j, "peds");
}

/* ---------- switching ---------- */

/* the outcome goes to the card (shown on the page) and to the log */
static int ped_result(Mod *m, const char *text, int ok) {
    snprintf(m->rtext, sizeof m->rtext, "%s", text);
    m->status = ST_ON;
    mods_log("  %s", text);
    return ok ? 0 : -1;
}

typedef struct { uint64_t ptr; uint32_t handle; float distance; } Candidate;   /* distance is squared */

/* the peds within NEARBY_RADIUS of the player, nearest first; -1 = the pool cannot be read */
static int nearby_peds(uint32_t pid, const Player *pl, Candidate *pick) {
    float px, py, pz;
    entity_pos(pl->ent, &px, &py, &pz);
    if (!pos_ok(px) || !pos_ok(py) || !pos_ok(pz)) return -2;
    uint32_t *state = malloc((size_t)pl->cap * 4);
    if (!state || rpc_read(pid, pl->controls, state, pl->cap * 4)) {
        free(state);
        return -1;
    }
    int npick = 0;
    unsigned active = 0, unreadable = 0, wrong_type = 0, wrong_id = 0, bad_pos = 0, outside = 0, in_range = 0;
    for (uint32_t i = 0; i < pl->cap; i++) {
        uint64_t ptr = pl->objects + (uint64_t)i * pl->stride;
        unsigned char ent[ENT_HEAD];
        uint32_t id = 0;
        float x, y, z;
        if (ptr == pl->ptr || (~state[i] & pl->mask)) continue;
        active++;
        if (rpc_read(pid, ptr, ent, sizeof ent)) { unreadable++; continue; }
        memcpy(&id, ent + ENT_ID, 4);
        if (ent[ENT_TYPE] != ENT_TYPE_PED) { wrong_type++; continue; }
        if (ID_SLOT(id) != i || !ID_IS_PED(id)) { wrong_id++; continue; }
        entity_pos(ent, &x, &y, &z);
        if (!pos_ok(x) || !pos_ok(y) || !pos_ok(z)) { bad_pos++; continue; }
        float dx = x - px, dy = y - py, dz = z - pz, d = dx * dx + dy * dy + dz * dz;
        if (!(d <= NEARBY_RADIUS * NEARBY_RADIUS)) { outside++; continue; }
        in_range++;
        /* insert into the sorted list, dropping the farthest when it is full */
        int k = npick;
        if (k == NEARBY_MAX) {
            if (d >= pick[NEARBY_MAX - 1].distance) continue;
            k = NEARBY_MAX - 1;
        } else {
            npick++;
        }
        while (k > 0 && d < pick[k - 1].distance) {
            pick[k] = pick[k - 1];
            k--;
        }
        pick[k].ptr = ptr;
        pick[k].handle = (state[i] & HANDLE_NATIVE) | i;   /* the pool generation, not the component id */
        pick[k].distance = d;
    }
    free(state);
    mods_log("  ped scan: %u active others, %u unreadable, %u wrong type, %u bad component IDs, %u bad positions, "
             "%u outside 30m, %u nearby", active, unreadable, wrong_type, wrong_id, bad_pos, outside, in_range);
    mods_log("  player position: %.2f %.2f %.2f; selected %d candidates", px, py, pz, npick);
    return npick;
}

/* restore: back to the original character. created: switch to this ped (just created); 0 = a nearby one. */
static int ped_switch(Mod *m, uint32_t pid, int restore, uint64_t created) {
    Pack *p = m->pack;
    uint64_t bad = 0;
    if (!script_ready(p)) return ped_result(m, "Build not verified", 0);
    if (!signatures_match(p, pid, ped_signatures, COUNT(ped_signatures), &bad)) {
        mods_log("  x ped helper signature differs at module offset %llX", (unsigned long long)bad);
        return ped_result(m, "Ped build check failed", 0);
    }
    Player pl;
    switch (player_read(p, pid, &pl, 1)) {
    case PLAYER_OK:       break;
    case PLAYER_NONE:     return ped_result(m, "No player in story mode", 0);
    case PLAYER_INACTIVE: return ped_result(m, "Current ped slot inactive", 0);
    default:              return ped_result(m, "Ped pool invalid", 0);
    }
    uint32_t player_handle = (pl.state & HANDLE_NATIVE) | pl.slot;
    mods_log("  ped pool: capacity %u, stride %X, active mask %X; player component %X, pool handle %X",
             pl.cap, pl.stride, pl.mask, pl.id, player_handle);

    Candidate pick[NEARBY_MAX];
    int npick = 1;
    if (restore) {
        if (p->ped_pid != pid || !p->ped_original) return ped_result(m, "No original character saved", 0);
        if (pl.ptr == p->ped_original && player_handle == p->ped_original_handle)
            return ped_result(m, "Already original character", 1);
        pick[0] = (Candidate){ p->ped_original, p->ped_original_handle, 0 };
    } else if (created) {
        uint32_t state = 0;
        if (created < pl.objects || (created - pl.objects) % pl.stride || (created - pl.objects) / pl.stride >= pl.cap)
            return ped_result(m, "Created ped not in pool", 0);
        uint32_t slot = (uint32_t)((created - pl.objects) / pl.stride);
        if (rpc_read(pid, pl.controls + slot * 4, &state, 4) || (~state & pl.mask))
            return ped_result(m, "Created ped inactive", 0);
        pick[0] = (Candidate){ created, (state & HANDLE_NATIVE) | slot, 0 };
    } else {
        npick = nearby_peds(pid, &pl, pick);
        if (npick == -2) return ped_result(m, "Player position invalid", 0);
        if (npick == -1) return ped_result(m, "Ped pool unreadable", 0);
        if (npick == 0) return ped_result(m, "No nearby ped within 30 m", 0);
    }

    if (stub_install(p, pid, &ped_switch_stub) != 0 || nc_ensure_script_hook(p, pid) != 0)
        return ped_result(m, "Ped hook not installed", 0);
    for (int i = 0; i < npick; i++) {
        uint64_t args[4] = { p->base, pick[i].handle, pl.ptr, pick[i].ptr }, out[6] = {0};
        mods_log("  ped target handle %X (%s), flags 0 0 0", pick[i].handle, restore ? "original" : "nearby");
        /* Remember the original before the call too: a call that times out can still complete later. */
        if (!restore && (!p->ped_original || p->ped_pid != pid)) {
            p->ped_original = pl.ptr;
            p->ped_original_handle = player_handle;
            p->ped_pid = pid;
        }
        if (nc_call(p, pid, p->base + PED_CAVE, args, 4, 6, out, MB_GO_SCRIPT, 1) != 0)
            return ped_result(m, "Ped call did not complete", 0);
        if (out[0] == PED_SWITCH_OK && out[1] == pl.ptr && out[2] == pick[i].ptr && out[3] == player_handle &&
            out[4] == pick[i].handle) {
            uint64_t now = 0;
            if (rpc_read(pid, p->base + GAME_PLAYER, &now, 8) || now != pick[i].ptr)
                return ped_result(m, "Player change unconfirmed", 0);
            return ped_result(m, restore ? "Original character restored" : "Player changed", 1);
        }
        mods_log("  ped refused: status %llu, detail %llu", (unsigned long long)out[0], (unsigned long long)out[5]);
        if (out[0] == PED_COMPONENTS || out[0] == PED_STALE || out[0] == PED_IN_VEHICLE) continue;   /* try the next */
        return ped_result(m, out[0] == PED_REJECTED ? "Switch rejected by game" : "Ped validation failed", 0);
    }
    return ped_result(m, restore ? "Original unavailable/on vehicle" : "No compatible on-foot ped", 0);
}

/* steps "ped_nearby" and "ped_restore" */
int ped_step(Mod *m, uint32_t pid, const NStep *st) {
    return ped_switch(m, pid, !strcmp(st->special, "ped_restore"), 0);
}

/* ---------- creating ---------- */

static void put32(unsigned char *b, unsigned off, uint32_t v) { memcpy(b + off, &v, 4); }
static void put64(unsigned char *b, unsigned off, uint64_t v) { memcpy(b + off, &v, 8); }

/* an ordinary game function on the script thread, through the call stub (the model request stays in place) */
static int script_call(Pack *p, uint32_t pid, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t *out) {
    uint64_t args[2] = { a0, a1 };
    return thunk_call(p, pid, fn, args, 2, out, MB_GO_SCRIPT);
}

/* Fills the job block: header, creation descriptor, callbacks. block = its address in the game. */
static void build_job(unsigned char *b, Pack *p, uint64_t block, uint32_t model, const unsigned char *player_ent,
                      const float *pos) {
    uint64_t cave = p->base + PC_CAVE;
    put64(b, 0, p->base);
    put32(b, 20, 1);
    put64(b, 32, block);

    unsigned char *d = b + PC_DESC;
    d[0] = 1;
    put32(d, 4, 7);
    d[8] = 6;
    put32(d, 12, model);
    memcpy(d + 0x10, player_ent + ENT_MATRIX, 48);   /* the player's orientation */
    memcpy(d + 0x40, pos, 16);
    d[0x61] = d[0x62] = d[0x63] = d[0x64] = d[0x6d] = d[0x73] = 1;
    put64(d, 0x78, 0xdffffffffULL);
    put64(d, 0xa4, 0x10);
    put32(d, 0x10c, ID_NONE);
    put64(d, 0x128, 0xffffffff0001ffffULL);
    memcpy(d + 0x15c, ped_create_tail, 16);

    /* The first closure captures the exact entity the engine delivers. Its copy and destructor callbacks
     * retain and release this heap block. The others are empty except an unconditional ready predicate. */
    unsigned char *cb = b + PC_CALLBACKS;
    put64(cb, 0, block + 32);
    put64(cb, 8, cave + PC_CREATED);
    put64(cb, 16, cave + PC_COPY);
    put64(cb, 24, cave + PC_DROP);
    put64(cb, 0x48, cave + PC_READY);
}

/* opts: 1 = spawn and become (the only mode) */
int ped_run(Mod *m, uint32_t pid, int idx, int opts) {
    Pack *p = m->pack;
    Mod *sm = find_mod_of_type(p, MT_VSPAWN);   /* the spawner card holds the streaming addresses */
    if (idx < 0 || idx >= m->spawn.nmodel || opts != 1) return -1;
    m->spawn.sel = idx;
    m->spawn.ms = 0;
    if (p->verified != 1) return spawn_fail(m, VS_BUILD_MISMATCH);
    /* both the creation and the switch are validated before any game call */
    if (!signatures_match(p, pid, ped_create_signatures, COUNT(ped_create_signatures), NULL)) {
        mods_log("  x ped creation helper signature differs");
        return spawn_fail(m, VS_BUILD_MISMATCH);
    }
    if (!signatures_match(p, pid, ped_signatures, COUNT(ped_signatures), NULL)) return spawn_fail(m, VS_BUILD_MISMATCH);
    if (!sm) return spawn_fail(m, VS_ERROR);
    if (spawn_claim() != 0) return spawn_fail(m, VS_BUSY);

    const Model *vm = &m->spawn.model[idx];
    uint64_t cave = p->base + PC_CAVE, ped = 0, block = 0, now = 0, model = 0, out[1] = {0};
    uint32_t handle = 0;
    int rc = -1, loaded = -2, uncertain = 0;
    unsigned char player_ent[ENT_HEAD], job[PC_SIZE] = {0};
    m->spawn.result = VS_NONE;
    spawn_phase(m, VS_PREPARING);
    mods_log("  model: %s; spawn and become (raw creation queue)", vm->display ? vm->display : vm->model);

    if (p->cave_conflict) goto done;
    loaded = model_load(sm, m, pid, vm->hash, &ped, &handle);
    if (loaded != 1) goto done;
    if (stub_install(p, pid, &ped_create_stub) != 0 || nc_ensure_script_hook(p, pid) != 0) goto done;
    if (rpc_read(pid, p->base + GAME_PLAYER, &now, 8) || now != ped ||
        rpc_read(pid, ped, player_ent, sizeof player_ent)) {
        mods_log("  x player changed while loading the model");
        goto done;
    }
    float x, y, z, fwd[3];
    entity_pos(player_ent, &x, &y, &z);
    memcpy(fwd, player_ent + ENT_FORWARD, sizeof fwd);
    float len2 = fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2];
    if (!pos_ok(x) || !pos_ok(y) || !pos_ok(z) || !(len2 > 0.5f && len2 < 1.5f)) {
        mods_log("  x player position/orientation invalid");
        goto done;
    }
    if (rpc_read(pid, model_scratch(p) + 8, &model, 8)) goto done;   /* the model id as the streamer encoded it */
    if (script_call(p, pid, p->base + PC_ALLOC, PC_SIZE, 16, &block) != 0 || !block) goto done;

    float pos[4] = { x + 1.5f * fwd[0], y + 1.5f * fwd[1], z + 0.15f, 0 };   /* just in front of the player */
    build_job(job, p, block, (uint32_t)model, player_ent, pos);
    if (rpc_write_verified(pid, block, job, sizeof job)) {
        script_call(p, pid, p->base + PC_FREE, block, 0, out);
        block = 0;
        goto done;
    }
    uint64_t queue[3] = { p->base, 0, block };
    spawn_phase(m, VS_SPAWNING);
    if (nc_call(p, pid, cave, queue, 3, 1, out, MB_GO_SCRIPT, 1) != 0) {
        uncertain = 1;
        goto done;
    }
    if ((uint32_t)out[0] == 0xffffffff) {
        mods_log("  x creation queue rejected the model");
        goto done;
    }
    mods_log("  ped creation queued; waiting for the engine's entity callback");

    /* the adapter stores the entity at block + 8 and a status at block + 16 */
    DWORD t0 = GetTickCount();
    uint32_t status = 0;
    uint64_t created = 0;
    for (;;) {
        unsigned char result[32];
        if (rpc_read(pid, block, result, sizeof result)) goto done;
        memcpy(&created, result + 8, 8);
        memcpy(&status, result + 16, 4);
        if (status || GetTickCount() - t0 >= CREATE_WAIT_MS) break;
        Sleep(CREATE_POLL_MS);
    }
    if (status != 1 || !created) {
        mods_log("  x creation not confirmed within 10 s; a pending job may still complete later");
        m->spawn.result = VS_OK_UNCONFIRMED;
        goto done;
    }
    mods_log("  ped creation callback received; validating the new character");
    if (ped_switch(m, pid, 0, created) != 0) {
        mods_log("  x ped was created, but character switch was refused");
        m->spawn.result = VS_OK_UNCONFIRMED;
        goto done;
    }
    m->spawn.result = VS_OK;
    rc = 0;
    mods_log("  selected model created and current player verified");

done:
    if (block && !uncertain && rpc_connected()) {   /* drop this program's reference to the job block */
        uint64_t drop[3] = { p->base, 1, block };
        if (nc_call(p, pid, cave, drop, 3, 1, out, MB_GO_SCRIPT, 1) != 0)
            mods_log("  ped job host reference retained after uncertain cleanup");
    }
    if (uncertain) mods_log("  ped creation call uncertain; result storage retained for a possible late callback");
    if (loaded >= -1) model_finish(sm, m, pid);
    if (m->spawn.result == VS_NONE) m->spawn.result = rpc_connected() ? VS_ERROR : VS_NOT_PICKED_UP;
    spawn_phase(m, VS_IDLE);
    spawn_done();
    return rc;
}
