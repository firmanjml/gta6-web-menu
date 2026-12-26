/* nativecall.c: running code inside the game.
 *
 *   hooks     the pad-read GOT slot and the PLAYER_PED_ID script native are redirected to two small caves
 *   mailbox   the caves watch a flag; when it is set they call one function and store that it finished
 *   stubs     longer pieces of code (tools/stub/) written into unused space of the game image
 *   steps     the "steps" of an ncall card: script natives and built-in specials, run in order
 *
 * Mailbox layout (Pack.nh_mb):
 *   +0x00 u32 flag: 0 idle, 1 call on the pad thread, 5 call on the script thread, 3 running, 2 done
 *   +0x08 fn        called as fn(ctx) with ctx = mailbox + 0x10
 *   +0x10 ctx       {args* = mailbox + 0x40, ret* = mailbox + 0xC0, u32 argc, u32 nret}
 *   +0x40 args[16]
 *   +0xC0 ret[8]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "engine.h"
#include "ps5rpc.h"

#define MB_FN    0x08
#define MB_ARGS  0x40
#define MB_TAIL  0x90   /* arg slots 10..15: left alone by keep_tail calls */
#define MB_RET   0xC0
#define MB_END   0x100
enum { MB_IDLE = 0, MB_DONE = 2, MB_RUNNING = 3 };
#define CALL_TIMEOUT_MS 3000

/* ---------- session cache ---------- */

static uint32_t session_pid;
static uint64_t session_key[48];
static int      session_n;

void mods_session_reset(void) {
    session_n = 0;
    session_pid = 0;
}

int session_ok(uint32_t pid, uint64_t key) {
    if (pid != session_pid) return 0;
    for (int i = 0; i < session_n; i++)
        if (session_key[i] == key) return 1;
    return 0;
}

void session_mark(uint32_t pid, uint64_t key) {
    if (pid != session_pid) {
        session_pid = pid;
        session_n = 0;
    }
    if (!session_ok(pid, key) && session_n < COUNT(session_key)) session_key[session_n++] = key;
}

/* ---------- code signatures ---------- */

int signatures_match(Pack *p, uint32_t pid, const Sig *sigs, int n, uint64_t *bad) {
    uint64_t key = (uint64_t)(uintptr_t)sigs;
    if (session_ok(pid, key)) return 1;
    for (int i = 0; i < n; i++) {
        unsigned char cur[SIG_LEN];
        if (rpc_read(pid, p->base + sigs[i].off, cur, SIG_LEN) != 0 || memcmp(cur, sigs[i].bytes, SIG_LEN) != 0) {
            if (bad) *bad = sigs[i].off;
            return 0;
        }
    }
    session_mark(pid, key);
    return 1;
}

/* ---------- code caves and stubs ---------- */

static int ranges_overlap(uint64_t a, uint64_t alen, uint64_t b, uint64_t blen) {
    return a < b + blen && b < a + alen;
}

int cave_add(Pack *p, const char *name, uint64_t addr, uint32_t len) {
    if (!pack_layout_check_code(p, addr, len)) {
        mods_log("! code area %s (0x%llX, %u bytes) is outside %s layout bounds", name,
                 (unsigned long long)addr, len, p->version);
        p->cave_conflict = 1;
        return -1;
    }
    for (int i = 0; i < p->ncave; i++) {
        if (!ranges_overlap(addr, len, p->cave[i].addr, p->cave[i].len)) continue;
        mods_log("! code areas overlap: %s and %s", name, p->cave[i].name);
        p->cave_conflict = 1;
        return -1;
    }
    if (p->ncave == MAX_CAVES) {
        mods_log("! too many code areas (%s)", name);
        p->cave_conflict = 1;
        return -1;
    }
    p->cave[p->ncave].name = name;
    p->cave[p->ncave].addr = addr;
    p->cave[p->ncave].len = len;
    p->ncave++;
    return 0;
}

