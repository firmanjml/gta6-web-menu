/* vehicle.c: the vehicle spawner ("vspawn" card), and the model loading the ped card shares with it.
 *
 * Model loading follows XeMo's Basic Menu (basic-menu-src, src/Engine.cpp: LookupModel, StartSpawn, StepSpawn):
 *   model = archetype map lookup of the 64-bit model hash          (memory reads only)
 *   StreamRequest(&req, &model, StreamCtx, 0, 9, 1, 0, aux)        request the model
 *   wait until (req & 0x3FFF) && StreamReadyA(&req) && StreamReadyB(&req), at most timeout_ms
 *   LastCheatVeh = none; SpawnVehicle(hash)                        the game's own cheat spawn, at the player
 *   StreamRelease(&req)                                            on success AND on timeout
 * These are ordinary functions, so they go through the call stub (thunk_call in nativecall.c).
 *
 * Scratch memory: the request handle must stay at one address from the request to the release. It lives in
 * mailbox arg slots 10..15 (mailbox +0x90..+0xBF, see Scratch below): stub calls use slots 0..8 only and are
 * sent with keep_tail, and no other card can run while a spawn is in flight.
 * If a spawn was cut off before its release (this program or the connection died), the next spawn finds the
 * marker and releases that request first.
 */
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "game.h"
#include "ps5rpc.h"
#include "stubs/batch.h"

#define SCRATCH_AT     0x90         /* mailbox offset of the scratch block */
#define SCRATCH_MAGIC  0x4E505356u  /* 'VSPN' */
#define REQUEST_LIVE   0x3FFF       /* bits of the request handle that are set while it is live */
#define NO_VEHICLE     0x1FFFFu
#define READY_POLL_MS  30           /* every other frame or so: the spawn follows the moment the model is ready */
#define HANDLE_POLL_MS 20
#define HANDLE_POLLS   30           /* up to 600 ms for the game to record the new vehicle */

typedef struct {
    uint64_t request;               /* u16 request handle */
    uint64_t model;                 /* u32 model id */
    unsigned char aux[16];
    uint64_t hash;
    uint32_t magic, pad;
} Scratch;

static volatile int spawn_active;

const unsigned char *mods_vs_batch(int *len) {
    *len = (int)sizeof batch_code;
    return batch_code;
}

uint64_t model_scratch(const Pack *p) {
    return p->nh_mb + SCRATCH_AT;
}

void spawn_phase(Mod *m, int phase) {
    m->spawn.phase = phase;
    mods_progress(m);
}

int spawn_fail(Mod *m, int result) {
    m->spawn.result = result;
    mods_progress(m);
    return -1;
}

int spawn_claim(void) {
    return __sync_lock_test_and_set(&spawn_active, 1) ? -1 : 0;
}

void spawn_done(void) {
    __sync_lock_release(&spawn_active);
}

/* ---------- definition ---------- */

/* reads the model list ("vehicles" or "peds") of a spawn card */
int spawn_parse_models(Mod *m, JNode *j, const char *key) {
    m->spawn.timeout = (int)json_num(j, "timeout_ms", 6000);
    if (m->spawn.timeout < 500 || m->spawn.timeout > 60000) return 1;
    JNode *list = json_get(j, key);
    if (!list || list->t != J_ARR || !list->nk) {
        mods_log("! %s: needs a \"%s\" list", m->name, key);
        return 1;
    }
    m->spawn.model = calloc(list->nk, sizeof(Model));
    for (int i = 0; i < list->nk; i++) {
        Model *v = &m->spawn.model[m->spawn.nmodel];
        v->model = json_str(list->kids[i], "model", NULL);
        v->display = json_str(list->kids[i], "display", NULL);
        v->group = json_str(list->kids[i], "group", NULL);
        v->hash = parse_hex_u64(json_str(list->kids[i], "hash", "0"));
        if (!v->model || !v->hash) {
            mods_log("! %s: model %d needs model and hash", m->name, i);
            return 1;
        }
        m->spawn.nmodel++;
    }
    m->spawn.sel = -1;
    return 0;
}

