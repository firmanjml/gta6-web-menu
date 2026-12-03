/* weapon.c: "Give weapon".
 *
 * A weapon is given by running one of the game's own grant actions: a row of the give table whose single
 * operation adds exactly that weapon. Only the weapons with such a verified action (weapon_grants below) can be
 * given. The row and its operation are checked against the table in memory, then the grant stub
 * (tools/stub/weapon_give.c) submits the action to the player's inventory on the script thread.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "game.h"
#include "ps5rpc.h"
#include "weapon.h"
#include "stubs/weapon_give.h"

#define ROW_SIZE   24       /* give table row: u32 action key +0, operations* +8, u16 operation count +16 */
#define ROWS_MAX   8192
#define OP_SIZE    48       /* operation: vtable +0, predicate +16, u32 direct/preset/kit/quantity +24, u8 flags +40 */

/* The first bytes of each game function the grant stub calls, from the supported eboot. */
static const Sig weapon_give_signatures[] = {
    {0x1AD8CB0, {0x8b, 0x47, 0x1c, 0x85, 0xc0, 0x75, 0x67, 0x8b, 0x47, 0x20, 0x85, 0xc0, 0x74, 0x58, 0x48, 0x8b, 0x15, 0x4b, 0x75, 0x67, 0x0a, 0x48, 0x85, 0xd2}},
    {0x1C681D0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x53,0x50,0x48,0x8d,0x9f,0x00,0x78,0x00,0x00,0x49,0x89,0xff,0x41,0x89,0xf6,0x48}},
    {0x20D84B0, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x4c,0x8b,0x25,0xe0,0x1a,0x31,0x08}},
    {0x2E39410, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x81,0xec,0x08,0x02,0x00,0x00,0x4c,0x8b,0x2d,0x7d}},
    {0x1EC3B50, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x54,0x53,0x48,0x89,0xf0,0x48,0x8b,0x32,0x48,0x89,0xfb,0x4c,0x8d,0x25,0xf5}},
    {0x1ADFF60, {0x89,0xf8,0x25,0x00,0x00,0x3e,0x00,0x3d,0x00,0x00,0x06,0x00,0x75,0x3a,0x81,0xe7,0xff,0xff,0x01,0x00,0x0f,0xaf,0x3d,0xd1}},
    {0x1FA3AA0, {0x48,0x83,0xbf,0x80,0x0c,0x00,0x00,0x00,0x0f,0x84,0x47,0x01,0x00,0x00,0x55,0x48,0x89,0xe5,0x41,0x56,0x53,0x31,0xc0,0x48}},
    {0x1050, {0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x50,0x44,0x8b,0x6f,0x1c,0x4c,0x8b,0x3f,0x4c,0x8b,0x67}},
    {0x1000, {0x48,0x8b,0x07,0x4c,0x8b,0x47,0x08,0xff,0x4f,0x18,0x75,0x37,0x49,0x89,0xc1,0x48,0x8d,0x70,0xff,0x48,0xc7,0xc1,0xff,0xff}},
};

/* The weapons that have a verified single-operation grant action (test/fixtures/weapon-grant-actions.json):
 * spec hash, action key, and the operation fields the action must hold. */
