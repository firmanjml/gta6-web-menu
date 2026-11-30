/* One script visit under the recursive native lock. Both reset branches clear
 * local appearance data. The full native also blanks snapshot bookkeeping;
 * observer cleanup erases tracked recognition associations. WC_REMEMBERS checks
 * those associations afterward. No direct game-state writes.
 * args: base, expected player, recognition map key (full upper control bits).
 * ret: status, old stars/points, new stars/points, retained snapshot count
 * (bit 8 = tracked association present), component pointer, actual player.
 */
#include "../../src/wanted_clear.h"
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef struct { u64 *args,*ret; u32 nargs,nret; } Ctx;
void stub(Ctx *ctx) {
    u64 *a=ctx->args,*r=ctx->ret,base=a[0];
    ((void (*)(u64))(base+WC_LOCK_FN))(base+WC_LOCK);
    u64 player=*(u64 *)(base+WC_PLAYER), comp=0, ref[2];
    r[0]=WC_CHANGED_PLAYER; r[7]=player;
    if (!player || player!=a[1]) goto done;
    u32 id=*(u32 *)(player+0x9c);
    r[0]=WC_BAD_PED;
    if (*(u8 *)(player+0x30)!=3 || (id&0x3e0000)!=0x60000 || (id&0x1ffff)==0x1ffff) goto done;
    comp=((u64 (*)(u32))(base+WC_COMPONENT))(id); r[0]=WC_NO_COMPONENT;
    if (!comp || (*(u64 *)(comp+8)&~15ULL)!=player) goto done;
    /* The recovered constructor writes all 16 reference bytes. */
    ((void (*)(u64,u64 *,int))(base+WC_REFERENCE))(player,ref,2);
    r[0]=WC_BAD_REFERENCE;
    if (((u64 (*)(u64 *))(base+WC_RESOLVE))(ref)!=player) goto done;
    r[1]=*(u32 *)(comp+0x5efc); r[2]=*(u32 *)(comp+0x5ef8);
    ((void (*)(u64,u32,int,int,int))(base+WC_SET))(player,0,1,1,1);
    Ctx nc={ref,r+6,2,0}; /* This void native does not write return slots. */
    ((void (*)(Ctx *))(base+WC_FULL_NATIVE))(&nc);
    r[0]=WC_COMPONENT_CHANGED; r[7]=*(u64 *)(base+WC_PLAYER);
    /* Both recovered reset paths retain the component itself; only its owned
     * record buffers are reset. Keep it under the outer lock through readback. */
    if (r[7]!=player) goto done;
    ((void (*)(u64,int))(base+WC_OBSERVERS))(player,1);
    r[3]=*(u32 *)(comp+0x5efc); r[4]=*(u32 *)(comp+0x5ef8);
    u32 retained=0;
    for (u32 i=0; i<3; i++)
        retained+=(*(u32 *)(comp+0x56c0+i*0x1e0)!=0x1ffff);
    r[5]=retained | ((u32)((u8 (*)(u32))(base+WC_REMEMBERS))((u32)a[2]) << 8);
    r[6]=comp;
    r[0]=(r[3]|r[4]|r[5]) ? WC_UNCONFIRMED : WC_OK;
done:
    ((void (*)(u64))(base+WC_UNLOCK_FN))(base+WC_LOCK);
}
