/* engine.h: what the engine's source files share with each other. Not for app.c (that is mods.h). */
#ifndef ENGINE_H
#define ENGINE_H
#include <stdint.h>
#include "mods.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ---------- mods.c ---------- */
int  json_true(const JNode *n, const char *key);
Mod *find_mod(Pack *p, const char *id);
Mod *find_mod_of_type(Pack *p, int type);

/* ---------- nativecall.c: session cache ----------
 * Things checked once per session: the game's own code at a signature site, and the hooks and stubs this
 * program wrote. A key is only marked after a full check passed. Everything is forgotten when the process
 * changes, on connect / disconnect (mods_session_reset) and whenever a game call fails or times out. */
int  session_ok(uint32_t pid, uint64_t key);
void session_mark(uint32_t pid, uint64_t key);

/* ---------- nativecall.c: code signatures ----------
 * The first bytes of each game function a stub calls. A stub is only used when all of them match. */
#define SIG_LEN 24
typedef struct { uint64_t off; unsigned char bytes[SIG_LEN]; } Sig;
/* 1 = all match. On a mismatch *bad (if given) is the offset of the first one that differs. */
int signatures_match(Pack *p, uint32_t pid, const Sig *sigs, int n, uint64_t *bad);

/* ---------- nativecall.c: code caves and stubs ----------
 * A stub is machine code this program writes into unused space of the game image. It is written only into an
 * area that is empty or already holds the same bytes, and read back afterwards. */
typedef struct {
    const char *name;
    uint64_t off, limit;        /* image offsets: where it goes, and where its area ends (0 = no limit) */
    const unsigned char *code;
    uint32_t len;
} Stub;
/* Registers an area as used. Returns -1 (and marks the pack) when it overlaps one registered before. */
int  cave_add(Pack *p, const char *name, uint64_t addr, uint32_t len);
void caves_add_fixed(Pack *p);  /* the hook caves and the stubs whose place is fixed in the source */
int  code_install(Pack *p, uint32_t pid, uint64_t addr, const unsigned char *code, int len, const char *what);
int  stub_install(Pack *p, uint32_t pid, const Stub *s);

extern const Stub ped_switch_stub, ped_create_stub, wanted_clear_stub, wanted_six_stub, weapon_give_stub,
                  cash_bindings_stub;

/* ---------- nativecall.c: hooks and the command mailbox ---------- */
#define NC_CAVE_LEN 85
#define SC_CAVE_LEN 91
#define MB_GO_PAD    1u         /* flag value the pad-read thread takes */
#define MB_GO_SCRIPT 5u         /* flag value the script thread takes */
int nc_ensure_hook(Pack *p, uint32_t pid);
int nc_ensure_script_hook(Pack *p, uint32_t pid);
/* Calls fn(ctx) on a game thread and waits for it. keep_tail: use arg slots 0..9 only and leave slots 10..15
 * (mailbox +0x90..+0xBF) alone; a model request lives there for the length of a spawn. */
int nc_call(Pack *p, uint32_t pid, uint64_t fn, const uint64_t *args, int n, int nret, uint64_t *out,
            uint32_t go, int keep_tail);
/* 1 when the build is confirmed and the script-thread hook is configured */
int script_ready(const Pack *p);
/* installs the stub and the script hook if needed, then calls the stub on the script thread (keep_tail) */
int script_stub_call(Pack *p, uint32_t pid, const Stub *s, const uint64_t *args, int n, int nret, uint64_t *out);

/* the call stub for ordinary (SysV) functions: target(a[0] .. a[n-1]), n <= 8, through the mailbox */
#define THUNK_LEN 55
int thunk_ensure(Pack *p, uint32_t pid);
int thunk_call(Pack *p, uint32_t pid, uint64_t target, const uint64_t *a, int n, uint64_t *ret, uint32_t go);

int nc_run(Mod *m, uint32_t pid, int opt, double value);   /* runs the steps of an ncall option */
int nc_special_known(const char *name);                    /* a "special" step this build has */

/* ---------- features ---------- */
/* stamina.c */
int stamina_state(Pack *p, uint32_t pid);
int stamina_step(Mod *m, uint32_t pid, const NStep *st);
/* vehicle.c */
int  vehicle_parse(Pack *p, Mod *m, JNode *j);
int  vehicle_run(Mod *m, uint32_t pid, int idx);
int  spawn_parse_models(Mod *m, JNode *j, const char *key);   /* the "vehicles" / "peds" list and the timeout */
void spawn_phase(Mod *m, int phase);
int  spawn_fail(Mod *m, int result);
int  spawn_claim(void);         /* one spawn at a time: 0 = claimed, call spawn_done afterwards */
void spawn_done(void);
int  model_load(Mod *sm, Mod *m, uint32_t pid, uint64_t hash, uint64_t *ped_out, uint32_t *handle_out);
void model_finish(Mod *sm, Mod *m, uint32_t pid);
uint64_t model_scratch(const Pack *p);
/* ped.c */
int ped_parse(Pack *p, Mod *m, JNode *j);
int ped_run(Mod *m, uint32_t pid, int idx, int opts);
int ped_step(Mod *m, uint32_t pid, const NStep *st);
/* wanted.c */
int wanted_clear_step(Mod *m, uint32_t pid, const NStep *st);
int wanted_six_step(Mod *m, uint32_t pid, const NStep *st);
/* weapon.c */
int weapon_step(Mod *m, uint32_t pid, const NStep *st);
/* money.c */
int  money_parse_pack(Pack *p, JNode *root);
int  invitem_parse(Pack *p, Mod *m, JNode *j);
void invitem_refresh(Mod *m, uint32_t pid);
int  invitem_apply(Mod *m, uint32_t pid, double value);
int  cash_step(Mod *m, uint32_t pid, const NStep *st);

#endif
