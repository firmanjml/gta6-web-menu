/* mods.h: the mod engine. It loads the card definitions (the JSON files in defs/), reads each card's state from the
 * game and applies cards through ps5debug.
 *
 * The engine started as GTA VI Live Mods v1.1 by 0x6162 (github.com/0xOthmanGTA/GTA6-Live-Mods).
 *
 *   mods.c        definition loader, memory-patch cards, state refresh, apply / remove
 *   nativecall.c  hooks, command mailbox, code stubs and the step runner of "ncall" cards
 *   game.c        what the features share about the game's memory: entities, the player, the clock
 *   stamina.c, vehicle.c, ped.c, wanted.c, weapon.c, money.c   one feature each
 *
 * Not thread safe: one job at a time uses the engine (see app.c).
 */
#ifndef MODS_H
#define MODS_H
#include <stdint.h>
#include "json.h"

/* card types */
enum { MT_CHECK, MT_LIST, MT_INVITEM, MT_NCALL, MT_VSPAWN, MT_PSPAWN };
/* card states: not connected, off, on, some of the bytes written, read error, no readable state */
enum { ST_NC, ST_OFF, ST_ON, ST_PARTIAL, ST_ERR, ST_NA };

/* one relocated pointer check in .data.rel.ro (r--): reads 64-bit value at base+off, expects base+target */
typedef struct {
    uint64_t off, target;
} PtrCheck;

/* one memory patch: "on" bytes, and the "off" bytes that undo it (offb == NULL: nothing to undo) */
typedef struct {
    uint64_t off;               /* relative to the pack's base */
    unsigned char *on, *offb;
    int len;
    int oneshot;                /* 1 = game consumes/resets value itself; use raw write, skip verify/restore */
} MemE;

/* one step of an "ncall" option: a script native called through the mailbox, or a built-in ("special") */
typedef struct {
    uint64_t fn;
    int nret;                   /* result slots to read back */
    const char *args[16];
    int nargs;
    const char *save;           /* name under which later steps can use the result */
    int needs;                  /* stop quietly when the result is zero (for example: not in a vehicle) */
    int script;                 /* run on the script thread instead of the pad-read thread */
    const char *special;
    double sval;                /* the special's "value" */
} NStep;

typedef struct {
    const char *name;
    MemE *mem;                  /* list cards */
    int nmem;
    NStep *step;                /* ncall cards */
    int nstep;
} Opt;

/* progress and result of a spawn (vehicle spawner and ped models) */
enum { VS_IDLE, VS_PREPARING, VS_LOADING, VS_SPAWNING, VS_RELEASING };
enum { VS_NONE, VS_OK, VS_OK_UNCONFIRMED, VS_TIMEOUT, VS_UNKNOWN_MODEL, VS_NOT_IN_GAME, VS_BUILD_MISMATCH,
       VS_NOT_PICKED_UP, VS_ERROR, VS_BUSY,
       VS_OK_FLOATING };        /* spawned, but could not be moved to the ground */

typedef struct { const char *model, *display, *group; uint64_t hash; } Model;

/* per-pack feature capability flags (default PF_ALL when a profile omits "features") */
enum {
    PF_MEMORY      = 1u << 0,
    PF_NATIVEHOOK  = 1u << 1,
    PF_SCRIPT_HOOK = 1u << 2,
    PF_STAMINA     = 1u << 3,
    PF_MONEY       = 1u << 4,
    PF_VSPAWN      = 1u << 5,
    PF_PSPAWN      = 1u << 6,
    PF_WEAPONS     = 1u << 7,
    PF_WANTED      = 1u << 8,
    PF_ALL         = 0x1FFu
};

#define MAX_CAVES 24