void caves_add_fixed(Pack *p) {
    static const Stub *const fixed[] = { &ped_switch_stub, &ped_create_stub, &wanted_clear_stub,
                                         &wanted_six_stub, &weapon_give_stub, &cash_bindings_stub };
    cave_add(p, "pad hook cave", p->nh_cave, NC_CAVE_LEN);
    if (p->nh_scave) cave_add(p, "script hook cave", p->nh_scave, SC_CAVE_LEN);
    for (int i = 0; i < COUNT(fixed); i++) cave_add(p, fixed[i]->name, p->base + fixed[i]->off, fixed[i]->len);
}

int code_install(Pack *p, uint32_t pid, uint64_t addr, const unsigned char *code, int len, const char *what) {
    unsigned char cur[2048];
    if (p->cave_conflict) {
        mods_log("  x %s: code areas overlap - nothing written", what);
        return -1;
    }
    if (session_ok(pid, addr)) return 0;   /* one stub per address, so the address names the code */
    if (len > (int)sizeof cur || rpc_read(pid, addr, cur, len) != 0) {
        mods_log("  x %s: area not readable", what);
        return -1;
    }
    if (memcmp(cur, code, len) != 0) {
        for (int i = 0; i < len; i++) {
            if (!cur[i]) continue;
            mods_log("  x %s: the area is not empty (another patch?) - nothing written", what);
            return -1;
        }
        if (rpc_write_verified(pid, addr, code, len) != 0) {
            mods_log("  x %s: writing failed", what);
            return -1;
        }
        mods_log("  %s installed (%d bytes)", what, len);
    }
    session_mark(pid, addr);
    return 0;
}

int stub_install(Pack *p, uint32_t pid, const Stub *s) {
    if (s->limit && s->len > s->limit - s->off) {
        mods_log("  x %s: does not fit its area", s->name);
        return -1;
    }
    return code_install(p, pid, p->base + s->off, s->code, (int)s->len, s->name);
}

/* ---------- pad-read hook ----------
 * cave: if (*(u32*)MB == 1 && lock cmpxchg(MB, 1 -> 3)) { ((fn)[MB+8])(MB+0x10); *(u32*)MB = 2; } jmp orig */

#define NC_ORIG_AT 75   /* where the cave holds the address it jumps on to */

static void nc_build_cave(unsigned char *c, uint64_t mb, uint64_t orig) {
    static const unsigned char code[NC_CAVE_LEN] = {
        0x48,0xB8, 0,0,0,0,0,0,0,0,                                         /* mov rax, mailbox */
        0x83,0x38,0x01,  0x75,0x3A,                                         /* cmp dword [rax],1 ; jne out */
        0x53,0x57,0x56,0x52,0x51,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,   /* push ... */
        0x48,0x89,0xC3,  0xB8,0x01,0,0,0,  0xBA,0x03,0,0,0,                 /* rbx = rax ; eax = 1 ; edx = 3 */
        0xF0,0x0F,0xB1,0x13,  0x75,0x0D,                                    /* lock cmpxchg [rbx],edx ; jne pop */
        0x48,0x8D,0x7B,0x10,  0xFF,0x53,0x08,                               /* lea rdi,[rbx+0x10] ; call [rbx+8] */
        0xC7,0x03,0x02,0,0,0,                                               /* mov dword [rbx],2 */
        0x41,0x5B,0x41,0x5A,0x41,0x59,0x41,0x58,0x59,0x5A,0x5E,0x5F,0x5B,   /* pop ... */
        0x48,0xB8, 0,0,0,0,0,0,0,0,  0xFF,0xE0 };                           /* mov rax, orig ; jmp rax */
    memcpy(c, code, NC_CAVE_LEN);
    memcpy(c + 2, &mb, 8);
    memcpy(c + NC_ORIG_AT, &orig, 8);
}