/* fills the addresses named by keys[] from j, relative to the pack's base; all are required */
static int parse_addresses(Pack *p, Mod *m, JNode *j, const char *const *keys, uint64_t *const *dst, int n,
                           const char *block) {
    for (int i = 0; i < n; i++) {
        uint64_t v = parse_hex_u64(json_str(j, keys[i], "0"));
        if (!v) {
            mods_log("! %s: %s needs \"%s\"", m->name, block, keys[i]);
            return 1;
        }
        *dst[i] = p->base + v;
    }
    return 0;
}

int vehicle_parse(Pack *p, Mod *m, JNode *j) {
    if (!p->has_nh) {
        mods_log("! %s: vspawn needs nativehook in the file", m->name);
        return 1;
    }
    static const char *const keys[] = { "thunk", "spawn", "request", "ready_a", "ready_b", "release", "stream_ctx",
                                        "archetype_map", "last_cheat_vehicle", "player_ped", "cheat_table" };
    uint64_t thunk = 0;
    uint64_t *const dst[] = { &thunk, &m->veh.spawn, &m->veh.request, &m->veh.ready_a, &m->veh.ready_b,
                              &m->veh.release, &m->veh.ctx, &m->veh.archetypes, &m->veh.last_vehicle,
                              &m->veh.player, &m->veh.cheat_table };
    if (parse_addresses(p, m, j, keys, dst, COUNT(keys), "vspawn")) return 1;
    if (cave_add(p, "call stub", thunk, THUNK_LEN) != 0) return 1;
    p->thunk = thunk;

    JNode *cc = json_get(j, "cheat_check");
    for (int i = 0; cc && cc->t == J_ARR && i < cc->nk && m->veh.ncheck < COUNT(m->veh.check); i++) {
        int idx = (int)json_num(cc->kids[i], "index", -1);
        uint64_t fn = parse_hex_u64(json_str(cc->kids[i], "fn", "0"));
        if (idx < 0 || idx > 15 || !fn) return 1;
        m->veh.check[m->veh.ncheck].index = idx;
        m->veh.check[m->veh.ncheck].fn = p->base + fn;
        m->veh.ncheck++;
    }

    JNode *pl = json_get(j, "place");   /* optional: move the spawned vehicle in front of the player */
    if (pl) {
        static const char *const pkeys[] = { "batch", "table", "vehicle_pool", "script_lock", "lock_fn",
                                             "unlock_fn", "veh_physics", "veh_physics_sync" };
        uint64_t *const pdst[] = { &m->place.batch, &m->place.table, &m->place.pool, &m->place.lock,
                                   &m->place.lock_fn, &m->place.unlock_fn, &m->place.physics,
                                   &m->place.physics_sync };
        if (parse_addresses(p, m, pl, pkeys, pdst, COUNT(pkeys), "place")) return 1;
        m->place.vt_set_matrix = parse_hex_u64(json_str(pl, "vt_set_matrix", "0"));
        m->place.distance = (float)json_num(pl, "distance", 6);
        m->place.lift = (float)json_num(pl, "lift", 0.5);
        if (!m->place.vt_set_matrix || cave_add(p, "batch stub", m->place.batch, sizeof batch_code) != 0) {
            mods_log("! %s: bad place block", m->name);
            return 1;
        }
    }
    return spawn_parse_models(m, j, "vehicles");
}

/* ---------- model lookup and loading ---------- */

/* Basic Menu LookupModel: 0 = found, 1 = not a model of this game build, -1 = the map cannot be read.
 * A bucket (0x58 bytes) has a key/value table, an overflow array of 16-byte entries, and an exclusion list. */