typedef struct Pack {
    char file[260];
    const char *name, *id, *version, *process, *status;
    JNode *root;
    uint64_t base;
    MemE *verify;               /* bytes that identify the game build */
    int nverify;
    PtrCheck *verify_ptrs;      /* relocated .data.rel.ro pointer checks (XOM-safe) */
    int nverify_ptrs;
    int xom;                    /* 1 = execute-only .text detected; .text writes blocked */
    int verified;               /* 0 = not checked, 1 = this build, -1 = another build */
    int scaffold;               /* 1 = layout/profile scaffold without verified gameplay offsets */
    uint32_t features;          /* PF_* bitmask */
    int has_features;

    /* optional image-relative segment bounds used to validate caves and scratch regions */
    struct {
        int has_text, has_relro, has_bss;
        uint64_t text_end, text_cave_min, text_cave_max;
        uint64_t relro_start, relro_end, pltgot, got_start, got_end;
        uint64_t bss_start, bss_end, bss_scratch_min, bss_scratch_max;
    } layout;

    /* native hook: the GOT slot that is redirected, its cave, the command mailbox, and the script-thread
     * hook site with its cave */
    int has_nh;
    uint64_t nh_got, nh_cave, nh_mb, nh_shook, nh_scave;
    uint64_t thunk;             /* call stub for ordinary functions (set by the vehicle spawner card) */

    /* every area this program writes code into; no two may overlap (see cave_add in nativecall.c) */
    struct { const char *name; uint64_t addr; uint32_t len; } cave[MAX_CAVES];
    int ncave, cave_conflict;

    JNode *cash_refresh;        /* optional: functions of the cash redraw and where its stub goes */
    uint64_t cash_cave;

    /* ped switch session: the character the player was before the first switch */
    uint64_t ped_original;
    uint32_t ped_original_handle, ped_pid;
} Pack;

typedef struct Mod {
    Pack *pack;
    JNode *node;
    int type;
    const char *id, *name, *cat;
    int status;
    int curopt;                 /* list, ncall: the option that is on / was applied last, or -1 */

    MemE *mem;                  /* checkbox */
    int nmem;
    Opt *opt;                   /* list, ncall */
    int nopt;
    const char *rkind;          /* ncall "read": "clock", "stamina" or "action" */
    char rtext[32];             /* ncall: text read from the game, or the result of an action */

    /* invitem: the quantity of one inventory item (cash, home stash) */
    struct {
        uint64_t hook, table, item, cat;    /* breakpoint site, item table, item hash, category hash */
        uint64_t inst, vtable;              /* the located instance and its vtable */
        uint32_t variant;
        const char *sibling;                /* card whose instance this one sits next to */
        double min, max, def, cur;
    } inv;

    /* vspawn, pspawn: the model list and the state of the last spawn */
    struct {
        Model *model;
        int nmodel;
        int timeout;                        /* ms to wait for a model to load */
        volatile int phase, result, sel;    /* sel = index of the model being spawned / spawned last */
        volatile unsigned ms;
    } spawn;

    /* vspawn: addresses (absolute) of the streaming and spawn functions and their data */
    struct {
        uint64_t spawn, request, ready_a, ready_b, release, ctx, archetypes, last_vehicle, player, cheat_table;
        struct { int index; uint64_t fn; } check[8];
        int ncheck;
    } veh;

    /* vspawn "place": moving the spawned vehicle to the ground in front of the player */
    struct {
        uint64_t batch, table, pool, lock, lock_fn, unlock_fn, physics, physics_sync, vt_set_matrix;
        float distance, lift;
    } place;
} Mod;

extern Pack g_packs[32];
extern int  g_npacks;
extern int  g_active_pack;
extern Mod *g_mods;
extern int  g_nmods;
extern void (*mods_log)(const char *fmt, ...);
extern void (*mods_progress)(Mod *m);   /* a spawn changed phase or its timer moved (worker thread) */

int  mods_load_text(const char *text, const char *name);   /* returns the number of cards loaded so far */
void mods_free(void);
/* forget what was verified in the game (hooks, stubs, signatures): call on connect and disconnect */
void mods_session_reset(void);
/* rebase all loaded packs to the process's runtime executable base (handles ASLR) */
void mods_set_base(uint64_t base);

int  pack_feature_on(const Pack *p, uint32_t flag);
int  pack_layout_check_code(const Pack *p, uint64_t addr, uint32_t len);
int  pack_layout_check_data(const Pack *p, uint64_t addr, uint32_t len);

void pack_verify_all(uint32_t pid);
void mod_refresh(Mod *m, uint32_t pid);
int  mod_apply(Mod *m, uint32_t pid, int opt, double value);
int  mod_remove(Mod *m, uint32_t pid);                      /* checkbox cards: switch off */
const char *mod_money_text(const Mod *m, char *buf, int len);   /* invitem: the amount as "$1,234" */

uint64_t parse_hex_u64(const char *s);

/* the bytes of the code stubs, for the tests that execute them */
const unsigned char *mods_vs_thunk(int *len);
const unsigned char *mods_vs_batch(int *len);
const unsigned char *mods_cash_stub(int *len);
const unsigned char *mods_ped_stub(int *len);

#endif
