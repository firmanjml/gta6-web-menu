/* Runs the spawner's call stub (the exact bytes the tool writes into the game) natively on x86-64 Linux:
 * the PS5 uses the same SysV calling convention. Checks that all 8 arguments arrive, including the two
 * stack arguments, that the stack is 16-byte aligned at the call, and that the return value is stored. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/mods.h"

static uint64_t seen[8];
static int aligned, calls;

__attribute__((noinline, optimize("O0"))) static uint64_t target8(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
        uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    uint64_t v[8] = { a, b, c, d, e, f, g, h };
    memcpy(seen, v, sizeof v);
    aligned = ((uintptr_t)__builtin_frame_address(0) & 15) == 0;   /* rbp after push rbp: entry rsp was 8 mod 16 */
    calls++;
    return 0x1122334455667788ull;
}
__attribute__((noinline)) static uint64_t ret_bool(uint64_t *p) { calls++; return 0xAABBCC00ull | (*p == 0x1234); }

/* ---- the batch stub (tools/stub/batch.c) ---- */
static int lock_depth, max_depth, order[8], norder;
static uint64_t lock_arg;
__attribute__((noinline)) static void t_lock(uint64_t o) { lock_arg = o; lock_depth++; }
__attribute__((noinline)) static void t_unlock(uint64_t o) { if (o == lock_arg) lock_depth--; }
__attribute__((noinline)) static uint64_t t_first(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    order[norder++] = 1;
    if (lock_depth > max_depth) max_depth = lock_depth;
    return a == 11 && b == 22 && c == 33 && d == 44 && e == 55 ? 0x900 : 0;
}
__attribute__((noinline)) static uint64_t t_null(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    order[norder++] = 2;
    return 0;
}
__attribute__((noinline)) static uint64_t t_chain(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) {
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    order[norder++] = 3;
    return a + 1;
}

static int batch_test(void) {
    int len;
    const unsigned char *code = mods_vs_batch(&len);
    unsigned char *mem = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) return 0;
    memcpy(mem, code, len);
    void (*stub)(void *) = (void (*)(void *))mem;
    uint64_t table[4 * 7] = {
        (uint64_t)(uintptr_t)t_first, 11, 22, 33, 44, 55, 0,     /* plain call, 5 arguments */
        (uint64_t)(uintptr_t)t_chain, 0, 0, 0, 0, 0, 1,          /* a0 = previous result (0x900) -> 0x901 */
        (uint64_t)(uintptr_t)t_null, 0, 0, 0, 0, 0, 0,           /* returns 0 */
        (uint64_t)(uintptr_t)t_chain, 0, 0, 0, 0, 0, 3,          /* a0 = previous result = 0 -> skipped */
    };
    uint64_t args[16] = { (uint64_t)(uintptr_t)table, 4, 0xABCD, (uint64_t)(uintptr_t)t_lock,
            (uint64_t)(uintptr_t)t_unlock }, ret[8] = {0};
    struct { uint64_t *args; uint64_t *ret; } ctx = { args, ret };
    stub(&ctx);
    int ok = norder == 3 && order[0] == 1 && order[1] == 3 && order[2] == 2 && max_depth == 1 && lock_depth == 0
            && lock_arg == 0xABCD && ret[0] == 0 && ret[1] == 3;
    /* without lock functions, and an empty table */
    uint64_t a2[16] = { (uint64_t)(uintptr_t)table, 2, 0, 0, 0 };
    ret[0] = ret[1] = 7;
    norder = 0;
    ctx.args = a2;
    stub(&ctx);
    ok = ok && norder == 2 && ret[0] == 0x901 && ret[1] == 2 && lock_depth == 0;
    uint64_t a3[16] = { (uint64_t)(uintptr_t)table, 0, 0xABCD, (uint64_t)(uintptr_t)t_lock,
            (uint64_t)(uintptr_t)t_unlock };
    norder = 0;
    ctx.args = a3;
    stub(&ctx);
    ok = ok && norder == 0 && ret[0] == 0 && ret[1] == 0 && lock_depth == 0;
    printf("batch stub (%d bytes): lock, 5-arg call, chained result, skip on null, unlock: %s\n", len,
            ok ? "PASS" : "FAIL");
    return ok;
}

/* Execute the exact cash stub bytes with real SysV functions. The combined balance is
 * deliberately different from wallet+stash; test null player/component/inventory too. */