int nc_ensure_hook(Pack *p, uint32_t pid) {
    if (p->scaffold || !pack_feature_on(p, PF_NATIVEHOOK)) return -1;
    uint64_t got = 0, orig;
    unsigned char cur[NC_CAVE_LEN], want[NC_CAVE_LEN];
    if (session_ok(pid, p->nh_got)) return 0;
    if (rpc_read(pid, p->nh_got, &got, 8) != 0 || !got) {
        mods_log("  x hook: GOT slot not readable");
        return -1;
    }
    if (rpc_read(pid, p->nh_cave, cur, NC_CAVE_LEN) != 0) {
        mods_log("  x hook: cave not readable");
        return -1;
    }
    memcpy(&orig, cur + NC_ORIG_AT, 8);
    nc_build_cave(want, p->nh_mb, orig);
    if (got == p->nh_cave) {   /* already hooked: the cave must be ours */
        if (memcmp(cur, want, NC_CAVE_LEN) != 0) {
            mods_log("  x hook: GOT points at the cave but the cave bytes differ");
            return -1;
        }
        session_mark(pid, p->nh_got);
        return 0;
    }
    if (got < 0x800000000ULL) {
        mods_log("  x hook: GOT holds 0x%llX (not a library address)", (unsigned long long)got);
        return -1;
    }
    int empty = 1;
    for (int i = 0; i < NC_CAVE_LEN; i++)
        if (cur[i]) empty = 0;
    if (!empty && memcmp(cur, want, NC_CAVE_LEN) != 0) {
        mods_log("  x hook: cave area is not empty");
        return -1;
    }
    uint32_t idle = MB_IDLE;
    rpc_write_verified(pid, p->nh_mb, &idle, 4);
    nc_build_cave(want, p->nh_mb, got);
    if (rpc_write_verified(pid, p->nh_cave, want, NC_CAVE_LEN) != 0) {
        mods_log("  x hook: writing the cave failed");
        return -1;
    }
    if (rpc_write_verified(pid, p->nh_got, &p->nh_cave, 8) != 0) {
        mods_log("  x hook: writing the GOT slot failed");
        return -1;
    }
    mods_log("  native hook installed (pad read -> cave)");
    session_mark(pid, p->nh_got);
    return 0;
}

/* ---------- script-thread hook ----------
 * Natives that create things crashed the game when called from the pad-read thread, so there is a second
 * entry at the start of the PLAYER_PED_ID handler (scripts call it every frame on the script thread). It
 * uses the same mailbox with flag 5 instead of 1.
 * site: the handler's first 6 bytes (push rbp; mov rbp,rsp; push r15) -> jmp cave (5 bytes, one write)
 * cave: the pad cave with cmp/cmpxchg on 5, then the 6 displaced bytes and a jump back to site + 6 */

#define SC_DISP 6       /* bytes displaced from the hook site */
#define SC_BODY 73      /* the part shared with the pad cave */

static const unsigned char sc_orig[SC_DISP] = { 0x55, 0x48,0x89,0xE5, 0x41,0x57 };

static void sc_build_cave(unsigned char *c, uint64_t mb, uint64_t back) {
    unsigned char pad[NC_CAVE_LEN];
    nc_build_cave(pad, mb, 0);
    memcpy(c, pad, SC_BODY);
    c[12] = MB_GO_SCRIPT;                   /* cmp dword [rax],5 */
    c[32] = MB_GO_SCRIPT;                   /* mov eax,5 */
    memcpy(c + SC_BODY, sc_orig, SC_DISP);
    c[SC_BODY + SC_DISP] = 0x48;            /* mov rax, back ; jmp rax */
    c[SC_BODY + SC_DISP + 1] = 0xB8;
    memcpy(c + SC_BODY + SC_DISP + 2, &back, 8);
    c[SC_BODY + SC_DISP + 10] = 0xFF;
    c[SC_BODY + SC_DISP + 11] = 0xE0;
}