static int model_lookup(Mod *sm, uint32_t pid, uint64_t hash, uint32_t *model) {
    uint64_t map = sm->veh.archetypes, keys, vals, excluded, overflow;
    uint32_t buckets = 0, n, nexcluded, v = 0;
    uint16_t noverflow;
    unsigned char bucket[0x58];
    int found = 0;
    if (rpc_read(pid, map + 4, &buckets, 4) != 0 || !buckets) return -1;
    if (rpc_read(pid, map + 8 + (hash % buckets) * sizeof bucket, bucket, sizeof bucket) != 0) return -1;
    memcpy(&n, bucket + 4, 4);
    memcpy(&keys, bucket + 8, 8);
    memcpy(&vals, bucket + 0x18, 8);
    memcpy(&nexcluded, bucket + 0x24, 4);
    memcpy(&excluded, bucket + 0x28, 8);
    memcpy(&overflow, bucket + 0x48, 8);
    memcpy(&noverflow, bucket + 0x50, 2);

    if (n && n <= 0x10000 && keys && vals) {
        uint64_t *k = malloc(8ull * n);
        uint32_t *vv = malloc(4ull * n);
        if (k && vv && rpc_read(pid, keys, k, 8 * n) == 0 && rpc_read(pid, vals, vv, 4 * n) == 0)
            for (uint32_t i = 0; i < n && !found; i++)
                if (k[i] == hash) {
                    v = vv[i];
                    found = 1;
                }
        free(k);
        free(vv);
    }
    if (!found && overflow && noverflow) {
        unsigned char *e = malloc(16u * noverflow);
        if (e && rpc_read(pid, overflow, e, 16u * noverflow) == 0)
            for (uint32_t i = 0; i < noverflow && !found; i++) {
                uint64_t key;
                memcpy(&key, e + 16 * i, 8);
                if (key == hash) {
                    memcpy(&v, e + 16 * i + 8, 4);
                    found = 1;
                }
            }
        free(e);
    }
    if (!found) return 1;
    if (nexcluded && nexcluded <= 0x10000 && excluded) {
        uint32_t *x = malloc(4ull * nexcluded);
        int hit = 0;
        if (x && rpc_read(pid, excluded, x, 4 * nexcluded) == 0)
            for (uint32_t i = 0; i < nexcluded; i++)
                if (((v ^ x[i]) & 0x3FFFFF) == 0) hit = 1;
        free(x);
        if (hit) return 1;
    }
    *model = v;
    return 0;
}

static void scratch_clear(Pack *p, uint32_t pid) {
    Scratch zero = {0};
    rpc_write_raw(pid, model_scratch(p), &zero, sizeof zero);
}

/* releases the request in the scratch block (if it holds one) and clears the block.
 * -1 = the release call did not run */
static int model_release(Mod *sm, uint32_t pid) {
    Pack *p = sm->pack;
    uint64_t scr = model_scratch(p);
    Scratch zero = {0};
    uint16_t req = 0;
    if (rpc_read(pid, scr, &req, 2) != 0) return -1;
    if (req & REQUEST_LIVE) {
        if (thunk_call(p, pid, sm->veh.release, &scr, 1, NULL, MB_GO_PAD) != 0) {
            mods_log("  x the model request could not be released now; the next spawn releases it");
            return -1;
        }
        mods_log("  model request released");
    }
    return rpc_write_raw(pid, scr, &zero, sizeof zero) != 0 ? -1 : 0;
}

/* Steps 1-5 of the model load. sm = the spawner card, which holds the streaming addresses; m = the card
 * that shows progress and gets the result (the same card for a vehicle, the ped card for a ped).
 * Returns  1 = model loaded      (a request is live: the caller must call model_finish)
 *          0 = timed out         (result set; a request is live: call model_finish)
 *         -1 = broke off after the request was made (result set; call model_finish)
 *         -2 = stopped before any request was made  (result set; nothing to release) */
