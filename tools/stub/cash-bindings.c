/* Synchronous cash listener binding experiment. The existing cash stub gathers
 * and queues the balances; this also follows live event-0x9a listener bindings
 * through 0x1a4eff0 -> 0x6ed0690 -> the normal property setter, under the native
 * lock. Never enables bridge/storage flags or writes inventory quantities.
 * args[0..4]: existing cash stub inputs; [5]: image base; [6]: existing stub.
 * ret[0..4]: existing result; [5]: status; [6]: accepted balance mask;
 * [7]: matching live listener records (not HUD widgets).
 */
typedef unsigned long long u64;
typedef unsigned int u32;
typedef struct { u64 *args, *ret; } Ctx;
typedef struct Node Node;
typedef struct { u32 capacity, count; Node *items; } Vec;
struct Node { u64 key, owner, callback, flags; Vec children; };
typedef void (*Lock)(u64);
typedef void (*Dispatch)(u64, u64, u32, void *, void *);

void cash_bindings(Ctx *c) {
    u64 *a = c->args, *r = c->ret, base = a[5];
    r[0] = 0; r[5] = 4; r[6] = 0; r[7] = 0;
    ((Lock)(base + 0x1050))(base + 0xe6b6f10);
    u64 manager = *(u64 *)(base + 0xdcecd10);
    if (!manager) goto done;
    ((void (*)(Ctx *))a[6])(c);
    if (!r[0]) goto done;
    r[5] = 2;
    if (*(unsigned char *)(base + 0xc354f30) != 1) goto done;
    r[5] = 3;
    if (*(unsigned char *)(base + 0xc354d30) != 1) goto done;
    Vec stack[8];
    stack[0] = *(Vec *)(manager + 0x4f0 + 0x9a * 0x10);
    unsigned depth = 1, budget = 256;
    r[5] = 5;
    while (depth) {
        Vec *v = &stack[depth - 1];
        if (!v->count) { depth--; continue; }
        if (!budget-- || v->count > 256 || !v->items) { r[5] = 6; break; }
        Node n = *v->items++; v->count--;
        if (n.callback == base + 0x6ee5ca0 && n.owner && n.key == n.owner &&
            *(u64 *)n.owner == base + 0xa1d94d0) {
            r[7]++;
            for (unsigned i = 0; i < 4; i++) {
                /* Read the live key and scope, rather than assuming the
                 * constructor's defaults still apply. Dispatch validates that
                 * binding against the current property table. Its own callback
                 * checks type 8/10 and reports the normal setter's acceptance. */
                u64 binding = n.owner + 0xc8 + i * 0x10;
                unsigned char accepted = 0;
                u64 context[4] = { manager, r[1 + i], 1, (u64)&accepted };
                ((Dispatch)(base + 0x1a4eff0))(manager, *(u64 *)binding,
                    *(u32 *)(binding + 8), context, (void *)(base + 0x6ed0690));
                if (accepted) r[6] |= 1ULL << i;
            }
            r[5] = 1;
        }
        if (n.children.count) {
            if (depth == 8) { r[5] = 6; break; }
            stack[depth++] = n.children;
        }
    }
done:
    ((Lock)(base + 0x1000))(base + 0xe6b6f10);
}
