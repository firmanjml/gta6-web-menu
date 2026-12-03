/* wanted.h: addresses and codes of the wanted-level stubs (image offsets, PPSA38500 01.002.001).
 * Shared by src/wanted.c and the stub sources tools/stub/wanted_clear.c and wanted_six.c. */
#ifndef WANTED_H
#define WANTED_H

/* ---- None: tools/stub/wanted_clear.c ---- */
#define WC_CAVE 0x8F69F60ULL
#define WC_LIMIT 0x8F6A180ULL
#define WC_POOL 0xDCECE80ULL
#define WC_PLAYER 0xDCDBCB0ULL
#define WC_COMPONENT 0x27626B0ULL
#define WC_REFERENCE 0x8962F0ULL
#define WC_RESOLVE 0x6CCC70ULL
#define WC_SET 0x53ACD60ULL
#define WC_FULL_NATIVE 0x6BBAD60ULL
#define WC_REMEMBERS 0x5553480ULL
#define WC_OBSERVERS 0x55529C0ULL
#define WC_LOCK 0xE6B6F10ULL
#define WC_LOCK_FN 0x1050ULL
#define WC_UNLOCK_FN 0x1000ULL
enum { WC_OK=1, WC_CHANGED_PLAYER, WC_BAD_PED, WC_NO_COMPONENT,
       WC_BAD_REFERENCE, WC_COMPONENT_CHANGED, WC_UNCONFIRMED };

/* ---- six stars: tools/stub/wanted_six.c ---- */
#define WS_CAVE 0x8F6A600ULL
#define WS_LIMIT 0x8F6AE00ULL
#define WS_PLAYER 0xDCDBCB0ULL
#define WS_COMPONENT 0x27626B0ULL
#define WS_THRESHOLD_FN 0x3DC8E60ULL
#define WS_CAP_FN 0x3DC8D60ULL
#define WS_SET 0x53ACD60ULL
#define WS_CONFIGURED_CAP 0xC3F93C0ULL
#define WS_ACTIVE_CAP 0xCB25DE0ULL
#define WS_MAX_LEVEL 0xCB25DE4ULL
#define WS_LOCK 0xE6B6F10ULL
#define WS_LOCK_FN 0x1050ULL
#define WS_UNLOCK_FN 0x1000ULL

enum { WS_SUBMITTED=1, WS_CHANGED_PLAYER, WS_BAD_PED, WS_NO_COMPONENT,
       WS_BAD_THRESHOLD, WS_CAP_UNCONFIRMED };

#endif
