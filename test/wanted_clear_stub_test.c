/* Execute exactly the generated code. Mocks prove ABI, sequencing and guards;
 * they do not establish the game's appearance HUD behavior. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/wanted.h"
#include "../src/stubs/wanted_clear.h"
typedef struct { uint64_t *args,*ret; uint32_t nargs,nret; } Ctx;
static unsigned char *image;
static _Alignas(16) unsigned char player[0xa0], comp[0xc800];
static unsigned depth, maxdepth, locks, order, missing, badref, keep, change, reapply, remembered;
static void p32(void *p,uint32_t n) { memcpy(p,&n,4); }
static void p64(void *p,uint64_t n) { memcpy(p,&n,8); }
static void lock_(uint64_t p) {
    assert(p==(uintptr_t)image+WC_LOCK);
    depth++;
    locks++;
    if(depth>maxdepth)maxdepth=depth;
}
static void unlock_(uint64_t p) { assert(p==(uintptr_t)image+WC_LOCK && depth); depth--; }
static uint64_t component(uint32_t id) { assert(id==0x60005 && depth==1); return missing ? 0 : (uintptr_t)comp; }
static void reference(uint64_t p,uint64_t *r,int type) {
    assert(p==(uintptr_t)player && type==2 && depth==1);
    r[0]=p;
    r[1]=0x123456789abcdef0ULL;
}
static uint64_t resolve(uint64_t *r) { assert(r[1]==0x123456789abcdef0ULL && depth==1); return badref ? 0 : r[0]; }
__attribute__((noinline,optimize("O0")))
static void set_(uint64_t p,uint32_t level,int x,int y,int z) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && !order);
    assert(p==(uintptr_t)player && !level && x==1 && y==1 && z==1);
    order++;
    p32(comp+0x5efc,0);
    p32(comp+0x5ef8,0);
    /* The actual ordinary reset also clears local snapshot handles/profiles.
     * keep deliberately simulates a failing engine reset, not normal behavior. */
    if(!keep) { p32(comp+0x56c0,0x1ffff); p32(comp+0x58a0,0x1ffff); p32(comp+0x5a80,0x1ffff); }
}
__attribute__((noinline,optimize("O0")))
static void full(Ctx *c) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && depth==1 && order==1);
    order++;
    assert(c->nargs==2 && !c->nret && c->args[0]==(uintptr_t)player && c->args[1]==0x123456789abcdef0ULL);
    lock_((uintptr_t)image+WC_LOCK);
    if(!keep) { p32(comp+0x56c0,0x1ffff); p32(comp+0x58a0,0x1ffff); p32(comp+0x5a80,0x1ffff); }
    if(change) p64(image+WC_PLAYER,0);
    if(reapply) p32(comp+0x5efc,1);
    unlock_((uintptr_t)image+WC_LOCK);
}
static void observers(uint64_t p,int flag) { assert(p==(uintptr_t)player && flag==1 && depth==1 && order==2); order++; }
/* Deliberately dirty high bits: this engine boolean is returned in AL. */
__attribute__((noinline,optimize("O0")))
static uint64_t remembers(uint32_t handle) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15) && handle==0x800a0005 && depth==1 && order==3);
    order++;
    return 0xdeadbeef00000000ULL | remembered;
}
static void bind_(uint64_t off,void *fn) {
    unsigned char b[12]={0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    uint64_t p=(uintptr_t)fn;
    memcpy(b+2,&p,8);
    memcpy(image+off,b,12);
}
static void setup(void) {
    memset(player,0,sizeof player);
    memset(comp,0,sizeof comp);
    depth=maxdepth=locks=order=missing=badref=keep=change=reapply=remembered=0;
    player[0x30]=3;
    p32(player+0x9c,0x60005);
    p64(image+WC_PLAYER,(uintptr_t)player);
    p64(comp+8,(uintptr_t)player|3);
    p32(comp+0x5efc,3);
    p32(comp+0x5ef8,300);
    p32(comp+0x56c0,0x123);
    p32(comp+0x58a0,0x456);
    p32(comp+0x5a80,0x789);
}
static void run(uint64_t *r) {
    memset(r,0,8*sizeof *r);
    uint64_t a[3]={(uintptr_t)image,(uintptr_t)player,0x800a0005};
    Ctx c={a,r,3,8};
    ((void (*)(Ctx *))(image+WC_CAVE))(&c);
    assert(!depth);
}
int main(void) {
    image=mmap(NULL,0xe6b8000,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(image!=MAP_FAILED);
    bind_(WC_LOCK_FN,lock_);
    bind_(WC_UNLOCK_FN,unlock_);
    bind_(WC_COMPONENT,component);
    bind_(WC_REFERENCE,reference);
    bind_(WC_RESOLVE,resolve);
    bind_(WC_SET,set_);
    bind_(WC_FULL_NATIVE,full);
    bind_(WC_OBSERVERS,observers);
    bind_(WC_REMEMBERS,remembers);
    assert(sizeof wanted_clear_code<=WC_LIMIT-WC_CAVE);
    memcpy(image+WC_CAVE,wanted_clear_code,sizeof wanted_clear_code);
    uint64_t r[8];
    setup();
    run(r);
    assert(r[0]==WC_OK && r[1]==3 && r[2]==300 && !r[3] && !r[4] && !r[5] && r[7]==(uintptr_t)player);
    assert(r[6]==(uintptr_t)comp);
    assert(order==4 && locks==2 && maxdepth==2);
    setup();
    p32(comp+0x5efc,0);
    p32(comp+0x5ef8,0);
    run(r);
    assert(r[0]==WC_OK && order==4 && !r[5]);
    setup();
    keep=1;
    run(r);
    assert(r[0]==WC_UNCONFIRMED && r[5]==3 && order==4);
    setup();
    remembered=1;
    run(r);
    assert(r[0]==WC_UNCONFIRMED && r[5]==0x100 && order==4);
    setup();
    reapply=1;
    run(r);
    assert(r[0]==WC_UNCONFIRMED && r[3]==1);
    setup();
    missing=1;
    run(r);
    assert(r[0]==WC_NO_COMPONENT && !order);
    setup();
    p64(comp+8,0);
    run(r);
    assert(r[0]==WC_NO_COMPONENT && !order);
    setup();
    badref=1;
    run(r);
    assert(r[0]==WC_BAD_REFERENCE && !order);
    setup();
    p32(player+0x9c,0x1ffff);
    run(r);
    assert(r[0]==WC_BAD_PED && !order);
    setup();
    player[0x30]=2;
    run(r);
    assert(r[0]==WC_BAD_PED && !order);
    setup();
    p64(image+WC_PLAYER,0);
    run(r);
    assert(r[0]==WC_CHANGED_PLAYER && !order);
    setup();
    change=1;
    run(r);
    assert(r[0]==WC_COMPONENT_CHANGED && order==2 && !r[7]);
    printf("wanted clear stub (%zu bytes): ABI, real reference, normal/full/observer/query order, byte boolean, "
            "recursive lock, retained records/associations, identity guards: PASS\n",sizeof wanted_clear_code);
    munmap(image,0xe6b8000);
    return 0;
}
