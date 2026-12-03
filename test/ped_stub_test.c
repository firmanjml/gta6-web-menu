/* Executes the EXACT generated stub with real SysV calls. Image-offset helpers
 * are trampolines into mocks; pool layout and native context are real bytes. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/mods.h"
#include "../src/ped.h"
typedef struct { uint64_t *args, *ret; uint32_t nargs, nret; } Ctx;
static unsigned char *image;
static unsigned char objects[3][0x200], comps[2][5][0xa00], pool[0x30];
static uint32_t states[3];
static int depth, maxdepth, lockcalls, nativecalls, refs, resolves, missing, vehicle, reject, wrongref;
static void put64(void *p, uint64_t x) { memcpy(p, &x, 8); }
static void put32(void *p, uint32_t x) { memcpy(p, &x, 4); }
static uint64_t get64(void *p) { uint64_t x; memcpy(&x, p, 8); return x; }
static void lock_(uint64_t p) {
    assert(p == (uintptr_t)image + PED_LOCK);
    depth++;
    lockcalls++;
    if (depth > maxdepth) maxdepth = depth;
}
static void unlock_(uint64_t p) { assert(p == (uintptr_t)image + PED_LOCK && depth == 1); depth--; }
static uint64_t component(uint32_t h, int c) {
    assert(depth == 1);
    unsigned i = h & 0x1ffff;
    assert(i < 2);
    assert(h == 0x60000 + i); /* component helpers must not receive pool generation 0xA0000 */
    return missing == 1 + (int)i * 8 + c ? 0 : (uintptr_t)comps[i][c];
}
static uint64_t ctype(uint32_t h) { return component(h, 0); }
static uint64_t cplayer(uint32_t h) { return component(h, 1); }
static uint64_t ctask(uint32_t h) { return component(h, 2); }
static uint64_t cappearance(uint32_t h) { return component(h, 3); }
static uint64_t cvehicle(uint32_t h) { return component(h, 4); }
static void reference(uint64_t ped, uint64_t *r, int mode) {
    assert(depth == 1 && mode == 2);
    refs++;
    r[0] = ped ^ 0xfeed;
    r[1] = 0x1122334455667788ULL;
}
static uint64_t resolve(uint64_t *r) {
    assert(depth == 1 && r[1] == 0x1122334455667788ULL);
    resolves++;
    return wrongref ? 0 : r[0] ^ 0xfeed;
}
__attribute__((noinline,optimize("O0"))) static void change(Ctx *ctx) {
    assert(depth == 1 && ((uintptr_t)__builtin_frame_address(0) & 15) == 0);
    assert(ctx->nargs == 6 && ctx->nret == 1 && ctx->args[0] == 0);
    assert(ctx->args[1] == ((uintptr_t)objects[1] ^ 0xfeed) && ctx->args[2] == 0x1122334455667788ULL);
    assert(ctx->args[3] == 0 && ctx->args[4] == 0 && ctx->args[5] == 0);
    nativecalls++;
    *ctx->ret = !reject;
    if (!reject) put64(image + PED_PLAYER, (uintptr_t)objects[1]);
}
static void bind_(uint64_t off, void *fn) {
    unsigned char code[12] = {0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    uint64_t ptr = (uintptr_t)fn;
    memcpy(code + 2, &ptr, 8);
    memcpy(image + off, code, sizeof code);
}
static void setup(void) {
    memset(objects, 0, sizeof objects);
    memset(comps, 0, sizeof comps);
    memset(pool, 0, sizeof pool);
    depth = maxdepth = lockcalls = nativecalls = refs = resolves = missing = vehicle = reject = wrongref = 0;
    put64(pool, (uintptr_t)objects);
    put32(pool + 8, sizeof objects[0]);
    put32(pool + 12, 3);
    put64(pool + 0x20, (uintptr_t)states);
    put32(pool + 0x28, 0x80000000);
    for (int i = 0; i < 3; i++) { states[i] = 0x800a0000; objects[i][0x30] = 3; put32(objects[i] + 0x9c, 0x60000 + i); }
    for (int i = 0; i < 2; i++) {
        put64(comps[i][0] + 0x18, (uintptr_t)pool);
        put64(comps[i][1] + 0x640, (uintptr_t)pool);
        put64(comps[i][1] + 0x650, (uintptr_t)pool);
        put32(comps[i][4] + 0x984, 0x1ffff);
    }
    put64(image + PED_POOL, (uintptr_t)pool);
    put64(image + PED_PLAYER, (uintptr_t)objects[0]);
}
int main(void) {
    image = mmap(NULL, PED_LOCK + 0x1000, PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    assert(image != MAP_FAILED);
    bind_(PED_LOCK_FN, lock_);
    bind_(PED_UNLOCK_FN, unlock_);
    bind_(PED_REFERENCE, reference);
    bind_(PED_RESOLVE, resolve);
    bind_(PED_CHANGE, change);
    bind_(PED_TYPE_COMPONENT, ctype);
    bind_(PED_PLAYER_COMPONENT, cplayer);
    bind_(PED_TASK_COMPONENT, ctask);
    bind_(PED_APPEARANCE_COMPONENT, cappearance);
    bind_(PED_VEHICLE_COMPONENT, cvehicle);
    int len;
    const unsigned char *code = mods_ped_stub(&len);
    assert(len <= PED_CAVE_LIMIT - PED_CAVE);
    memcpy(image + PED_CAVE, code, len);
    void (*stub)(Ctx *) = (void *)(image + PED_CAVE);
    uint64_t args[16] = {(uintptr_t)image,0xa0001,(uintptr_t)objects[0],(uintptr_t)objects[1]}, out[8] = {0};
    Ctx ctx = {args,out,4,6};
    setup();
    stub(&ctx);
    assert(out[0] == PED_SWITCH_OK && nativecalls == 1 && refs == 1 && resolves == 1 && depth == 0 && maxdepth == 1
            && lockcalls == 1);
    assert(out[1] == (uintptr_t)objects[0] && out[2] == (uintptr_t)objects[1] && out[3] == 0xa0000
            && out[4] == 0xa0001);
    assert(get64(image + PED_PLAYER) == (uintptr_t)objects[1]);
    for (int i = 0; i < 2; i++) for (int c = 0; c < 5; c++) {
        setup();
        missing = 1 + i * 8 + c;
        stub(&ctx);
        assert(out[0] == PED_COMPONENTS && out[5] == (uint64_t)missing && !nativecalls && !depth);
    }
    setup();
    states[1] = 0x800c0000;
    stub(&ctx);
    assert(out[0] == PED_STALE && !nativecalls && !depth);
    setup();
    states[1] = 0;
    stub(&ctx);
    assert(out[0] == PED_STALE && !nativecalls && !depth);
    setup();
    put32(objects[1] + 0x9c, 0x80001);
    stub(&ctx);
    assert(out[0] == PED_STALE && !nativecalls && !depth);
    setup();
    put64(comps[1][1] + 0x650, 0);
    stub(&ctx);
    assert(out[0] == PED_COMPONENTS && !nativecalls && !depth);
    setup();
    put32(comps[0][4] + 0x984, 0x40001);
    stub(&ctx);
    assert(out[0] == PED_IN_VEHICLE && !nativecalls && !depth);
    setup();
    put32(comps[1][4] + 0x984, 0x40001);
    stub(&ctx);
    assert(out[0] == PED_IN_VEHICLE && !nativecalls && !depth);
    setup();
    wrongref = 1;
    stub(&ctx);
    assert(out[0] == PED_BAD_REFERENCE && !nativecalls && !depth);
    setup();
    reject = 1;
    stub(&ctx);
    assert(out[0] == PED_REJECTED && nativecalls == 1 && !depth);
    setup();
    put64(image + PED_POOL, 0);
    stub(&ctx);
    assert(out[0] == PED_BAD_POOL && !nativecalls && !depth);
    setup();
    put64(image + PED_PLAYER, 0);
    stub(&ctx);
    assert(out[0] == PED_CHANGED_PLAYER && !nativecalls && !depth);
    setup();
    put32(pool + 12, PED_MAX_CAP + 1);
    stub(&ctx);
    assert(out[0] == PED_STALE && !nativecalls && !depth);
    printf("ped stub (%d bytes): real 16-byte reference, six-slot switch, lock/unlock, pool generation and component "
            "guards: PASS\n",len);
    munmap(image, PED_LOCK + 0x1000);
    return 0;
}