int model_load(Mod *sm, Mod *m, uint32_t pid, uint64_t hash, uint64_t *ped_out, uint32_t *handle_out) {
    Pack *p = sm->pack;
    uint64_t scr = model_scratch(p);

    /* 1. the checks Basic Menu makes before it touches anything: its cheat table entries, and a player ped */
    uint64_t table[16], ped = 0;
    uint32_t handle = 0;
    if (rpc_read(pid, sm->veh.cheat_table, table, sizeof table) != 0) {
        mods_log("  x cheat table not readable");
        m->spawn.result = VS_BUILD_MISMATCH;
        return -2;
    }
    for (int i = 0; i < sm->veh.ncheck; i++) {
        if (table[sm->veh.check[i].index] == sm->veh.check[i].fn) continue;
        mods_log("  x cheat table mismatch: not the supported game build");
        m->spawn.result = VS_BUILD_MISMATCH;
        return -2;
    }
    if (rpc_read(pid, sm->veh.player, &ped, 8) != 0 || !ped || rpc_read(pid, ped + ENT_ID, &handle, 4) != 0) {
        mods_log("  - no player yet: load into story mode first");
        m->spawn.result = VS_NOT_IN_GAME;
        return -2;
    }
    *ped_out = ped;
    *handle_out = handle;

    /* 2. model hash -> model id */
    uint32_t model = 0;
    int lookup = model_lookup(sm, pid, hash, &model);
    if (!rpc_connected()) {
        m->spawn.result = VS_ERROR;
        return -2;
    }
    if (lookup != 0) {
        mods_log(lookup > 0 ? "  x the game does not know this model" : "  x model table not readable");
        m->spawn.result = lookup > 0 ? VS_UNKNOWN_MODEL : VS_ERROR;
        return -2;
    }

    /* 3. hook and call stub, then a request left over from a spawn that was cut off */
    Scratch s;
    if (nc_ensure_hook(p, pid) != 0 || thunk_ensure(p, pid) != 0 || rpc_read(pid, scr, &s, sizeof s) != 0) {
        m->spawn.result = VS_ERROR;
        return -2;
    }
    if (s.magic == SCRATCH_MAGIC && (s.request & REQUEST_LIVE)) {
        mods_log("  releasing a request left by an interrupted spawn");
        if (model_release(sm, pid) != 0) {
            m->spawn.result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR;
            return -2;
        }
    }

    /* 4. request the model */
    memset(&s, 0, sizeof s);
    s.model = model;
    s.hash = hash;
    s.magic = SCRATCH_MAGIC;
    if (rpc_write_verified(pid, scr, &s, sizeof s) != 0) {
        mods_log("  x could not prepare the request");
        m->spawn.result = VS_ERROR;
        return -2;
    }
    spawn_phase(m, VS_LOADING);
    uint64_t request_args[8] = { scr, scr + 8, sm->veh.ctx, 0, 9, 1, 0, scr + 0x10 };
    if (thunk_call(p, pid, sm->veh.request, request_args, 8, NULL, MB_GO_PAD) != 0) {
        scratch_clear(p, pid);   /* the request never ran: nothing to release */
        m->spawn.result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR;
        return -2;
    }

    /* 5. wait until both ready checks pass, or the timeout */
    int loaded = 0, broken = 0;
    DWORD t0 = GetTickCount();
    for (;;) {
        uint16_t req = 0;
        uint64_t ready_a = 0, ready_b = 0;
        if (rpc_read(pid, scr, &req, 2) != 0) { broken = 1; break; }
        if (req & REQUEST_LIVE) {
            if (thunk_call(p, pid, sm->veh.ready_a, &scr, 1, &ready_a, MB_GO_PAD) != 0) { broken = 1; break; }
            if ((ready_a & 0xFF) && thunk_call(p, pid, sm->veh.ready_b, &scr, 1, &ready_b, MB_GO_PAD) != 0) {
                broken = 1;
                break;
            }
            if ((ready_a & 0xFF) && (ready_b & 0xFF)) { loaded = 1; break; }
        }
        m->spawn.ms = GetTickCount() - t0;
        mods_progress(m);
        if (m->spawn.ms >= (unsigned)m->spawn.timeout) break;
        Sleep(READY_POLL_MS);
    }
    m->spawn.ms = GetTickCount() - t0;
    if (loaded) return 1;
    if (broken) {
        m->spawn.result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR;
        return -1;
    }
    mods_log("  x the model did not load within %d ms", m->spawn.timeout);
    m->spawn.result = VS_TIMEOUT;
    return 0;
}

/* always release: after a spawn, after a timeout, and after an error if the game still answers */
void model_finish(Mod *sm, Mod *m, uint32_t pid) {
    spawn_phase(m, VS_RELEASING);
    if (rpc_connected()) model_release(sm, pid);
}

/* ---------- placing a spawned vehicle ----------
 * The game's cheat spawn leaves the vehicle hanging in the air above the player (seen on a console). This
 * moves it in front of the player, the way Basic Menu v1.1 moves entities (src/Engine.cpp: ResolveVehicle,
 * GetPos, SetPos):
 *   vehicle object = pool base + slot * stride, checked by its handle at ENT_ID            (memory reads)
 *   move           = lock(script lock); vtable[set matrix](entity, matrix, 1, 1, 0);
 *                    physics = VehPhysics(handle); if (physics) VehPhysicsSync(physics); unlock
 * The lock, the three calls and the unlock have to happen in one game-thread visit, so they go through the
 * batch stub (tools/stub/batch.c): the call table sits in unused bss, the 64-byte matrix in mailbox arg
 * slots 8..15. That is why this runs after the model request was released (it uses the same slots).
 * If anything does not look as expected, nothing is called and the vehicle stays where the game put it.
 *
 * Returns 0 = moved, 1 = left where it is (logged why), -1 = the call did not run. */
