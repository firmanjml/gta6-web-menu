#include "../../src/wanted_six.h"

typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef struct { u64 *args,*ret; u32 nargs,nret; } Ctx;

void stub(Ctx *ctx) {
    u64 *args=ctx->args,*ret=ctx->ret,base=args[0];
    for (u32 index=0; index<8; index++) ret[index]=0;
    ((void (*)(u64))(base+WS_LOCK_FN))(base+WS_LOCK);
    u64 player=*(u64 *)(base+WS_PLAYER);
    ret[0]=WS_CHANGED_PLAYER; ret[5]=player;
    if (!player || player!=args[1]) goto done;
    u32 id=*(u32 *)(player+0x9c);
    ret[0]=WS_BAD_PED;
    if (*(u8 *)(player+0x30)!=3 || (id&0x3e0000)!=0x60000 || (id&0x1ffff)==0x1ffff) goto done;
    u64 comp=((u64 (*)(u32))(base+WS_COMPONENT))(id);
    ret[0]=WS_NO_COMPONENT;
    if (!comp || (*(u64 *)(comp+8)&~15ULL)!=player) goto done;
    ret[6]=comp;
    int five=((int (*)(u32))(base+WS_THRESHOLD_FN))(5);
    int six=((int (*)(u32))(base+WS_THRESHOLD_FN))(6);
    int configured=*(int *)(base+WS_CONFIGURED_CAP);
    ret[0]=WS_BAD_THRESHOLD; ret[1]=(u32)six;
    if (five<=0 || six<=five || six>1000000000 || configured<five || configured<six-1) goto done;
    int cap=*(int *)(base+WS_ACTIVE_CAP);
    ((void (*)(int))(base+WS_CAP_FN))(cap<six ? six : cap);
    ret[2]=*(u32 *)(base+WS_ACTIVE_CAP); ret[7]=*(u32 *)(base+WS_MAX_LEVEL);
    ret[0]=WS_CAP_UNCONFIRMED;
    if (*(int *)(base+WS_ACTIVE_CAP)<six || *(int *)(base+WS_MAX_LEVEL)<6) goto done;
    ((void (*)(u64,u32,int,int,int))(base+WS_SET))(player,6,1,1,1);
    ret[0]=WS_CHANGED_PLAYER; ret[5]=*(u64 *)(base+WS_PLAYER);
    if (ret[5]!=player) goto done;
    ret[3]=*(u32 *)(comp+0x5efc); ret[4]=*(u32 *)(comp+0x5ef8);
    ret[2]=*(u32 *)(base+WS_ACTIVE_CAP); ret[7]=*(u32 *)(base+WS_MAX_LEVEL);
    ret[0]=WS_SUBMITTED;
done:
    ((void (*)(u64))(base+WS_UNLOCK_FN))(base+WS_LOCK);
}