static uint64_t cash_inventory = 0x12345678, cash_seen[4];
static unsigned char cash_component[0x20];
static int cash_component_present, cash_calls, cash_emitted, cash_aligned;
__attribute__((noinline)) static uint64_t cash_resolve(uint32_t handle) {
    cash_calls++;
    return handle == 0x60005 && cash_component_present ? (uintptr_t)cash_component : 0;
}
__attribute__((noinline)) static uint64_t cash_total(uint64_t inventory) {
    cash_calls++;
    return inventory == cash_inventory ? 77777 : 0;
}
__attribute__((noinline)) static uint64_t cash_amount(uint64_t inventory, uint32_t category, uint32_t item) {
    cash_calls++;
    if (inventory != cash_inventory || category != 0x7c407083) return 0;
    switch (item) { case 0x96f2de61: return 12345; case 0xa1768710: return 8765;
                   case 0x545aa73a: return 7; case 0x3cc9bcdc: return 11; }
    return 0;
}
__attribute__((noinline, optimize("O0"))) static void cash_emit(uint64_t total, uint64_t wallet, uint64_t stash,
        uint64_t other) {
    cash_calls++;
    cash_emitted++;
    cash_aligned = ((uintptr_t)__builtin_frame_address(0) & 15) == 0;
    cash_seen[0] = total;
    cash_seen[1] = wallet;
    cash_seen[2] = stash;
    cash_seen[3] = other;
}
static int cash_test(void) {
    int len;
    const unsigned char *code = mods_cash_stub(&len);
    unsigned char *mem = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) return 0;
    memcpy(mem, code, len);
    unsigned char player[0xa0] = {0};
    uint32_t handle = 0x60005;
    memcpy(player + 0x9c, &handle, 4);
    memcpy(cash_component + 0x18, &cash_inventory, 8);
    uint64_t player_slot = (uintptr_t)player;
    uint64_t args[5] = { (uintptr_t)&player_slot, (uintptr_t)cash_resolve, (uintptr_t)cash_total,
                         (uintptr_t)cash_amount, (uintptr_t)cash_emit }, ret[8] = {0};
    struct { uint64_t *args, *ret; } ctx = {args, ret};
    void (*stub)(void *) = (void (*)(void *))mem;
    cash_component_present = 1;
    stub(&ctx);
    uint64_t expected[4] = {77777, 12345, 8765, 18};
    int ok = len <= 512 && cash_calls == 7 && cash_emitted == 1 && cash_aligned && ret[0] == 1 &&
             !memcmp(cash_seen, expected, sizeof expected) && !memcmp(ret + 1, expected, sizeof expected);
    player_slot = 0;
    cash_calls = 0;
    stub(&ctx);
    ok = ok && ret[0] == 0 && cash_calls == 0 && cash_emitted == 1;
    player_slot = (uintptr_t)player;
    cash_component_present = 0;
    stub(&ctx);
    ok = ok && ret[0] == 0 && cash_calls == 1 && cash_emitted == 1;
    cash_component_present = 1;
    memset(cash_component + 0x18, 0, 8);
    cash_calls = 0;
    stub(&ctx);
    ok = ok && ret[0] == 0 && cash_calls == 1 && cash_emitted == 1;
    munmap(mem, 4096);
    printf("cash stub (%d bytes): four balances, SysV alignment, null paths: %s\n", len, ok ? "PASS" : "FAIL");
    return ok;
}

int main(void) {
    int len;
    const unsigned char *code = mods_vs_thunk(&len);
    unsigned char *mem = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap"); return 2; }
    memcpy(mem, code, len);
    void (*stub)(void *) = (void (*)(void *))mem;

    uint64_t args[16] = { (uint64_t)(uintptr_t)target8, 1, 2, 3, 4, 5, 6, 7, 8 }, ret[8] = {0};
    struct { uint64_t *args; uint64_t *ret; uint32_t argc, nret; } ctx = { args, ret, 9, 1 };
    uint64_t canary = 0x5AFE5AFE5AFE5AFEull;
    volatile uint64_t keep = canary;
    stub(&ctx);
    int ok = calls == 1 && aligned && ret[0] == 0x1122334455667788ull && keep == canary;
    for (int i = 0; i < 8; i++) ok = ok && seen[i] == (uint64_t)(i + 1);
    printf("8-arg call: args %s, stack %s, return %s\n", ok ? "ok" : "WRONG", aligned ? "aligned" : "MISALIGNED",
            ret[0] == 0x1122334455667788ull ? "ok" : "WRONG");

    uint64_t val = 0x1234;
    uint64_t a2[16] = { (uint64_t)(uintptr_t)ret_bool, (uint64_t)(uintptr_t)&val };
    ret[0] = 0;
    ctx.args = a2;
    stub(&ctx);
    int ok2 = calls == 2 && (ret[0] & 0xFF) == 1;
    printf("1-arg pointer call: %s\n", ok2 ? "ok" : "WRONG");
    printf("stub length %d bytes: %s\n", len, ok && ok2 ? "PASS" : "FAIL");
    int ok3 = batch_test();
    int ok4 = cash_test();
    return ok && ok2 && ok3 && ok4 ? 0 : 1;
}
