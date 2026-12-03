/* weapon.h: addresses and codes of the weapon grant stub (image offsets, PPSA38500 01.002.001).
 * Shared by src/weapon.c and the stub source tools/stub/weapon_give.c. */
#ifndef WEAPON_H
#define WEAPON_H

#define WG_CAVE 0x8F6A180ULL
#define WG_LIMIT 0x8F6A600ULL
#define WG_PLAYER 0xDCDBCB0ULL
#define WG_COMPONENT 0x1ADFF60ULL
#define WG_LOOKUP 0x1C681D0ULL
#define WG_MANAGER 0xDCDBCA8ULL
#define WG_READY 0x1FA3AA0ULL
#define WG_SERVICES 0xDCECE90ULL
#define WG_ALLOC 0x20D84B0ULL
#define WG_ADD 0x2E39410ULL
#define WG_SUBMIT 0x1EC3B50ULL
#define WG_RESOLVE_SPEC 0x1AD8CB0ULL
#define WG_ADD_VTABLE 0xA32FA80ULL
#define WG_FAIL 0xD796260ULL
#define WG_TABLE 0xC31EE78ULL
#define WG_COUNT 0xC31EE80ULL /* u16; do not include the following word */
#define WG_DEFAULT 0x066532DDU
#define WG_LOCK 0xE6B6F10ULL
#define WG_LOCK_FN 0x1050ULL
#define WG_UNLOCK_FN 0x1000ULL
enum { WG_ACCEPTED=1, WG_CHANGED_PLAYER, WG_BAD_PED, WG_NO_INVENTORY,
       WG_INVALID_INVENTORY, WG_NOT_READY, WG_UNKNOWN_ITEM, WG_REJECTED,
       WG_WRONG_ACTION };

#endif