int nc_ensure_script_hook(Pack *p, uint32_t pid) {
    unsigned char site[SC_DISP], cur[SC_CAVE_LEN], want[SC_CAVE_LEN], jmp[5];
    if (session_ok(pid, p->nh_shook)) return 0;
    int32_t rel = (int32_t)(p->nh_scave - (p->nh_shook + 5));
    jmp[0] = 0xE9;
    memcpy(jmp + 1, &rel, 4);
    sc_build_cave(want, p->nh_mb, p->nh_shook + SC_DISP);
    if (rpc_read(pid, p->nh_shook, site, SC_DISP) != 0 || rpc_read(pid, p->nh_scave, cur, SC_CAVE_LEN) != 0) {
        mods_log("  x script hook: not readable");
        return -1;
    }
    if (!memcmp(site, jmp, 5)) {   /* already hooked: the cave must be ours */
        if (memcmp(cur, want, SC_CAVE_LEN) != 0) {
            mods_log("  x script hook: the site jumps to the cave but the cave bytes differ");
            return -1;
        }
        session_mark(pid, p->nh_shook);
        return 0;
    }
    if (memcmp(site, sc_orig, SC_DISP) != 0) {
        mods_log("  x script hook: unexpected bytes at the site (another patch?)");
        return -1;
    }
    for (int i = 0; i < SC_CAVE_LEN; i++) {
        if (!cur[i] || cur[i] == want[i]) continue;
        mods_log("  x script hook: cave area is not empty");
        return -1;
    }
    if (rpc_write_verified(pid, p->nh_scave, want, SC_CAVE_LEN) != 0) {
        mods_log("  x script hook: writing the cave failed");
        return -1;
    }
    if (rpc_write_verified(pid, p->nh_shook, jmp, 5) != 0) {
        mods_log("  x script hook: writing the jump failed");
        return -1;
    }
    mods_log("  script-thread hook installed (PLAYER_PED_ID -> cave)");
    session_mark(pid, p->nh_shook);
    return 0;
}

int script_ready(const Pack *p) {
    return p->verified == 1 && !p->scaffold && p->has_nh && p->nh_shook && p->nh_scave &&
           pack_feature_on(p, PF_SCRIPT_HOOK);
}

/* ---------- the call ---------- */

/* Fills the mailbox with as few writes as its layout allows (every write is two round trips to the
 * debugger). The whole arg area is rewritten every time: stale args from an earlier call once crashed the
 * game. The flag goes last, in a write of its own. */
static int mailbox_send(Pack *p, uint32_t pid, uint64_t fn, const uint64_t *args, int n, int nret,
                        uint32_t go, int keep_tail) {
    struct { uint64_t fn, args, ret; uint32_t argc, nret; } head =
        { fn, p->nh_mb + MB_ARGS, p->nh_mb + MB_RET, (uint32_t)n, (uint32_t)nret };
    unsigned char slots[MB_END - MB_ARGS] = {0};   /* args, then results */
    memcpy(slots, args, 8 * (size_t)n);
    int failed;
    if (keep_tail)
        failed = rpc_write_raw(pid, p->nh_mb + MB_ARGS, slots, MB_TAIL - MB_ARGS) != 0 ||
                 rpc_write_raw(pid, p->nh_mb + MB_RET, slots + (MB_RET - MB_ARGS), MB_END - MB_RET) != 0;
    else
        failed = rpc_write_raw(pid, p->nh_mb + MB_ARGS, slots, sizeof slots) != 0;
    if (failed || rpc_write_raw(pid, p->nh_mb + MB_FN, &head, sizeof head) != 0) return -1;
    return rpc_write_raw(pid, p->nh_mb, &go, 4) != 0 ? -1 : 0;
}

int nc_call(Pack *p, uint32_t pid, uint64_t fn, const uint64_t *args, int n, int nret, uint64_t *out,
            uint32_t go, int keep_tail) {
    uint32_t flag = 0;
    if (n > (keep_tail ? (MB_TAIL - MB_ARGS) / 8 : (MB_RET - MB_ARGS) / 8)) return -1;
    if (rpc_read(pid, p->nh_mb, &flag, 4) != 0) goto broken;
    if (flag == MB_GO_PAD || flag == MB_RUNNING || flag == MB_GO_SCRIPT) {
        mods_log("  x mailbox busy (%u)", flag);
        return -1;
    }
    if (mailbox_send(p, pid, fn, args, n, nret, go, keep_tail) != 0) goto broken;

    /* The game takes the call on its next frame. Ask again every millisecond at first, so the answer is
     * seen within that frame; ease off if the game is slow to come round. */
    DWORD t0 = GetTickCount();
    for (;;) {
        if (rpc_read(pid, p->nh_mb, &flag, 4) != 0) goto broken;
        if (flag == MB_DONE) {
            if (nret && rpc_read(pid, p->nh_mb + MB_RET, out, 8 * (uint32_t)nret) != 0) goto broken;
            return 0;
        }
        DWORD gone = GetTickCount() - t0;
        if (gone >= CALL_TIMEOUT_MS) break;
        Sleep(gone < 150 ? 1 : 5);
    }
    if (flag == MB_GO_PAD || flag == MB_GO_SCRIPT) {   /* never taken: withdraw it */
        flag = MB_IDLE;
        rpc_write_raw(pid, p->nh_mb, &flag, 4);
        mods_log(go == MB_GO_SCRIPT ? "  x no script picked up the call (loading? paused?)"
                                    : "  x the game did not pick up the call (paused? menu?)");
    } else {
        mods_log("  x native call did not finish (flag %u)", flag);
    }
broken:
    mods_session_reset();   /* something is off (paused, a hook is gone): check everything again next time */
    return -1;
}

