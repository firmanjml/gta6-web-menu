/* Raw creation queue adapter and persistent job callbacks. Uses the same
 * descriptor/core queue as 0x2ac0790, with no script VM result destination.
 * All closure copies own a reference to the heap block. A late callback after
 * timeout therefore cannot write into a reused mailbox or freed host buffer. */
typedef unsigned long long u64;
typedef unsigned int u32;
typedef struct { u64 *args, *ret; } Ctx;
typedef struct { u64 base, ped; u32 status, refs; u64 job, self; } State;
typedef struct { u64 words[16]; } Callbacks;
typedef u32 (*Create)(void *, u32, Callbacks);
static __attribute__((always_inline)) inline void release(State *s) {
    if (__atomic_sub_fetch(&s->refs, 1, __ATOMIC_ACQ_REL) == 0)
        ((void (*)(void *))(s->base + 0x3a4ca0))(s);
}
void pc_entry(Ctx *c) {
    State *s = (State *)c->args[2];
    u64 base = c->args[0];
    ((void (*)(u64))(base + 0x1050))(base + 0xe6b6f10);
    if (c->args[1]) { release(s); c->ret[0] = 1; }
    else c->ret[0] = ((Create)(base + 0x2af2290))((char *)s + 0x40, 1,
            *(Callbacks *)((char *)s + 0x1b0));
    ((void (*)(u64))(base + 0x1000))(base + 0xe6b6f10);
}
void pc_created(State **context, u32 job, u64 ped) {
    State *s = *context;
    s->ped = ped; s->job = job;
    __atomic_store_n(&s->status, ped ? 1 : 2, __ATOMIC_RELEASE);
}
void pc_failed(State **context, u32 job) {
    State *s = *context; s->job = job;
    if (!__atomic_load_n(&s->status, __ATOMIC_ACQUIRE))
        __atomic_store_n(&s->status, 2, __ATOMIC_RELEASE);
}
void pc_copy(State **dest, State **src) {
    *dest = *src; __atomic_add_fetch(&(*src)->refs, 1, __ATOMIC_RELAXED);
}
void pc_drop(State **context) { release(*context); }
int pc_ready(void) { return 1; }
