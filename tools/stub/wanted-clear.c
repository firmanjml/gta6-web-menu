/* One script visit, under the game's recursive native lock. Normal wanted-zero
 * retains three search snapshots; native 6BBAD60 follows the non-preserving
 * reset path. Use the native for its own validation/notification, then the
 * observer helper seen in the game's lower-wanted cheat. No direct state writes.
 * args: base, expected player. ret: status, old stars/points, new stars/points,
 * nonempty snapshot handles, reserved, actual player pointer. */
#include "../../src/wanted_clear.h"
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef struct { u64 *args,*ret; u32 nargs,nret; } Ctx;
void stub(Ctx *ctx) {
    u64 *a=ctx->args,*r=ctx->ret,base=a[0];
    ((void (*)(u64))(base+WC_LOCK_FN))(base+WC_LOCK);
    u64 player=*(u64 *)(base+WC_PLAYER), comp=0, ref[2]={0};
    r[0]=WC_CHANGED_PLAYER; r[7]=player;
    if (!player || player!=a[1]) goto done;
    u32 id=*(u32 *)(player+0x9c);
    r[0]=WC_BAD_PED;
    if (*(u8 *)(player+0x30)!=3 || (id&0x3e0000)!=0x60000 || (id&0x1ffff)==0x1ffff) goto done;
    comp=((u64 (*)(u32))(base+WC_COMPONENT))(id); r[0]=WC_NO_COMPONENT;
    if (!comp || (*(u64 *)(comp+8)&~15ULL)!=player) goto done;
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
    r[5]=(*(u32 *)(comp+0x56c0)!=0x1ffff)+(*(u32 *)(comp+0x58a0)!=0x1ffff)+(*(u32 *)(comp+0x5a80)!=0x1ffff);
    r[0]=(r[3]|r[4]|r[5]) ? WC_UNCONFIRMED : WC_OK;
done:
    ((void (*)(u64))(base+WC_UNLOCK_FN))(base+WC_LOCK);
}
