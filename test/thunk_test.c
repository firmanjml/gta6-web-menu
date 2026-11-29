/* Runs the spawner's call stub (the exact bytes the tool writes into the game) natively on x86-64 Linux:
 * the PS5 uses the same SysV calling convention. Checks that all 8 arguments arrive, including the two
 * stack arguments, that the stack is 16-byte aligned at the call, and that the return value is stored. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/mods.h"

static uint64_t seen[8]; static int aligned, calls;

__attribute__((noinline, optimize("O0"))) static uint64_t target8(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h) {
    uint64_t v[8] = { a, b, c, d, e, f, g, h };
    memcpy(seen, v, sizeof v);
    aligned = ((uintptr_t)__builtin_frame_address(0) & 15) == 0;   /* rbp after push rbp: entry rsp was 8 mod 16 */
    calls++;
    return 0x1122334455667788ull;
}
__attribute__((noinline)) static uint64_t ret_bool(uint64_t *p) { calls++; return 0xAABBCC00ull | (*p == 0x1234); }

/* ---- the batch stub (tools/stub/batch.c) ---- */
static int lock_depth, max_depth, order[8], norder; static uint64_t lock_arg;
__attribute__((noinline)) static void t_lock(uint64_t o) { lock_arg = o; lock_depth++; }
__attribute__((noinline)) static void t_unlock(uint64_t o) { if (o == lock_arg) lock_depth--; }
__attribute__((noinline)) static uint64_t t_first(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) { order[norder++] = 1; if (lock_depth > max_depth) max_depth = lock_depth; return a == 11 && b == 22 && c == 33 && d == 44 && e == 55 ? 0x900 : 0; }
__attribute__((noinline)) static uint64_t t_null(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) { (void)a; (void)b; (void)c; (void)d; (void)e; order[norder++] = 2; return 0; }
__attribute__((noinline)) static uint64_t t_chain(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) { (void)b; (void)c; (void)d; (void)e; order[norder++] = 3; return a + 1; }

static int batch_test(void) {
    int len; const unsigned char *code = mods_vs_batch(&len);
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
    uint64_t args[16] = { (uint64_t)(uintptr_t)table, 4, 0xABCD, (uint64_t)(uintptr_t)t_lock, (uint64_t)(uintptr_t)t_unlock }, ret[8] = {0};
    struct { uint64_t *args; uint64_t *ret; } ctx = { args, ret };
    stub(&ctx);
    int ok = norder == 3 && order[0] == 1 && order[1] == 3 && order[2] == 2 && max_depth == 1 && lock_depth == 0 && lock_arg == 0xABCD && ret[0] == 0 && ret[1] == 3;
    /* without lock functions, and an empty table */
    uint64_t a2[16] = { (uint64_t)(uintptr_t)table, 2, 0, 0, 0 }; ret[0] = ret[1] = 7; norder = 0; ctx.args = a2; stub(&ctx);
    ok = ok && norder == 2 && ret[0] == 0x901 && ret[1] == 2 && lock_depth == 0;
    uint64_t a3[16] = { (uint64_t)(uintptr_t)table, 0, 0xABCD, (uint64_t)(uintptr_t)t_lock, (uint64_t)(uintptr_t)t_unlock }; norder = 0; ctx.args = a3; stub(&ctx);
    ok = ok && norder == 0 && ret[0] == 0 && ret[1] == 0 && lock_depth == 0;
    printf("batch stub (%d bytes): lock, 5-arg call, chained result, skip on null, unlock: %s\n", len, ok ? "PASS" : "FAIL");
    return ok;
}

int main(void) {
    int len; const unsigned char *code = mods_vs_thunk(&len);
    unsigned char *mem = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap"); return 2; }
    memcpy(mem, code, len);
    void (*stub)(void *) = (void (*)(void *))mem;

    uint64_t args[16] = { (uint64_t)(uintptr_t)target8, 1, 2, 3, 4, 5, 6, 7, 8 }, ret[8] = {0};
    struct { uint64_t *args; uint64_t *ret; uint32_t argc, nret; } ctx = { args, ret, 9, 1 };
    uint64_t canary = 0x5AFE5AFE5AFE5AFEull; volatile uint64_t keep = canary;
    stub(&ctx);
    int ok = calls == 1 && aligned && ret[0] == 0x1122334455667788ull && keep == canary;
    for (int i = 0; i < 8; i++) ok = ok && seen[i] == (uint64_t)(i + 1);
    printf("8-arg call: args %s, stack %s, return %s\n", ok ? "ok" : "WRONG", aligned ? "aligned" : "MISALIGNED", ret[0] == 0x1122334455667788ull ? "ok" : "WRONG");

    uint64_t val = 0x1234;
    uint64_t a2[16] = { (uint64_t)(uintptr_t)ret_bool, (uint64_t)(uintptr_t)&val }; ret[0] = 0;
    ctx.args = a2; stub(&ctx);
    int ok2 = calls == 2 && (ret[0] & 0xFF) == 1;
    printf("1-arg pointer call: %s\n", ok2 ? "ok" : "WRONG");
    printf("stub length %d bytes: %s\n", len, ok && ok2 ? "PASS" : "FAIL");
    int ok3 = batch_test();
    return ok && ok2 && ok3 ? 0 : 1;
}
