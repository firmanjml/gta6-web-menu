/* plat.h: the few Win32 names the Live Mods engine uses, mapped to POSIX (PS5 payload and Linux builds).
 * Keeping the names lets src/mods.c stay close to upstream GTA VI Live Mods v1.1. */
#ifndef PLAT_H
#define PLAT_H
#include <stdint.h>
#include <time.h>

typedef uint32_t DWORD;

static inline DWORD GetTickCount(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (DWORD)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
static inline void Sleep(unsigned ms) {
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}

#endif
