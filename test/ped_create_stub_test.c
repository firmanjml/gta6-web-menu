/* Execute the shipped bytes, including the 128-byte by-value SysV callback
 * argument. This tests our ABI and lifetime management, not engine behavior. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/ped.h"
#include "../src/stubs/ped_create.h"
typedef struct { uint64_t *args, *ret; } Ctx;
typedef struct { uint64_t base, ped; uint32_t status, refs; uint64_t job, self; } State;
typedef struct { uint64_t words[16]; } Callbacks;
typedef void (*Copy)(State **, State **);
typedef void (*Drop)(State **);
typedef void (*Created)(State **, uint32_t, uint64_t);
static unsigned char *image, block[PC_SIZE];
static State *s=(State *)block, *closure, *copy;
static unsigned depth, locks, frees, reject;
static Callbacks saved;
static void lock_(uint64_t p) { assert(p==(uintptr_t)image+0xe6b6f10 && !depth); depth++; locks++; }
static void unlock_(uint64_t p) { assert(p==(uintptr_t)image+0xe6b6f10 && depth==1); depth--; }
static void free_(void *p) { assert(p==block && !s->refs); frees++; assert(frees==1); }
__attribute__((noinline,optimize("O0")))
static uint32_t queue_(void *desc, uint32_t flag, Callbacks cb) {
    assert(((uintptr_t)__builtin_frame_address(0)&15)==0 && depth==1);
    assert(desc==block+PC_DESC && flag==1);
    assert(!memcmp(&cb,block+PC_CALLBACKS,sizeof cb));
    assert(cb.words[0]==(uintptr_t)&s->self);
    assert(cb.words[1]==(uintptr_t)image+PC_CAVE+PC_CREATED);
    assert(cb.words[2]==(uintptr_t)image+PC_CAVE+PC_COPY);
    assert(cb.words[3]==(uintptr_t)image+PC_CAVE+PC_DROP);
    for (int i=4;i<16;i++) if (i!=9) assert(!cb.words[i]);
    assert(cb.words[9]==(uintptr_t)image+PC_CAVE+PC_READY);
    assert(((int (*)(void))(uintptr_t)cb.words[9])()==1);
    saved=cb;
    if (reject) return UINT32_MAX;
    /* The game's functor wrapper passes the source context pointer itself. */
    ((Copy)(uintptr_t)cb.words[2])(&closure,(State **)(uintptr_t)cb.words[0]);
    assert(closure==s && s->refs==2);
    ((Copy)(uintptr_t)cb.words[2])(&copy,&closure);
    assert(copy==s && s->refs==3);
    ((Drop)(uintptr_t)cb.words[3])(&copy);
    assert(s->refs==2 && !frees);
    return 0x123;
}
static void bind_(uint64_t off, void *fn) {
    unsigned char b[12]={0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    uint64_t p=(uintptr_t)fn;
    memcpy(b+2,&p,8);
    memcpy(image+off,b,12);
}
static void setup(void) {
    memset(block,0,sizeof block);
    s->base=(uintptr_t)image;
    s->refs=1;
    s->self=(uintptr_t)s;
    uint64_t *cb=(uint64_t *)(block+PC_CALLBACKS);
    cb[0]=(uintptr_t)&s->self;
    cb[1]=(uintptr_t)image+PC_CAVE+PC_CREATED;
    cb[2]=(uintptr_t)image+PC_CAVE+PC_COPY;
    cb[3]=(uintptr_t)image+PC_CAVE+PC_DROP;
    cb[9]=(uintptr_t)image+PC_CAVE+PC_READY;
    closure=copy=NULL;
    depth=locks=frees=reject=0;
}
static uint64_t run(unsigned mode) {
    uint64_t a[3]={(uintptr_t)image,mode,(uintptr_t)block}, r=0;
    Ctx c={a,&r};
    ((void (*)(Ctx *))(image+PC_CAVE+PC_ENTRY))(&c);
    assert(!depth);
    return r;
}
int main(void) {
    image=mmap(NULL,0xe6b8000,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(image!=MAP_FAILED);
    bind_(0x1050,lock_);
    bind_(0x1000,unlock_);
    bind_(PC_FREE,free_);
    bind_(PC_QUEUE,queue_);
    assert(sizeof ped_create_code<=PC_LIMIT-PC_CAVE);
    memcpy(image+PC_CAVE,ped_create_code,sizeof ped_create_code);
    setup();
    assert(run(0)==0x123 && locks==1);
    ((Created)(uintptr_t)saved.words[1])(&closure,0x123,0xabcdef);
    assert(s->status==1 && s->ped==0xabcdef && s->job==0x123);
    ((Drop)(uintptr_t)saved.words[3])(&closure);
    assert(s->refs==1 && !frees);
    assert(run(1)==1 && frees==1 && locks==2);
    /* Timeout: host releases first, then a late engine callback and destructor. */
    setup();
    assert(run(0)==0x123);
    assert(run(1)==1 && s->refs==1 && !frees);
    ((Created)(uintptr_t)saved.words[1])(&closure,0x123,0x987654);
    assert(s->status==1 && s->ped==0x987654 && !frees);
    ((Drop)(uintptr_t)saved.words[3])(&closure);
    assert(frees==1);
    setup();
    reject=1;
    assert(run(0)==UINT32_MAX && s->refs==1);
    run(1);
    assert(frees==1);
    setup();
    run(0);
    ((Created)(uintptr_t)saved.words[1])(&closure,0x123,0);
    assert(s->status==2 && !s->ped);
    run(1);
    assert(!frees);
    ((Drop)(uintptr_t)saved.words[3])(&closure);
    assert(frees==1);
    printf("ped creation stub (%zu bytes): SysV callbacks, exact entity, reference copies, rejection, late "
            "completion: PASS\n",sizeof ped_create_code);
    munmap(image,0xe6b8000);
    return 0;
}
