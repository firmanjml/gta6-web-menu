#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/wanted.h"
#include "../src/stubs/wanted_six.h"

typedef struct { uint64_t *args,*ret; uint32_t nargs,nret; } Ctx;
static unsigned char *image;
static _Alignas(16) unsigned char player[0xa0], comp[0xc800];
static unsigned depth, locks, order, missing, capfail, levelfail, change, delayed;
static int five, six, expected_cap;
static void p32(void *address,uint32_t value) { memcpy(address,&value,4); }
static void p64(void *address,uint64_t value) { memcpy(address,&value,8); }
static uint32_t g32(void *address) { uint32_t value; memcpy(&value,address,4); return value; }
static void lock_(uint64_t address) { assert(address==(uintptr_t)image+WS_LOCK && !depth); depth++; locks++; }
static void unlock_(uint64_t address) { assert(address==(uintptr_t)image+WS_LOCK && depth==1); depth--; }
static uint64_t component(uint32_t id) {
    assert(id==0x60005 && depth==1 && !order);
    return missing ? 0 : (uintptr_t)comp;
}
__attribute__((noinline,optimize("O0")))
static int threshold(uint32_t level) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && order<2);
    assert(level==5+order);
    order++;
    return level==5 ? five : six;
}
__attribute__((noinline,optimize("O0")))
static void cap_(int points) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && order==2);
    assert(points==expected_cap);
    order++;
    if (!capfail) p32(image+WS_ACTIVE_CAP,(uint32_t)points);
    if (!levelfail) p32(image+WS_MAX_LEVEL,6);
}
__attribute__((noinline,optimize("O0")))
static void set_(uint64_t ped,uint32_t level,int first,int second,int third) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && order==3);
    assert(ped==(uintptr_t)player && level==6 && first==1 && second==1 && third==1);
    assert(g32(image+WS_ACTIVE_CAP)>=(uint32_t)six && g32(image+WS_MAX_LEVEL)>=6);
    order++;
    if (!delayed) { p32(comp+0x5efc,6); p32(comp+0x5ef8,(uint32_t)six); }
    if (change) p64(image+WS_PLAYER,0);
}
static void bind_(uint64_t offset,void *function) {
    unsigned char bytes[12]={0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    uint64_t address=(uintptr_t)function;
    memcpy(bytes+2,&address,8);
    memcpy(image+offset,bytes,12);
}
static void setup(void) {
    memset(player,0,sizeof player);
    memset(comp,0,sizeof comp);
    depth=locks=order=missing=capfail=levelfail=change=delayed=0;
    five=9500;
    six=17011;
    expected_cap=17011;
    player[0x30]=3;
    p32(player+0x9c,0x60005);
    p64(image+WS_PLAYER,(uintptr_t)player);
    p64(comp+8,(uintptr_t)player|3);
    p32(comp+0x5efc,5);
    p32(comp+0x5ef8,17010);
    p32(image+WS_CONFIGURED_CAP,17010);
    p32(image+WS_ACTIVE_CAP,17010);
    p32(image+WS_MAX_LEVEL,6);
}
static void run(uint64_t *ret) {
    memset(ret,0xa5,8*sizeof *ret);
    uint64_t args[2]={(uintptr_t)image,(uintptr_t)player};
    Ctx ctx={args,ret,2,8};
    ((void (*)(Ctx *))(image+WS_CAVE))(&ctx);
    assert(!depth && locks==1);
    assert(g32(image+WS_CONFIGURED_CAP)==17010 || ret[0]==WS_BAD_THRESHOLD);
}
int main(void) {
    image=mmap(NULL,0xe6b8000,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(image!=MAP_FAILED);
    bind_(WS_LOCK_FN,lock_);
    bind_(WS_UNLOCK_FN,unlock_);
    bind_(WS_COMPONENT,component);
    bind_(WS_THRESHOLD_FN,threshold);
    bind_(WS_CAP_FN,cap_);
    bind_(WS_SET,set_);
    assert(sizeof wanted_six_code<=WS_LIMIT-WS_CAVE);
    memcpy(image+WS_CAVE,wanted_six_code,sizeof wanted_six_code);
    uint64_t ret[8];
    setup();
    run(ret);
    assert(ret[0]==WS_SUBMITTED && ret[1]==17011 && ret[2]==17011 && ret[3]==6 && ret[4]==17011 && ret[7]==6
            && order==4);
    assert(ret[5]==(uintptr_t)player && ret[6]==(uintptr_t)comp);
    setup();
    expected_cap=20000;
    p32(image+WS_ACTIVE_CAP,20000);
    run(ret);
    assert(ret[0]==WS_SUBMITTED && ret[2]==20000 && order==4);
    setup();
    p32(image+WS_MAX_LEVEL,5);
    run(ret);
    assert(ret[0]==WS_SUBMITTED && ret[7]==6 && order==4);
    setup();
    delayed=1;
    run(ret);
    assert(ret[0]==WS_SUBMITTED && ret[3]==5 && ret[4]==17010 && order==4);
    setup();
    p32(image+WS_CONFIGURED_CAP,17009);
    run(ret);
    assert(ret[0]==WS_BAD_THRESHOLD && order==2 && g32(image+WS_ACTIVE_CAP)==17010);
    setup();
    p32(image+WS_CONFIGURED_CAP,9499);
    run(ret);
    assert(ret[0]==WS_BAD_THRESHOLD && order==2);
    setup();
    five=0;
    run(ret);
    assert(ret[0]==WS_BAD_THRESHOLD && order==2);
    setup();
    six=five;
    run(ret);
    assert(ret[0]==WS_BAD_THRESHOLD && order==2);
    setup();
    six=-1;
    run(ret);
    assert(ret[0]==WS_BAD_THRESHOLD && order==2);
    setup();
    six=1000000001;
    run(ret);
    assert(ret[0]==WS_BAD_THRESHOLD && order==2);
    setup();
    capfail=1;
    run(ret);
    assert(ret[0]==WS_CAP_UNCONFIRMED && order==3 && ret[2]==17010);
    setup();
    levelfail=1;
    p32(image+WS_MAX_LEVEL,5);
    run(ret);
    assert(ret[0]==WS_CAP_UNCONFIRMED && order==3 && ret[7]==5);
    setup();
    change=1;
    run(ret);
    assert(ret[0]==WS_CHANGED_PLAYER && order==4 && !ret[5] && !ret[3] && !ret[4]);
    setup();
    missing=1;
    run(ret);
    assert(ret[0]==WS_NO_COMPONENT && !order);
    setup();
    p64(comp+8,0);
    run(ret);
    assert(ret[0]==WS_NO_COMPONENT && !order);
    setup();
    p32(player+0x9c,0x1ffff);
    run(ret);
    assert(ret[0]==WS_BAD_PED && !order);
    setup();
    p32(player+0x9c,0x40005);
    run(ret);
    assert(ret[0]==WS_BAD_PED && !order);
    setup();
    player[0x30]=2;
    run(ret);
    assert(ret[0]==WS_BAD_PED && !order);
    setup();
    p64(image+WS_PLAYER,0);
    run(ret);
    assert(ret[0]==WS_CHANGED_PLAYER && !order);
    setup();
    p64(image+WS_PLAYER,(uintptr_t)player+16);
    run(ret);
    assert(ret[0]==WS_CHANGED_PLAYER && !order);
    printf("wanted six stub (%zu bytes): engine cap/set ABI, one-point ceiling, thresholds, owner/player guards, "
            "delayed readback, lock release: PASS\n",sizeof wanted_six_code);
    munmap(image,0xe6b8000);
    return 0;
}
