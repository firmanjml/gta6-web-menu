/* game.h: what the features share about the game's memory (PPSA38500 01.002.001).
 * Offsets marked "image" are relative to the pack's base. */
#ifndef GAME_H
#define GAME_H
#include <stdint.h>
#include "mods.h"

/* ---- image offsets ---- */
#define GAME_PLAYER     0xDCDBCB0ULL    /* pointer to the player's ped */
#define GAME_PED_POOL   0xDCECE80ULL    /* pointer to the ped pool */
#define GAME_CLOCK_HMS  0xDCEC6E0ULL    /* three u32: hours, minutes, seconds */

/* ---- entity (ped, vehicle): the first ENT_HEAD bytes ---- */
#define ENT_HEAD        0xA0
#define ENT_VTABLE      0x00
#define ENT_TYPE        0x30            /* u8: ENT_TYPE_VEHICLE or ENT_TYPE_PED */
#define ENT_MATRIX      0x40            /* 64 bytes; the forward vector is its second row */
#define ENT_FORWARD     0x50
#define ENT_POS         0x70            /* x, y, z floats; x and y are relative to a 32 m sector */
#define ENT_SECTOR      0x7C            /* int16 sector x, y */
#define ENT_ID          0x9C            /* u32: slot in the low 17 bits, class in bits 17..21 */
#define ENT_TYPE_VEHICLE 2
#define ENT_TYPE_PED     3
#define ID_SLOT(id)     ((id) & 0x1FFFFu)
#define ID_NONE         0x1FFFFu
#define ID_IS_PED(id)   (((id) & 0x3E0000u) == 0x60000u)

/* ---- entity pool header ---- */
#define POOL_HEAD       0x30
#define POOL_OBJECTS    0x00            /* u64: first object */
#define POOL_STRIDE     0x08            /* u32: object size */
#define POOL_CAPACITY   0x0C            /* u32 */
#define POOL_CONTROLS   0x20            /* u64: one u32 of control bits per slot */
#define POOL_MASK       0x28            /* u32: the bits that are all set while a slot is in use */
#define POOL_MAX_CAP    8192u
#define HANDLE_NATIVE   0x07FE0000u     /* generation bits of a script handle */
#define HANDLE_FULL     0xFFFE0000u     /* every control bit above the slot */

int   pos_ok(float v);
void  entity_pos(const unsigned char *ent, float *x, float *y, float *z);   /* ent = its first ENT_HEAD bytes */

/* The player's ped, checked: it is a ped, it sits in the ped pool at the slot its id names, and (with_pool)
 * that slot is in use. */
enum { PLAYER_OK, PLAYER_NONE, PLAYER_IDENTITY, PLAYER_POOL, PLAYER_INACTIVE };
typedef struct {
    uint64_t ptr;
    unsigned char ent[ENT_HEAD];
    uint32_t id, slot;
    /* filled only with_pool */
    uint64_t pool, objects, controls;
    uint32_t stride, cap, mask, state;  /* state = the control bits of the player's slot */
} Player;
int player_read(Pack *p, uint32_t pid, Player *pl, int with_pool);

/* read-only state of the game clock as "HH:MM" */
int clock_state(Pack *p, uint32_t pid, char *out, int len);

#endif