int script_stub_call(Pack *p, uint32_t pid, const Stub *s, const uint64_t *args, int n, int nret, uint64_t *out) {
    if (stub_install(p, pid, s) != 0 || nc_ensure_script_hook(p, pid) != 0) return -1;
    return nc_call(p, pid, p->base + s->off, args, n, nret, out, MB_GO_SCRIPT, 1);
}

/* ---------- call stub for ordinary functions ----------
 * The mailbox cave only does fn(ctx), the script-native ABI. Ordinary SysV functions (up to 8 arguments, two
 * of them on the stack) go through this stub: the mailbox calls stub(ctx), the stub calls
 * args[0](args[1] .. args[8]) and stores the result in ret[0].
 *
 *   53                push rbx
 *   48 89 FB          mov  rbx, rdi          ; ctx
 *   48 8B 03          mov  rax, [rbx]        ; args
 *   FF 70 40          push qword [rax+0x40]  ; 8th argument
 *   FF 70 38          push qword [rax+0x38]  ; 7th argument
 *   48 8B 78 08       mov  rdi, [rax+0x08]
 *   48 8B 70 10       mov  rsi, [rax+0x10]
 *   48 8B 50 18       mov  rdx, [rax+0x18]
 *   48 8B 48 20       mov  rcx, [rax+0x20]
 *   4C 8B 40 28       mov  r8,  [rax+0x28]
 *   4C 8B 48 30       mov  r9,  [rax+0x30]
 *   48 8B 00          mov  rax, [rax]        ; target
 *   FF D0             call rax               ; rsp is 16-byte aligned here (entry +8, three pushes)
 *   48 83 C4 10       add  rsp, 16
 *   48 8B 4B 08       mov  rcx, [rbx+8]      ; ret
 *   48 89 01          mov  [rcx], rax
 *   5B                pop  rbx
 *   C3                ret
 * The stub reads nothing from itself (game code is execute-only). test/thunk_test.c runs these exact bytes. */

static const unsigned char thunk_code[THUNK_LEN] = {
    0x53, 0x48,0x89,0xFB, 0x48,0x8B,0x03, 0xFF,0x70,0x40, 0xFF,0x70,0x38,
    0x48,0x8B,0x78,0x08, 0x48,0x8B,0x70,0x10, 0x48,0x8B,0x50,0x18, 0x48,0x8B,0x48,0x20,
    0x4C,0x8B,0x40,0x28, 0x4C,0x8B,0x48,0x30, 0x48,0x8B,0x00, 0xFF,0xD0,
    0x48,0x83,0xC4,0x10, 0x48,0x8B,0x4B,0x08, 0x48,0x89,0x01, 0x5B, 0xC3 };

const unsigned char *mods_vs_thunk(int *len) {
    *len = THUNK_LEN;
    return thunk_code;
}

int thunk_ensure(Pack *p, uint32_t pid) {
    if (!p->thunk) {
        mods_log("  x call stub: not configured (vehicle spawner definitions)");
        return -1;
    }
    return code_install(p, pid, p->thunk, thunk_code, THUNK_LEN, "call stub");
}

int thunk_call(Pack *p, uint32_t pid, uint64_t target, const uint64_t *a, int n, uint64_t *ret, uint32_t go) {
    uint64_t args[9] = { target }, out[1] = {0};
    for (int i = 0; i < n && i < 8; i++) args[1 + i] = a[i];
    if (nc_call(p, pid, p->thunk, args, 9, 1, out, go, 1) != 0) return -1;
    if (ret) *ret = out[0];
    return 0;
}

/* ---------- steps of an ncall option ---------- */

