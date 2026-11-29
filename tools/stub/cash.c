/* Mailbox stub for the experimental cash notification. Runs in one script-thread visit.
 * args: player pointer slot, inventory-component resolver, currency-total helper,
 *       category/item amount helper, four-balance event emitter.
 * ret: 0 = player/inventory absent, 1 = emitter returned; then the four balances.
 * A returned emitter does not prove that the HUD consumed the notification.
 * No transaction-context function is called and no inventory amount is written here.
 */
typedef unsigned long long u64;
typedef unsigned int u32;
typedef struct { u64 *args; u64 *ret; } Ctx;
typedef u64 (*Component)(u32);
typedef u64 (*Total)(u64);
typedef u64 (*Amount)(u64, u32, u32);
typedef void (*Emit)(u64, u64, u64, u64);

void cash(Ctx *c) {
    u64 *a = c->args, *r = c->ret;
    r[0] = 0;
    u64 player = *(u64 *)a[0];
    if (!player) return;
    u64 component = ((Component)a[1])(*(u32 *)(player + 0x9c));
    if (!component) return;
    u64 inventory = *(u64 *)(component + 0x18);
    if (!inventory) return;
    u64 total = ((Total)a[2])(inventory);
    Amount amount = (Amount)a[3];
    u64 wallet = amount(inventory, 0x7c407083, 0x96f2de61);
    u64 stash = amount(inventory, 0x7c407083, 0xa1768710);
    u64 other = amount(inventory, 0x7c407083, 0x545aa73a);
    other += amount(inventory, 0x7c407083, 0x3cc9bcdc);
    ((Emit)a[4])(total, wallet, stash, other);
    r[1] = total; r[2] = wallet; r[3] = stash; r[4] = other;
    r[0] = 1;
}
