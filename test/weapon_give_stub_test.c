/* Exact adapter bytes; mocks establish ABI and guards, not console grants. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/weapon.h"
#include "../src/stubs/weapon_give.h"
typedef struct { uint64_t *args,*ret; uint32_t nargs,nret; } Ctx;
static unsigned char *image;
static _Alignas(16) unsigned char player[0xa0],component_[0x20],inv[0x20],view[0x80],table[48],operation[48],spec[48],
        manager[16],transaction[0x180];
static uint64_t operations[1];
static unsigned depth,calls,missing,invalid,unready,reject,change,badtarget,allocfail,empty,allocations,submissions,
        cleanups;
static void p32(void *p,uint32_t v) { memcpy(p,&v,4); }
static void p64(void *p,uint64_t v) { memcpy(p,&v,8); }
static void lock_(uint64_t p) { assert(p==(uintptr_t)image+WG_LOCK && !depth); depth++; }
static void unlock_(uint64_t p) { assert(p==(uintptr_t)image+WG_LOCK && depth==1); depth--; }
static uint64_t component(uint32_t id) { assert(depth==1 && id==0x60005); return missing ? 0 : (uintptr_t)component_; }
static uint64_t lookup(uint64_t object,uint32_t id) {
    assert(depth==1 && object==(uintptr_t)manager && id==0xc0000003);
    return invalid ? (uintptr_t)view : (uintptr_t)inv;
}
static uint64_t ready(uint64_t svc) {
    assert(depth==1 && svc==(uintptr_t)image+WG_SERVICES);
    return 0xdeadbeefaa550000ULL | !unready;
}
static uint64_t resolve(uint64_t op) {
    assert(depth==1 && op==(uintptr_t)operation);
    return badtarget ? 0 : (uintptr_t)spec;
}
static uint64_t allocate(uint64_t inventory,uint8_t flag,uint32_t tag,uint32_t mode) {
    assert(depth==1 && inventory==(uintptr_t)inv && !flag && tag==WG_DEFAULT && !mode);
    assert(!allocations++ && !calls && !submissions);
    return allocfail ? 0 : (uintptr_t)transaction;
}
__attribute__((noinline,optimize("O0")))
static void add(uint64_t op,uint64_t ped,uint64_t context,uint64_t *state,uint64_t txn,uint8_t mode,uint32_t tag) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && !calls);
    assert(op==(uintptr_t)operation && ped==(uintptr_t)player && !context && tag==WG_DEFAULT && !mode);
    assert(txn==(uintptr_t)transaction && allocations==1 && !submissions);
    for(unsigned index=0;index<4;index++) assert(!state[index]);
    state[1]=0x8000000000000000ULL;
    state[2]=0x1234;
    calls++;
    p32(transaction+0x16c,!empty);
}
static void submit(uint32_t *out,uint64_t inventory,uint64_t *txn) {
    assert(depth==1 && inventory==(uintptr_t)inv && *txn==(uintptr_t)transaction);
    assert(allocations==1 && calls==1 && !submissions++);
    uint32_t sentinel;
    memcpy(&sentinel,image+WG_FAIL,4);
    *out=reject || empty ? sentinel : sentinel ? 0 : 0x12340001;
    if(reject || empty) { *txn=0; cleanups++; }
    if(change) p64(image+WG_PLAYER,0);
}
static void bind_(uint64_t off,void *fn) {
    unsigned char b[12]={0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    uint64_t p=(uintptr_t)fn;
    memcpy(b+2,&p,8);
    memcpy(image+off,b,12);
}
static void setup(void) {
    depth=calls=missing=invalid=unready=reject=change=badtarget=allocfail=empty=allocations=submissions=cleanups=0;
    memset(player,0,sizeof player);
    memset(component_,0,sizeof component_);
    memset(inv,0,sizeof inv);
    memset(view,0,sizeof view);
    memset(table,0,sizeof table);
    memset(operation,0,sizeof operation);
    memset(spec,0,sizeof spec);
    memset(transaction,0,sizeof transaction);
    player[0x30]=3;
    p32(player+0x9c,0x60005);
    p64(image+WG_PLAYER,(uintptr_t)player);
    p64(component_+8,(uintptr_t)player|3);
    p64(component_+0x18,(uintptr_t)inv);
    p64(inv,0x12345678);
    p32(inv+8,0xc0000003);
    p64(inv+0x10,(uintptr_t)view);
    p64(view+0x70,0x1234);
    p64(image+WG_MANAGER,(uintptr_t)manager);
    /* The engine loads a u16; the following word is independent data. */
    p64(image+WG_TABLE,(uintptr_t)table);
    p32(image+WG_COUNT,0xa55a0002);
    p32(image+WG_FAIL,0xffffffff);
    p32(table,0x63573cfa);
    p64(table+8,0x1234);
    table[16]=1;
    p32(table+24,0x6b1fa28f);
    p64(table+32,(uintptr_t)operations);
    table[40]=1;
    operations[0]=(uintptr_t)operation;
    p64(operation,(uintptr_t)image+WG_ADD_VTABLE);
    p32(operation+24,0x362c337e);
    p32(operation+36,72);
    p32(spec+0x1c,0x362c337e);
}
static void run(uint64_t *r) {
    memset(r,0,7*sizeof *r);
    uint64_t args[]={(uintptr_t)image,(uintptr_t)player,0x362c337e,0x6b1fa28f,(uintptr_t)operation,0x362c337e,
            72ULL<<32,0};
    Ctx ctx={args,r,8,7};
    ((void (*)(Ctx *))(image+WG_CAVE))(&ctx);
    assert(!depth);
    for(int i=0;i<128;i++) assert(!image[WG_SERVICES+i]);
}
int main(void) {
    image=mmap(NULL,0xe6b8000,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(image!=MAP_FAILED);
    bind_(WG_LOCK_FN,lock_);
    bind_(WG_UNLOCK_FN,unlock_);
    bind_(WG_COMPONENT,component);
    bind_(WG_LOOKUP,lookup);
    bind_(WG_READY,ready);
    bind_(WG_ALLOC,allocate);
    bind_(WG_ADD,add);
    bind_(WG_SUBMIT,submit);
    bind_(WG_RESOLVE_SPEC,resolve);
    assert(sizeof weapon_give_code<=WG_LIMIT-WG_CAVE);
    memcpy(image+WG_CAVE,weapon_give_code,sizeof weapon_give_code);
    uint64_t r[7];
    setup();
    run(r);
    assert(r[0]==WG_ACCEPTED && r[1]==0x362c337e && !r[2] && r[3]==0xffffffff && calls==1);
    assert(r[4]==(uintptr_t)player && r[5]==(uintptr_t)inv && r[6]==0xc0000003);
    assert(allocations==1 && submissions==1 && !cleanups);
    setup();
    reject=1;
    run(r);
    assert(r[0]==WG_REJECTED && r[2]==0xffffffff && calls==1);
    assert(submissions==1 && cleanups==1);
    setup();
    empty=1;
    run(r);
    assert(r[0]==WG_REJECTED && calls==1 && submissions==1 && cleanups==1);
    setup();
    allocfail=1;
    run(r);
    assert(r[0]==WG_REJECTED && allocations==1 && !calls && !submissions);
    setup();
    p32(image+WG_FAIL,0);
    run(r);
    assert(r[0]==WG_ACCEPTED && r[2]==0x12340001 && !r[3]);
    setup();
    p32(image+WG_FAIL,0);
    reject=1;
    run(r);
    assert(r[0]==WG_REJECTED && !r[2] && cleanups==1);
    setup();
    unready=1;
    run(r);
    assert(r[0]==WG_NOT_READY && !calls);
    setup();
    invalid=1;
    run(r);
    assert(r[0]==WG_INVALID_INVENTORY && !calls);
    assert(!allocations && !submissions);
    setup();
    p64(image+WG_MANAGER,0);
    run(r);
    assert(r[0]==WG_INVALID_INVENTORY && !allocations);
    setup();
    missing=1;
    run(r);
    assert(r[0]==WG_NO_INVENTORY && !calls);
    setup();
    p64(component_+8,0);
    run(r);
    assert(r[0]==WG_NO_INVENTORY && !calls);
    setup();
    p64(inv+0x10,0);
    run(r);
    assert(r[0]==WG_NOT_READY && !calls);
    setup();
    p64(view+0x70,0);
    run(r);
    assert(r[0]==WG_NOT_READY && !calls);
    setup();
    table[40]=0;
    run(r);
    assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup();
    p32(table+24,0x6b1fa28e);
    run(r);
    assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup();
    table[40]=2;
    run(r);
    assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup();
    badtarget=1;
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p32(spec+0x1c,0x25eae03c);
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p64(operation,0);
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p64(operation+16,1);
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p32(operation+28,1);
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p32(operation+32,1);
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p32(operation+36,9999);
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    operation[40]=4;
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    operations[0]=(uintptr_t)spec;
    run(r);
    assert(r[0]==WG_WRONG_ACTION && !calls);
    setup();
    p32(image+WG_COUNT,0xa55a0000);
    run(r);
    assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup();
    p32(image+WG_COUNT,8193);
    run(r);
    assert(r[0]==WG_UNKNOWN_ITEM && !calls);
    setup();
    p64(image+WG_PLAYER,0);
    run(r);
    assert(r[0]==WG_CHANGED_PLAYER && !calls);
    setup();
    player[0x30]=2;
    run(r);
    assert(r[0]==WG_BAD_PED && !calls);
    setup();
    change=1;
    run(r);
    assert(r[0]==WG_CHANGED_PLAYER && calls==1 && !r[4]);
    printf("weapon grant adapter (%zu bytes): registered C0000003 inventory, allocation/add/submit ABI, failure "
            "cleanup, byte readiness, real sentinel, service/table/identity guards: PASS\n",sizeof weapon_give_code);
    munmap(image,0xe6b8000);
    return 0;
}