typedef struct { uint32_t spec,action,direct,preset,kit,quantity; unsigned char flags; } WeaponGrant;
static const WeaponGrant weapon_grants[] = {
    {0xD1882243U,0x50D7BED9U,0x00000000U,0x636719B7U,0x00000000U,0U,0x04}, /* AdB M350 */
    {0xF2FB85F4U,0x2D58B65EU,0x00000000U,0x8DCFD363U,0x00000000U,0U,0x04}, /* Goodwin LMG 6 */
    {0x9C7767FEU,0x02AE657BU,0x00000000U,0x85E99ABEU,0x00000000U,0U,0x00}, /* Arras Bullhead */
    {0x7115D13AU,0x68236E36U,0x00000000U,0x087C514FU,0x00000000U,0U,0x00}, /* Deever Tech GLR40 */
    {0x1FEF3CBDU,0x9EEC382DU,0x00000000U,0x48F1A820U,0x00000000U,0U,0x05}, /* Hauners H-AT */
    {0x9A605B86U,0x070D745DU,0x00000000U,0xE079F2A8U,0x00000000U,0U,0x00}, /* Hillinger Boomer */
    {0xA856495AU,0x9E6A8EA1U,0x00000000U,0x7D7878F5U,0x00000000U,0U,0x00}, /* Aluminum Bat */
    {0x29E48687U,0xFE31EC53U,0x00000000U,0xFE3A3574U,0x00000000U,0U,0x00}, /* Baseball Bat */
    {0xE9578D10U,0xFC2A7F7CU,0x00000000U,0xAD58B854U,0x00000000U,0U,0x00}, /* Brass Knuckles */
    {0x3BB4EDF6U,0x72ADED29U,0x00000000U,0x5CEA4D5DU,0x00000000U,0U,0x00}, /* Claw Hammer (Melee Hammerlady 01) */
    {0xED6E6008U,0x859497C4U,0x00000000U,0x75828886U,0x00000000U,0U,0x01}, /* Machete */
    {0x2ADA4BA0U,0xB04DCB17U,0x00000000U,0x7D0B36DDU,0x00000000U,0U,0x00}, /* Pipe Wrench (Melee Wrench 01B) */
    {0x25DCBACCU,0x33AE1FEEU,0x00000000U,0x523C8DC6U,0x00000000U,0U,0x01}, /* Pool Cue */
    {0x63701876U,0x99FA5782U,0x00000000U,0xB08861F8U,0x00000000U,150U,0x00}, /* Duke 1922 */
    {0x362C337EU,0x6B1FA28FU,0x362C337EU,0x00000000U,0x00000000U,72U,0x00}, /* Girardi ES9 */
    {0x5875B5DCU,0x930E2566U,0x00000000U,0x25DF60B3U,0x00000000U,0U,0x00}, /* Klose K17 */
    {0x58A6DAA2U,0x47416972U,0x00000000U,0x8CBD9970U,0x00000000U,0U,0x00}, /* Klose K17 MCD */
    {0x7F0243FEU,0x03C214A7U,0x00000000U,0x20751C7CU,0x00000000U,0U,0x05}, /* Pistol */
    {0x9FCAD864U,0x4260D27FU,0x00000000U,0xB22ACD33U,0x00000000U,150U,0x00}, /* Schlamm DRX */
    {0xA0F6D6A7U,0x0C821907U,0x00000000U,0xE30A67B1U,0x00000000U,0U,0x04}, /* Scorpio Nipper .38 */
    {0x63900E61U,0xE21D43A9U,0x00000000U,0xD670EBE5U,0x00000000U,0U,0x00}, /* Duke Mustang .357 */
    {0xB0942FB7U,0x0AE91F20U,0x00000000U,0x064F916AU,0x00000000U,0U,0x04}, /* Hawk & Little .38 */
    {0x40C2BFB8U,0xB2531992U,0x00000000U,0xE8151CE1U,0x00000000U,0U,0x00}, /* Wortham WCR1 */
    {0xD20C3144U,0x0E84ADD1U,0x00000000U,0xA010C03DU,0x00000000U,150U,0x00}, /* AdB FRA */
    {0xA13BCF8EU,0xC0F8999AU,0x00000000U,0xC0D07DE1U,0x00000000U,0U,0x05}, /* Assault Rifle */
    {0x298D4E30U,0x0A7C9E5EU,0x00000000U,0xAA958158U,0x00000000U,0U,0x05}, /* Duke 556 */
    {0x1CDD313EU,0x7C09CFACU,0x00000000U,0x11CF7204U,0x00000000U,0U,0x04}, /* Hillinger Heathen */
    {0x01B42DD9U,0x2849D150U,0x00000000U,0x9E22DE33U,0x00000000U,0U,0x05}, /* Kozlov Hind */
    {0x5DD5E66DU,0x4C1E1D84U,0x00000000U,0x00000000U,0x59C77102U,0U,0x04}, /* Kozlov KZ-59 */
    {0x5EA6E528U,0x60363ED1U,0x00000000U,0x57EFDA88U,0x00000000U,0U,0x04}, /* BZI Vatra */
    {0x3B209582U,0x3089A90EU,0x00000000U,0xB457DDECU,0x00000000U,0U,0x04}, /* Deever Tech DSG */
    {0x42A2194AU,0x3CD505E6U,0x00000000U,0xE01E842BU,0x00000000U,0U,0x01}, /* Schlamm DW-9 */
    {0x9B877501U,0x33268E11U,0x00000000U,0x10A512DCU,0x00000000U,0U,0x00}, /* Vom Feuer VF5 */
    {0xEDDA1BF8U,0x6498B272U,0x00000000U,0x00000000U,0xF4892239U,0U,0x05}, /* Vom Feuer VF5C */
    {0x241C85A2U,0x2B94F5A2U,0x00000000U,0x4EBE7E7EU,0x00000000U,0U,0x05}, /* Wortham W-10 */
    {0x817F229BU,0x1B765368U,0x00000000U,0xF9A2C014U,0x00000000U,0U,0x04}, /* Zhang Wu Type 9 */
    {0x73C0E6BDU,0xDD139296U,0x00000000U,0xDE2EDBBDU,0x00000000U,0U,0x05}, /* Fortune & Son Gorse 425 */
    {0xF238661CU,0x2C1A75E0U,0x00000000U,0x097F53ADU,0x00000000U,0U,0x04}, /* Fortune & Son Moreland 850 */
    {0xA4C51AAEU,0x115BFFA1U,0x00000000U,0x175C84CAU,0x00000000U,0U,0x04}, /* Girardi Super400 */
    {0x62315124U,0x7C4F2DDBU,0x00000000U,0x9A59E679U,0x00000000U,0U,0x05}, /* Kozlov KVGA-12 */
    {0x6EE185ACU,0x3A813518U,0x00000000U,0x3E1D1CF3U,0x00000000U,0U,0x04}, /* Mason & Keen Longshot */
    {0xE33BF980U,0x301C9F50U,0x00000000U,0x66E5CBB0U,0x00000000U,0U,0x05}, /* Shotgun */
    {0xF591E1D5U,0x8B7CEBCAU,0x00000000U,0xA8DD9075U,0x00000000U,3U,0x00}, /* Coil Shocker */
};

