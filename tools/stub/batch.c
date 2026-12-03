/* batch.c: the "locked batch" stub that the menu writes into the game (see vs_place in src/mods.c).
 *
 * The mailbox calls stub(ctx) on a game thread. The stub takes a lock, runs a short table of ordinary
 * function calls back to back, and releases the lock, all inside ONE game-thread visit. Moving an entity
 * needs that: Basic Menu v1.1 holds the script lock around the set-matrix call, and a lock must not stay
 * held between two separate mailbox calls (they are frames apart).
 *
 *   args[0] = table, args[1] = number of entries
 *   args[2] = lock object, args[3] = lock function, args[4] = unlock function   (0 = no locking)
 *   entry   = 7 x u64: fn, a0, a1, a2, a3, a4, flags
 *             flags bit 0: a0 = the previous call's result
 *             flags bit 1: skip this call when a0 is 0
 *   ret[0]  = result of the last call that ran, ret[1] = number of calls that ran
 *
 * Built by tools/stub/build.sh into src/stubs/batch.h. Position independent, general registers only, and
 * it never reads data from its own code (game code is execute-only).
 */
typedef unsigned long long u64;
typedef struct { u64 *args; u64 *ret; } Ctx;
typedef u64 (*Fn5)(u64, u64, u64, u64, u64);
typedef void (*Fn1)(u64);

void batch(Ctx *c) {
    u64 *a = c->args, *t = (u64 *)a[0];
    u64 n = a[1], lockobj = a[2], r = 0, ran = 0;
    Fn1 lock = (Fn1)a[3], unlock = (Fn1)a[4];
    if (lock) lock(lockobj);
    for (u64 i = 0; i < n; i++, t += 7) {
        u64 a0 = (t[6] & 1) ? r : t[1];
        if ((t[6] & 2) && !a0) continue;
        r = ((Fn5)t[0])(a0, t[2], t[3], t[4], t[5]);
        ran++;
    }
    if (unlock) unlock(lockobj);
    c->ret[0] = r;
    c->ret[1] = ran;
}
