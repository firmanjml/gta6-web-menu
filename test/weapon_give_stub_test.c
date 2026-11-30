/* Exact adapter bytes; mocks establish ABI and guards, not console grants. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/weapon_give.h"
#include "../src/stub_weapon_give.h"
typedef struct { uint64_t *args,*ret; uint32_t nargs,nret; } Ctx;
static unsigned char *image;
static _Alignas(16) unsigned char player[0xa0],component_[0x20],inv[0x20],view[0x80],table[48];
static unsigned depth,calls,missing,invalid,unready,reject,change;
static void p32(void *p,uint32_t v) { memcpy(p,&v,4); }
static void p64(void *p,uint64_t v) { memcpy(p,&v,8); }
static void lock_(uint64_t p) { assert(p==(uintptr_t)image+WG_LOCK && !depth); depth++; }
static void unlock_(uint64_t p) { assert(p==(uintptr_t)image+WG_LOCK && depth==1); depth--; }
static uint64_t component(uint32_t id) { assert(depth==1 && id==0x60005); return missing ? 0 : (uintptr_t)component_; }
static uint64_t valid(uint64_t object,uint32_t id) {
    assert(depth==1 && object==0x12345678 && id==0xc0000001);
    return 0xdeadbeefaa550000ULL | !invalid;
}
static uint64_t ready(uint64_t svc) { assert(depth==1 && svc==(uintptr_t)image+WG_SERVICES); return 0xdeadbeefaa550000ULL | !unready; }
__attribute__((noinline,optimize("O0")))
static void give(uint32_t *out,uint64_t ped,uint32_t item,uint32_t tag,uint8_t flag,int mode,void *f0,void *f1,void *f2) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && !calls);
    assert(ped==(uintptr_t)player && item==0xd5dc4865 && tag==WG_DEFAULT && flag==1 && mode==0);
    void *functors[]={f0,f1,f2};
    for(int i=0;i<3;i++) {
        assert(!((uintptr_t)functors[i]&15));
        for(int j=0;j<112;j++) assert(!((unsigned char *)functors[i])[j]);
    }
    calls++; *out=reject ? 0xffffffff : 0; /* zero is a valid non-sentinel ID */
    if(change) p64(image+WG_PLAYER,0);
}
static void bind_(uint64_t off,void *fn) {
    unsigned char b[12]={0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0}; uint64_t p=(uintptr_t)fn;
    memcpy(b+2,&p,8); memcpy(image+off,b,12);
}
static void setup(void) {
    depth=calls=missing=invalid=unready=reject=change=0;
    memset(player,0,sizeof player); memset(component_,0,sizeof component_);
    memset(inv,0,sizeof inv); memset(view,0,sizeof view); memset(table,0,sizeof table);
    player[0x30]=3; p32(player+0x9c,0x60005); p64(image+WG_PLAYER,(uintptr_t)player);
    p64(component_+8,(uintptr_t)player|3); p64(component_+0x18,(uintptr_t)inv);
    p64(inv,0x12345678); p32(inv+8,0xc0000001); p64(inv+0x10,(uintptr_t)view); p64(view+0x70,0x1234);
    p64(image+WG_TABLE,(uintptr_t)table); p32(image+WG_COUNT,2); p32(image+WG_FAIL,0xffffffff);
    p32(table,0x63573cfa); p64(table+8,0x1234); table[16]=1;
    p32(table+24,0xd5dc4865); p64(table+32,0x1234); table[40]=1;
}
static void run(uint64_t *r) {
    memset(r,0,6*sizeof *r);
    uint64_t args[]={(uintptr_t)image,(uintptr_t)player,0xd5dc4865}; Ctx ctx={args,r,3,6};
    ((void (*)(Ctx *))(image+WG_CAVE))(&ctx); assert(!depth);
    for(int i=0;i<128;i++) assert(!image[WG_SERVICES+i]);
}
int main(void) {
    image=mmap(NULL,0xe6b8000,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0); assert(image!=MAP_FAILED);
    bind_(WG_LOCK_FN,lock_); bind_(WG_UNLOCK_FN,unlock_); bind_(WG_COMPONENT,component);
    bind_(WG_VALID,valid); bind_(WG_READY,ready); bind_(WG_GIVE,give);
    assert(sizeof weapon_give_code<=WG_LIMIT-WG_CAVE); memcpy(image+WG_CAVE,weapon_give_code,sizeof weapon_give_code);
    uint64_t r[6]; setup(); run(r);
    assert(r[0]==WG_ACCEPTED && r[1]==0xd5dc4865 && !r[2] && r[3]==0xffffffff && calls==1);
    assert(r[4]==(uintptr_t)player && r[5]==(uintptr_t)inv);
    setup(); reject=1; run(r); assert(r[0]==WG_REJECTED && r[2]==0xffffffff && calls==1);
    setup(); unready=1; run(r); assert(r[0]==WG_NOT_READY && !calls);
    setup(); invalid=1; run(r); assert(r[0]==WG_INVALID_INVENTORY && !calls);
    setup(); missing=1; run(r); assert(r[0]==WG_NO_INVENTORY && !calls);
    setup(); p64(component_+8,0); run(r); assert(r[0]==WG_NO_INVENTORY && !calls);
    setup(); p64(inv+0x10,0); run(r); assert(r[0]==WG_NOT_READY && !calls);
    setup(); p64(view+0x70,0); run(r); assert(r[0]==WG_NOT_READY && !calls);
    setup(); table[40]=0; run(r); assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup(); p32(table+24,0xd5dc4864); run(r); assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup(); p32(image+WG_COUNT,8193); run(r); assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup(); p64(image+WG_PLAYER,0); run(r); assert(r[0]==WG_CHANGED_PLAYER && !calls);
    setup(); player[0x30]=2; run(r); assert(r[0]==WG_BAD_PED && !calls);
    setup(); change=1; run(r); assert(r[0]==WG_CHANGED_PLAYER && calls==1 && !r[4]);
    printf("weapon grant adapter (%zu bytes): nine SysV arguments, aligned empty functors, byte booleans, real sentinel, service/table/identity guards: PASS\n",sizeof weapon_give_code);
    munmap(image,0xe6b8000); return 0;
}