static int vehicle_place(Mod *m, uint32_t pid, uint64_t ped, uint32_t handle) {
    Pack *p = m->pack;
    if (!m->place.batch) return 1;

    uint64_t pool = 0, objects = 0, vtable = 0, set_matrix = 0;
    uint32_t stride, cap, slot = ID_SLOT(handle), id = 0;
    unsigned char head[0x10], veh_ent[ENT_HEAD], ped_ent[ENT_HEAD];
    if (rpc_read(pid, m->place.pool, &pool, 8) != 0 || !pool || rpc_read(pid, pool, head, sizeof head) != 0) {
        mods_log("  - not moved: vehicle pool not readable");
        return 1;
    }
    memcpy(&objects, head + POOL_OBJECTS, 8);
    memcpy(&stride, head + POOL_STRIDE, 4);
    memcpy(&cap, head + POOL_CAPACITY, 4);
    if (!objects || !stride || stride > 0x10000 || slot >= cap) {
        mods_log("  - not moved: vehicle handle outside the pool");
        return 1;
    }
    uint64_t veh = objects + (uint64_t)slot * stride;
    if (rpc_read(pid, veh, veh_ent, sizeof veh_ent) != 0) {
        mods_log("  - not moved: vehicle object not readable");
        return 1;
    }
    memcpy(&id, veh_ent + ENT_ID, 4);
    memcpy(&vtable, veh_ent + ENT_VTABLE, 8);
    if (id != handle) {
        mods_log("  - not moved: the pool slot does not hold this vehicle");
        return 1;
    }
    /* Basic Menu syncs the vehicle physics only for vehicles */
    int ncalls = veh_ent[ENT_TYPE] == ENT_TYPE_VEHICLE ? 3 : 1;
    if (vtable < p->base || vtable >= p->nh_mb || rpc_read(pid, vtable + m->place.vt_set_matrix, &set_matrix, 8) != 0 ||
        set_matrix < p->base + 0x1000 || set_matrix >= p->nh_cave) {
        mods_log("  - not moved: unexpected vehicle function table");
        return 1;
    }
    if (rpc_read(pid, ped, ped_ent, sizeof ped_ent) != 0) {
        mods_log("  - not moved: player not readable");
        return 1;
    }

    float px, py, pz, vx, vy, vz, fwd[3], matrix[16];
    entity_pos(ped_ent, &px, &py, &pz);
    entity_pos(veh_ent, &vx, &vy, &vz);
    memcpy(fwd, ped_ent + ENT_FORWARD, sizeof fwd);
    memcpy(matrix, veh_ent + ENT_MATRIX, sizeof matrix);
    float len2 = fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2];
    if (!pos_ok(px) || !pos_ok(py) || !pos_ok(pz) || !pos_ok(vx) || !pos_ok(vy) || !pos_ok(vz) ||
        !(len2 > 0.5f && len2 < 1.5f)) {
        mods_log("  - not moved: positions do not look right");
        return 1;
    }
    float tx = px + m->place.distance * fwd[0], ty = py + m->place.distance * fwd[1], tz = pz + m->place.lift;
    int sx = (int)(tx / 32.0f), sy = (int)(ty / 32.0f);
    int16_t sector[2] = { (int16_t)sx, (int16_t)sy };
    matrix[12] = tx - 32.0f * sx;
    matrix[13] = ty - 32.0f * sy;
    matrix[14] = tz;
    memcpy(&matrix[15], sector, 4);
    mods_log("  vehicle is at %.1f %.1f %.1f, you are at %.1f %.1f %.1f", vx, vy, vz, px, py, pz);

    if (code_install(p, pid, m->place.batch, batch_code, (int)sizeof batch_code, "batch stub") != 0) return 1;
    /* three entries of {fn, a0..a4, flags}; see tools/stub/batch.c for the flags */
    uint64_t table[21] = {
        set_matrix, veh, p->nh_mb + 0x80, 1, 1, 0, 0,   /* set matrix (entity, matrix, 1, 1, 0) */
        m->place.physics, handle, 0, 0, 0, 0, 0,        /* physics = VehPhysics(handle) */
        m->place.physics_sync, 0, 0, 0, 0, 0, 3 };      /* VehPhysicsSync(physics), skipped when null */
    if (rpc_write_verified(pid, m->place.table, table, sizeof table) != 0) {
        mods_log("  - not moved: could not write the call table");
        return 1;
    }
    uint64_t args[16] = { m->place.table, (uint64_t)ncalls, m->place.lock, m->place.lock_fn, m->place.unlock_fn };
    uint64_t out[2] = {0};
    memcpy(&args[8], matrix, sizeof matrix);
    int called = nc_call(p, pid, m->place.batch, args, 16, 2, out, MB_GO_PAD, 0);
    /* the matrix sat in the arg slots the model request uses as scratch: clear them, so the next spawn
     * cannot mistake matrix bytes for a leftover request */
    if (rpc_connected()) scratch_clear(p, pid);
    if (called != 0) return -1;

    Sleep(40);   /* a frame or two; the move already ran, this read is only for the log line */
    if (rpc_read(pid, veh, veh_ent, sizeof veh_ent) == 0) {
        entity_pos(veh_ent, &vx, &vy, &vz);
        mods_log("  ✓ moved in front of you: now at %.1f %.1f %.1f (%d calls ran)", vx, vy, vz, (int)out[1]);
    }
    return 0;
}

