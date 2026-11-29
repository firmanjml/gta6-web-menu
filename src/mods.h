/* mods.h — محرّك المودات: تحميل التعريفات (صيغة OnionHEN + امتداداتنا)، الحالة، التطبيق، التصدير */
#ifndef MODS_H
#define MODS_H
#include <stdint.h>
#include "json.h"

enum { MT_CHECK, MT_LIST, MT_VALUE, MT_INVITEM, MT_NCALL, MT_VSPAWN, MT_PSPAWN };
enum { ST_NC, ST_OFF, ST_ON, ST_PARTIAL, ST_ERR, ST_NA };

typedef struct { uint64_t off; unsigned char *on, *offb; int lon, loff; const char *soff, *son, *sof; int init; } MemE;  /* init = يُكتب عند التثبيت فقط ولا يدخل في فحص الحالة */
/* ncall step: call a native through the command mailbox (GTA VI) */
typedef struct { uint64_t fn; int nret; const char *args[16]; int nargs; const char *save; int needs, ok0, script, cfunc; const char *special; double sval; } NStep;  /* needs = stop if the saved result is zero (e.g. not in a vehicle); ok0 = fail unless the call returned 0 */
typedef struct { char *name; MemE *mem; int nmem; NStep *ns; int nns; MemE *after; int nafter; } Opt;   /* after = memory written once the steps succeeded */

/* vehicle spawner (vspawn): progress and result of the last spawn */
enum { VS_IDLE, VS_PREPARING, VS_LOADING, VS_SPAWNING, VS_RELEASING };
enum { VS_NONE, VS_OK, VS_OK_UNCONFIRMED, VS_TIMEOUT, VS_UNKNOWN_MODEL, VS_NOT_IN_GAME, VS_BUILD_MISMATCH,
       VS_NOT_PICKED_UP, VS_ERROR, VS_BUSY, VS_OK_FLOATING };   /* OK_FLOATING = spawned, but could not be moved to the ground */
typedef struct { const char *model, *display, *group; uint64_t hash; } VehModel;   /* vehicle or ped model */

typedef struct Pack {
    char file[260];
    const char *name, *id, *version, *process;
    JNode *root;
    uint64_t base;
    MemE *verify; int nverify;
    uint64_t nh_got, nh_cave, nh_mb, nh_shook, nh_scave; int has_nh;   /* nativehook: GOT slot we hijack, cave address, command mailbox, script-thread hook site and its cave */
    JNode *cash_refresh;        /* optional, build-specific cash event functions and stub location */
    uint64_t ped_original; uint32_t ped_original_handle, ped_pid; /* experimental switch session */
    int verified;               /* 0 = لم يُفحص، 1 = مطابق، -1 = إصدار مختلف */
} Pack;

typedef struct Mod {
    Pack *pack;
    JNode *node;
    int type;
    const char *id, *name, *cat, *desc;
    MemE *mem; int nmem;
    Opt *opt; int nopt;
    const char *req[8]; int nreq;
    uint64_t voff; char fmt[8]; double vmin, vmax, vdef;
    JNode *onionhen;            /* NULL = صدّر الافتراضي */
    int status, curopt;
    const char *rkind; char rtext[32];   /* ncall: read-only state probe ("clock" / "stamina") and its text */
    double curval;
    /* vspawn: addresses (absolute), model list, and the state of the last spawn */
    VehModel *veh; int nveh;
    uint64_t vs_thunk, vs_spawn, vs_request, vs_ready_a, vs_ready_b, vs_release, vs_ctx, vs_archetypes, vs_lastveh, vs_player, vs_cheat_table;
    struct { int index; uint64_t fn; } vs_check[8]; int vs_ncheck;
    uint64_t pl_batch, pl_table, pl_pool, pl_lock, pl_lockfn, pl_unlockfn, pl_phys, pl_sync, pl_vt_set; float pl_dist, pl_lift;   /* vspawn "place" block */
    uint64_t ps_n_create, ps_n_change;   /* pspawn: CREATE_PED, CHANGE_PLAYER_PED */
    uint64_t vs_n_ped_id, vs_n_coords;   /* optional natives for the after-spawn report */
    int vs_timeout;                 /* ms to wait for the model */
    volatile int vs_phase, vs_result, vs_sel; volatile unsigned vs_ms;   /* vs_sel = index of the model being / last spawned */
    int exportsel, canexport;
    uint64_t iv_hook, iv_item, iv_cat, iv_table, iv_vt, iv_inst, iv_uid; uint32_t iv_var; unsigned long iv_tried; const char *iv_sib;   /* iv_uid = معرّف الـ instance عند +0x28 (ثابت بين الحفظ والتحميل)، iv_sib = مود العنصر الجار (المخزن يتلقى جنب الكاش) */   /* invitem: نقطة التوقف، العنصر، الفئة، جدول العناصر، vtable الـ instance، عنوانه المحفوظ */   /* statvar: العنوان المعروف + مرشّحين ينتظرون فعل */             /* آخر قيمة بخطوة show (مثل $1,234.56) — تظهر في شارة البطاقة */
} Mod;

extern Pack g_packs[32]; extern int g_npacks;
extern Mod  *g_mods;     extern int g_nmods;
extern void (*mods_log)(const char *fmt, ...);
extern void (*mods_progress)(Mod *m);   /* called when a spawn changes phase or its timer moves (worker thread) */

void mods_free(void);
void pack_verify_all(uint32_t pid);
void mod_refresh(Mod *m, uint32_t pid);
int  mod_apply(Mod *m, uint32_t pid, int opt, double value);
int  mod_remove(Mod *m, uint32_t pid);
uint32_t joaat(const char *s);
const unsigned char *mods_vs_thunk(int *len);
const unsigned char *mods_cash_stub(int *len);
const unsigned char *mods_ped_stub(int *len);
const unsigned char *mods_vs_batch(int *len);   /* the batch stub bytes (tools/stub/batch.c) */   /* the spawner call stub bytes (for the test that executes them) */
int  mods_load_text(const char *txt, const char *name);
int  mods_export_onionhen(const char *path, int *count);
const char *mod_status_text(Mod *m, char *buf, int len);
uint64_t parse_hex_u64(const char *s);
int  parse_hex_bytes(const char *s, unsigned char **out);

#endif
