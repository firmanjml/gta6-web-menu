/* Experimental switch to an EXISTING ped. No CREATE_PED/VM value destinations.
 * args: image base, target pool handle, expected current player pointer,
 *       expected target pointer. ret: status, old pointer, target pointer,
 *       old handle, target handle, detail. All game calls occur under the
 * native lock in this one script-thread visit. Flags are deliberately 0,0,0.
 */
#include "../../src/ped_switch.h"
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef struct { u64 *args; u64 *ret; u32 nargs, nret; } Ctx;
typedef void (*Lock)(u64);
typedef u64 (*Component)(u32);
typedef void (*Reference)(u64, u64 *, int);
typedef u64 (*Resolve)(u64 *);
typedef void (*Native)(Ctx *);

/* Always inline: objcopy exports a single position-independent .text body. */
static __attribute__((always_inline)) inline u64 live(u64 pool, u32 handle) {
    u64 objects = *(u64 *)pool, controls = *(u64 *)(pool + 0x20);
    u32 stride = *(u32 *)(pool + 8), cap = *(u32 *)(pool + 12), slot = handle & 0x1ffff;
    u32 mask = *(u32 *)(pool + 0x28);
    if (!objects || !controls || !mask || stride < 0xa0 || stride > 0x10000 ||
        !cap || cap > PED_MAX_CAP || slot >= cap) return 0;
    u32 state = ((u32 *)controls)[slot];
    if ((~state & mask) || (state & 0x7fe0000) != (handle & 0xfffe0000)) return 0;
    u64 obj = objects + (u64)slot * stride;
    /* +0x9c is the typed component ID, NOT the pool generation handle. */
    u32 id = *(u32 *)(obj + 0x9c);
    if ((id & 0x1ffff) != slot || (id & 0x3e0000) != 0x60000 || *(u8 *)(obj + 0x30) != 3) return 0;
    return obj;
}

void stub(Ctx *ctx) {
    u64 *a = ctx->args, *r = ctx->ret, base = a[0];
    Lock lock = (Lock)(base + PED_LOCK_FN), unlock = (Lock)(base + PED_UNLOCK_FN);
    lock(base + PED_LOCK);
    u64 player = *(u64 *)(base + PED_PLAYER), pool = *(u64 *)(base + PED_POOL);
    u64 target = 0, ref[2] = {0, 0};
    r[0] = PED_CHANGED_PLAYER; r[1] = player; r[2] = 0; r[3] = 0; r[4] = a[1]; r[5] = 0;
    if (!player || player != a[2]) goto done;
    r[0] = PED_BAD_POOL;
    if (!pool) goto done;
    u32 player_id = *(u32 *)(player + 0x9c), th = (u32)a[1];
    r[0] = PED_STALE;
    target = live(pool, th); r[2] = target;
    if (!target || target != a[3] || target == player) goto done;
    u32 slot = player_id & 0x1ffff;
    if (slot >= *(u32 *)(pool + 12)) goto done;
    u32 ph = (((u32 *)*(u64 *)(pool + 0x20))[slot] & 0x7fe0000) | slot;
    r[3] = ph;
    if (live(pool, ph) != player) goto done;
    u32 target_id = *(u32 *)(target + 0x9c);
    r[0] = PED_COMPONENTS;
    /* These are observed assumptions of the internal switch. They reduce risk;
     * they do not prove every ambient model supports becoming the player. */
    for (int i = 0; i < 2; i++) {
        u32 h = i ? target_id : player_id;
        u64 comp = ((Component)(base + PED_TYPE_COMPONENT))(h);
        r[5] = 1 + i * 8;
        if (!comp || !*(u64 *)(comp + 0x18)) goto done;
        comp = ((Component)(base + PED_PLAYER_COMPONENT))(h); r[5]++;
        if (!comp || !*(u64 *)(comp + 0x640) || !*(u64 *)(comp + 0x650) ||
            !**(u64 **)(comp + 0x650)) goto done;
        comp = ((Component)(base + PED_TASK_COMPONENT))(h); r[5]++;
        if (!comp) goto done;
        comp = ((Component)(base + PED_APPEARANCE_COMPONENT))(h); r[5]++;
        if (!comp) goto done;
        comp = ((Component)(base + PED_VEHICLE_COMPONENT))(h); r[5]++;
        if (!comp) goto done;
        if (*(u32 *)(comp + 0x984) != 0x1ffff) { r[0] = PED_IN_VEHICLE; goto done; }
    }
    r[0] = PED_BAD_REFERENCE;
    ((Reference)(base + PED_REFERENCE))(target, ref, 2);
    if (!ref[0] || ((Resolve)(base + PED_RESOLVE))(ref) != target) goto done;
    u64 args[6] = {0, ref[0], ref[1], 0, 0, 0}, result = 0;
    Ctx call = {args, &result, 6, 1};
    ((Native)(base + PED_CHANGE))(&call);
    r[5] = result;
    /* Actual player pointer is authoritative; wrapper completion alone is not. */
    r[0] = *(u64 *)(base + PED_PLAYER) == target ? PED_SWITCH_OK : PED_REJECTED;
done:
    unlock(base + PED_LOCK);
}