/* ---------- the spawn ---------- */

int vehicle_run(Mod *m, uint32_t pid, int idx) {
    Pack *p = m->pack;
    if (idx < 0 || idx >= m->spawn.nmodel) return -1;
    if (spawn_claim() != 0) {
        mods_log("  x a spawn is already running");
        return spawn_fail(m, VS_BUSY);
    }
    const Model *vm = &m->spawn.model[idx];
    int rc = -1;
    uint64_t ped = 0;
    uint32_t ped_handle = 0, vehicle = NO_VEHICLE;
    m->spawn.sel = idx;
    m->spawn.result = VS_NONE;
    m->spawn.ms = 0;
    spawn_phase(m, VS_PREPARING);
    mods_log("  vehicle: %s", vm->display ? vm->display : vm->model);

    int loaded = model_load(m, m, pid, vm->hash, &ped, &ped_handle);

    /* 6. spawn */
    if (loaded == 1) {
        spawn_phase(m, VS_SPAWNING);
        uint32_t none = NO_VEHICLE;
        uint64_t hash = vm->hash;
        int broken = 0;
        if (rpc_write_verified(pid, m->veh.last_vehicle, &none, 4) != 0) {   /* keeps the previous vehicle */
            mods_log("  x could not reset the last cheat vehicle");
            broken = 1;
        } else if (thunk_call(p, pid, m->veh.spawn, &hash, 1, NULL, MB_GO_PAD) != 0) {
            broken = 1;
        } else {
            for (int i = 0; i < HANDLE_POLLS && vehicle == NO_VEHICLE; i++) {
                if (rpc_read(pid, m->veh.last_vehicle, &vehicle, 4) != 0) break;
                if (vehicle == NO_VEHICLE) Sleep(HANDLE_POLL_MS);
            }
            m->spawn.result = vehicle != NO_VEHICLE ? VS_OK : VS_OK_UNCONFIRMED;
            const char *said = vehicle != NO_VEHICLE
                ? "  ✓ spawned after %u ms"
                : "  ? spawn call ran after %u ms, but the game did not record a new vehicle";
            mods_log(said, m->spawn.ms);
            rc = 0;
        }
        if (broken) m->spawn.result = rpc_connected() ? VS_NOT_PICKED_UP : VS_ERROR;
    }
    /* 7. release */
    if (loaded >= -1) model_finish(m, m, pid);
    /* 8. bring the vehicle down in front of the player */
    if (rc == 0 && vehicle != NO_VEHICLE && rpc_connected()) {
        int placed = vehicle_place(m, pid, ped, vehicle);
        if (placed < 0) mods_log("  - the move call did not run");
        if (placed != 0) m->spawn.result = VS_OK_FLOATING;
    }
    spawn_phase(m, VS_IDLE);
    spawn_done();
    return rc;
}