const Stub weapon_give_stub = { "weapon grant stub", WG_CAVE, WG_LIMIT, weapon_give_code, sizeof weapon_give_code };

/* the outcome goes to the card (shown on the page) and to the log */
static int weapon_result(Mod *m, const char *text, int ok) {
    snprintf(m->rtext, sizeof m->rtext, "%s", text);
    m->status = ST_ON;
    mods_log("  weapon: %s", text);
    return ok ? 0 : -1;
}

static const WeaponGrant *find_grant(uint32_t spec) {
    for (int i = 0; i < COUNT(weapon_grants); i++)
        if (weapon_grants[i].spec == spec) return &weapon_grants[i];
    return NULL;
}

/* Finds the grant's row in the give table and checks that its single operation is the one recorded for it.
 * Returns NULL and the operation's address, or the reason it cannot be used. */
static const char *find_operation(Pack *p, uint32_t pid, uint32_t spec, const WeaponGrant *grant, uint64_t *operation) {
    /* the engine reads the count as 16 bits; the next word belongs to other table metadata */
    uint64_t table = 0, entries = 0, vtable = 0, predicate = 0;
    uint16_t count = 0, nentries = 0;
    int table_rc = rpc_read(pid, p->base + WG_TABLE, &table, 8);
    int count_rc = rpc_read(pid, p->base + WG_COUNT, &count, sizeof count);
    mods_log("  weapon item %08X: give table %s, count(u16) %u, reads table=%d count=%d", spec,
             table ? "present" : "missing", (unsigned)count, table_rc, count_rc);
    if (table_rc || !table || count_rc || !count || count > ROWS_MAX) return "Item table unavailable";

    /* the whole table in one read, then a lower-bound search for the action key */
    unsigned char *rows = malloc((size_t)count * ROW_SIZE), row[ROW_SIZE];
    uint32_t lo = 0, hi = count, key = 0;
    if (!rows || rpc_read(pid, table, rows, (uint32_t)count * ROW_SIZE)) {
        free(rows);
        return "Item table unreadable";
    }
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        memcpy(&key, rows + (size_t)mid * ROW_SIZE, 4);
        if (key < grant->action) lo = mid + 1; else hi = mid;
    }
    if (lo < count) memcpy(row, rows + (size_t)lo * ROW_SIZE, sizeof row);
    free(rows);
    if (lo >= count) return "Standalone grant not in table";
    memcpy(&key, row, 4);
    memcpy(&entries, row + 8, 8);
    memcpy(&nentries, row + 16, 2);
    if (key != grant->action || !entries || nentries != 1) return "Standalone grant not in table";

    unsigned char op[OP_SIZE];
    uint32_t fields[4];
    if (rpc_read(pid, entries, operation, 8) || !*operation || rpc_read(pid, *operation, op, sizeof op))
        return "Grant action unreadable";
    memcpy(&vtable, op, 8);
    memcpy(&predicate, op + 16, 8);
    memcpy(fields, op + 24, sizeof fields);
    if (vtable != p->base + WG_ADD_VTABLE || predicate || fields[0] != grant->direct || fields[1] != grant->preset ||
        fields[2] != grant->kit || fields[3] != grant->quantity || op[40] != grant->flags)
        return "Grant action changed";
    return NULL;
}

