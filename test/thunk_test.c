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
    return ok && ok2 ? 0 : 1;
}
