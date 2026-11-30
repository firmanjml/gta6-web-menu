/* Script-thread adapter for this eboot's nine-argument inventory grant.
 * Empty engine functors have no callback or destructor to retain; the game
 * copies their contents, never our stack storage. No service/identity patches.
 * args: base, expected player, inventory item hash.
 * ret: status, item, transaction, failure sentinel, actual player, inventory.
 */
#include "../../src/weapon_give.h"
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef struct { u64 *args,*ret; u32 nargs,nret; } Ctx;
void stub(Ctx *ctx) {
    u64 *a=ctx->args,*r=ctx->ret,base=a[0];
    ((void (*)(u64))(base+WG_LOCK_FN))(base+WG_LOCK);
    u64 player=*(u64 *)(base+WG_PLAYER),comp=0,inv=0;
    u32 item=(u32)a[2],fail=*(u32 *)(base+WG_FAIL),out=fail;
    r[0]=WG_CHANGED_PLAYER; r[1]=item; r[2]=fail; r[3]=fail; r[4]=player; r[5]=0;
    if (!player || player!=a[1]) goto done;
    u32 id=*(u32 *)(player+0x9c);
    r[0]=WG_BAD_PED;
    if (*(u8 *)(player+0x30)!=3 || (id&0x3e0000)!=0x60000 || (id&0x1ffff)==0x1ffff) goto done;
    comp=((u64 (*)(u32))(base+WG_COMPONENT))(id);
    r[0]=WG_NO_INVENTORY;
    if (!comp || (*(u64 *)(comp+8)&~15ULL)!=player || !(inv=*(u64 *)(comp+0x18))) goto done;
    r[5]=inv; r[0]=WG_INVALID_INVENTORY;
    if (!((u8 (*)(u64,u32))(base+WG_VALID))(*(u64 *)inv,*(u32 *)(inv+8))) goto done;
    r[0]=WG_NOT_READY;
    u64 view=*(u64 *)(inv+0x10);
    if (!view || !*(u64 *)(view+0x70) || !((u8 (*)(u64))(base+WG_READY))(base+WG_SERVICES)) goto done;
    r[0]=WG_UNKNOWN_ITEM;
    u64 table=*(u64 *)(base+WG_TABLE);
    u32 count=*(u32 *)(base+WG_COUNT);
    if (!table || !item || !count || count>8192) goto done;
    u32 lo=0,hi=count;
    while (lo<hi) {
        u32 mid=lo+(hi-lo)/2;
        if (*(u32 *)(table+mid*24ULL)<item) lo=mid+1; else hi=mid;
    }
    if (lo>=count || *(u32 *)(table+lo*24ULL)!=item || !*(u64 *)(table+lo*24ULL+8) || !*(unsigned short *)(table+lo*24ULL+16)) goto done;
    u64 functors[3][14] __attribute__((aligned(16)))={{0}};
    ((void (*)(u32 *,u64,u32,u32,u8,u32,void *,void *,void *))(base+WG_GIVE))
        (&out,player,item,WG_DEFAULT,1,0,functors[0],functors[1],functors[2]);
    r[2]=out; r[4]=*(u64 *)(base+WG_PLAYER);
    r[0]=r[4]!=player ? WG_CHANGED_PLAYER : out==fail ? WG_REJECTED : WG_ACCEPTED;
done:
    ((void (*)(u64))(base+WG_UNLOCK_FN))(base+WG_LOCK);
}
