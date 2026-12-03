/* ped.h: addresses and codes of the ped stubs (image offsets, PPSA38500 01.002.001).
 * Shared by src/ped.c and the stub sources tools/stub/ped_switch.c and ped_create.c. */
#ifndef PED_H
#define PED_H

/* ---- switching: tools/stub/ped_switch.c ---- */
#define PED_CAVE 0x8F69B00ULL
#define PED_CAVE_LIMIT 0x8F6A180ULL
#define PED_POOL 0xDCECE80ULL
#define PED_PLAYER 0xDCDBCB0ULL
#define PED_REFERENCE 0x8962F0ULL
#define PED_RESOLVE 0x6CCC70ULL
#define PED_CHANGE 0x6C7C7A0ULL
#define PED_LOCK 0xE6B6F10ULL
#define PED_LOCK_FN 0x1050ULL
#define PED_UNLOCK_FN 0x1000ULL
#define PED_TYPE_COMPONENT 0x226D0ULL
#define PED_PLAYER_COMPONENT 0x11360ULL
#define PED_TASK_COMPONENT 0x62F170ULL
#define PED_APPEARANCE_COMPONENT 0x8DB50ULL
#define PED_VEHICLE_COMPONENT 0x113B0ULL
#define PED_MAX_CAP 8192U
enum { PED_SWITCH_OK = 1, PED_CHANGED_PLAYER, PED_BAD_POOL, PED_STALE,
       PED_COMPONENTS, PED_BAD_REFERENCE, PED_REJECTED, PED_IN_VEHICLE };

/* ---- creating: tools/stub/ped_create.c ---- */
#define PC_CAVE 0x8F698C0ULL
#define PC_LIMIT 0x8F69A00ULL
#define PC_ALLOC 0x5D0100ULL
#define PC_FREE 0x3A4CA0ULL
#define PC_QUEUE 0x2AF2290ULL
#define PC_SIZE 0x240
#define PC_DESC 0x40
#define PC_CALLBACKS 0x1B0

#endif