static const struct {
    const char *name;
    int (*run)(Mod *m, uint32_t pid, const NStep *st);
    int pad_hook;   /* install the pad-read hook first */
} specials[] = {
    { "weapon_give",     weapon_step,       0 },
    { "wanted_clear",    wanted_clear_step, 0 },
    { "wanted_six",      wanted_six_step,   0 },
    { "cash_redraw",     cash_step,         0 },
    { "cash_bindings",   cash_step,         0 },
    { "ped_nearby",      ped_step,          0 },
    { "ped_restore",     ped_step,          0 },
    { "stamina_max",     stamina_step,      1 },
    { "stamina_restore", stamina_step,      1 },
};

static int special_index(const char *name) {
    for (int i = 0; i < COUNT(specials); i++)
        if (!strcmp(specials[i].name, name)) return i;
    return -1;
}

int nc_special_known(const char *name) {
    return special_index(name) >= 0;
}

/* results of earlier steps, by the name given in "save" */
typedef struct {
    const char *name[8];
    uint64_t val[8][4];
    int n;
} Saved;

/* Turns a step's argument texts into call arguments:
 *   "$h" "$m"       hours and minutes of the value typed on the page (minutes since midnight)
 *   "$name"         a saved result as a 16-byte handle (two slots); "$name.K" its slot K alone
 *   "f:1.5"         a float
 *   anything else   a hex number */
static int step_args(const NStep *st, const Saved *sv, double value, uint64_t *a) {
    int na = 0;
    for (int k = 0; k < st->nargs && na < 15; k++) {
        const char *t = st->args[k];
        if (!t) continue;
        if (!strcmp(t, "$h")) {
            a[na++] = (uint64_t)((int64_t)value / 60);
        } else if (!strcmp(t, "$m")) {
            a[na++] = (uint64_t)((int64_t)value % 60);
        } else if (t[0] == '$') {
            const char *dot = strchr(t + 1, '.');
            size_t len = dot ? (size_t)(dot - t - 1) : strlen(t + 1);
            int found = -1;
            for (int q = 0; q < sv->n; q++)
                if (strlen(sv->name[q]) == len && !strncmp(sv->name[q], t + 1, len)) found = q;
            if (found < 0) {
                mods_log("  x unknown value %s", t);
                return -1;
            }
            if (dot) {
                a[na++] = sv->val[found][atoi(dot + 1) & 3];
            } else {
                a[na++] = sv->val[found][0];
                a[na++] = sv->val[found][1];
            }
        } else if (!strncmp(t, "f:", 2)) {
            float f = (float)atof(t + 2);
            uint32_t bits;
            memcpy(&bits, &f, 4);
            a[na++] = bits;
        } else {
            a[na++] = parse_hex_u64(t);
        }
    }
    return na;
}

int nc_run(Mod *m, uint32_t pid, int opt, double value) {
    Pack *p = m->pack;
    const Opt *o = &m->opt[opt];
    Saved sv = { .n = 0 };
    int hooked = 0;
    for (int i = 0; i < o->nstep; i++) {
        const NStep *st = &o->step[i];
        int special = st->special ? special_index(st->special) : -1;
        if ((!st->special || specials[special].pad_hook) && !hooked) {
            if (nc_ensure_hook(p, pid) != 0) return -1;
            hooked = 1;
        }
        if (st->special) {
            if (specials[special].run(m, pid, st) != 0) return -1;
            continue;
        }
        uint64_t a[16], out[4] = {0};
        int na = step_args(st, &sv, value, a);
        if (na < 0) return -1;
        if (st->script && nc_ensure_script_hook(p, pid) != 0) return -1;
        if (nc_call(p, pid, st->fn, a, na, st->nret, out, st->script ? MB_GO_SCRIPT : MB_GO_PAD, 0) != 0) return -1;
        if (st->save && sv.n < COUNT(sv.name)) {
            sv.name[sv.n] = st->save;
            memcpy(sv.val[sv.n], out, sizeof out);
            sv.n++;
        }
        if (st->needs && !out[0] && !out[1]) {
            mods_log("  - nothing to apply (%s is empty)", st->save ? st->save : "result");
            return 0;
        }
    }
    return 0;
}