static const char *refusal(uint64_t status) {
    switch (status) {
    case WG_NO_INVENTORY:      return "No character inventory";
    case WG_INVALID_INVENTORY: return "Inventory identity invalid";
    case WG_NOT_READY:         return "Inventory not ready";
    case WG_UNKNOWN_ITEM:      return "Standalone grant not in table";
    case WG_WRONG_ACTION:      return "Grant target not verified";
    case WG_REJECTED:          return "Game rejected request";
    }
    return "Request not verified";
}

/* step "weapon_give": value = the weapon's spec hash */
int weapon_step(Mod *m, uint32_t pid, const NStep *st) {
    Pack *p = m->pack;
    uint32_t spec = (uint32_t)st->sval;
    if (!script_ready(p)) return weapon_result(m, "Build not verified", 0);
    const WeaponGrant *grant = find_grant(spec);
    if (!grant) {
        mods_log("  weapon spec %08X: no verified standalone grant action", spec);
        return weapon_result(m, "No standalone grant available", 0);
    }
    if (!signatures_match(p, pid, weapon_give_signatures, COUNT(weapon_give_signatures), NULL))
        return weapon_result(m, "Helper signature mismatch", 0);
    Player pl;
    switch (player_read(p, pid, &pl, 0)) {
    case PLAYER_OK:   break;
    case PLAYER_NONE: return weapon_result(m, "No player in story mode", 0);
    default:          return weapon_result(m, "Invalid player identity", 0);
    }
    uint64_t operation = 0;
    const char *why = find_operation(p, pid, spec, grant, &operation);
    if (why) return weapon_result(m, why, 0);
    mods_log("  weapon spec %08X: standalone grant %08X", spec, grant->action);

    /* out: status, spec, transaction, failure sentinel, player, inventory present, inventory id */
    uint64_t args[8] = { p->base, pl.ptr, spec, grant->action, operation,
                         grant->direct | ((uint64_t)grant->preset << 32),
                         grant->kit | ((uint64_t)grant->quantity << 32), grant->flags };
    uint64_t out[7] = {0}, now = 0;
    snprintf(m->rtext, sizeof m->rtext, "Requesting...");
    if (script_stub_call(p, pid, &weapon_give_stub, args, 8, 7, out) != 0)
        return weapon_result(m, "Request unconfirmed; see log", 0);
    mods_log("  weapon item %08X: status %llu, transaction %08X, failure sentinel %08X", spec,
             (unsigned long long)out[0], (unsigned)(uint32_t)out[2], (unsigned)(uint32_t)out[3]);
    mods_log("  weapon inventory %08X: local transaction route", (unsigned)(uint32_t)out[6]);
    if (out[0] == WG_ACCEPTED && out[1] == spec && out[2] != out[3] && out[4] == pl.ptr && out[5] &&
        !rpc_read(pid, p->base + GAME_PLAYER, &now, 8) && now == pl.ptr) {
        mods_log("  inventory request accepted; check the weapon wheel. Possession/equipping is not verified.");
        return weapon_result(m, "Request accepted", 1);
    }
    return weapon_result(m, refusal(out[0]), 0);
}
