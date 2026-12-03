/* game.c: reading the things several features need from the game's memory. Read only. */
#include <stdio.h>
#include <string.h>
#include "game.h"
#include "ps5rpc.h"

int pos_ok(float v) {
    return v == v && v > -100000.0f && v < 100000.0f;
}

void entity_pos(const unsigned char *ent, float *x, float *y, float *z) {
    float fx, fy, fz;
    int16_t sx, sy;
    memcpy(&fx, ent + ENT_POS, 4);
    memcpy(&fy, ent + ENT_POS + 4, 4);
    memcpy(&fz, ent + ENT_POS + 8, 4);
    memcpy(&sx, ent + ENT_SECTOR, 2);
    memcpy(&sy, ent + ENT_SECTOR + 2, 2);
    *x = fx + 32.0f * sx;
    *y = fy + 32.0f * sy;
    *z = fz;
}

int player_read(Pack *p, uint32_t pid, Player *pl, int with_pool) {
    memset(pl, 0, sizeof *pl);
    if (rpc_read(pid, p->base + GAME_PLAYER, &pl->ptr, 8) != 0 || !pl->ptr ||
        rpc_read(pid, pl->ptr, pl->ent, sizeof pl->ent) != 0)
        return PLAYER_NONE;
    memcpy(&pl->id, pl->ent + ENT_ID, 4);
    pl->slot = ID_SLOT(pl->id);
    if (pl->ent[ENT_TYPE] != ENT_TYPE_PED || !ID_IS_PED(pl->id) || pl->slot == ID_NONE) return PLAYER_IDENTITY;
    if (!with_pool) return PLAYER_OK;

    unsigned char head[POOL_HEAD];
    if (rpc_read(pid, p->base + GAME_PED_POOL, &pl->pool, 8) != 0 || !pl->pool ||
        rpc_read(pid, pl->pool, head, sizeof head) != 0)
        return PLAYER_POOL;
    memcpy(&pl->objects, head + POOL_OBJECTS, 8);
    memcpy(&pl->stride, head + POOL_STRIDE, 4);
    memcpy(&pl->cap, head + POOL_CAPACITY, 4);
    memcpy(&pl->controls, head + POOL_CONTROLS, 8);
    memcpy(&pl->mask, head + POOL_MASK, 4);
    if (!pl->objects || !pl->controls || !pl->mask || pl->stride < ENT_HEAD || pl->stride > 0x10000 ||
        !pl->cap || pl->cap > POOL_MAX_CAP || pl->slot >= pl->cap ||
        pl->objects + (uint64_t)pl->slot * pl->stride != pl->ptr)
        return PLAYER_POOL;
    if (rpc_read(pid, pl->controls + (uint64_t)pl->slot * 4, &pl->state, 4) != 0 || (~pl->state & pl->mask))
        return PLAYER_INACTIVE;
    return PLAYER_OK;
}

int clock_state(Pack *p, uint32_t pid, char *out, int len) {
    uint32_t hms[3];
    if (rpc_read(pid, p->base + GAME_CLOCK_HMS, hms, sizeof hms) != 0) return ST_ERR;
    if (hms[0] > 23 || hms[1] > 59 || hms[2] > 59) return ST_NA;
    snprintf(out, len, "%02u:%02u", hms[0], hms[1]);
    return ST_ON;
}
