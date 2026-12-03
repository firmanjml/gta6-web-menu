/* Exercise mod_apply's independent cash-write and manual-redraw actions over a bounded fake RPC memory image.
 * The separate thunk test executes the real stub bytes; this test checks the host integration. */
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/mods.h"
#include "../src/ps5rpc.h"

#define INST 0x200003000ULL
#define GROUP 0x200004000ULL
#define TABLE 0x200002000ULL
#define HEADER 0x200001000ULL
static struct { uint64_t address; unsigned char bytes[4096]; } pages[32];
static int npages, quantity_writes, queued, fail_quantity, fail_queue, no_inventory, expected_quantity;
static int binding_status = 1, binding_mask = 15;
static Pack *pack;
static char logs[8192];
static unsigned char *cell(uint64_t address) {
    uint64_t page = address & ~4095ULL;
    for (int i = 0; i < npages; i++) if (pages[i].address == page) return pages[i].bytes + (address & 4095);
    assert(npages < 32);
    pages[npages].address = page;
    return pages[npages++].bytes + (address & 4095);
}
static void store(uint64_t address, const void *data, unsigned len) {
    for (unsigned i = 0; i < len; i++) *cell(address + i) = ((const unsigned char *)data)[i];
}
static uint64_t read64(uint64_t address) {
    uint64_t value = 0;
    for (int i = 0; i < 8; i++) value |= (uint64_t)*cell(address + i) << (i * 8);
    return value;
}
static void put64(uint64_t address, uint64_t value) { store(address, &value, 8); }
static uint64_t offset(const char *key) { return pack->base + parse_hex_u64(json_str(pack->cash_refresh, key, "0")); }
static void log_line(const char *format, ...) {
    size_t n = strlen(logs);
    va_list ap;
    va_start(ap, format);
    vsnprintf(logs + n, sizeof logs - n, format, ap);
    va_end(ap);
}
int __wrap_rpc_connected(void) { return 1; }
int __wrap_rpc_read(uint32_t pid, uint64_t address, void *out, uint32_t len) {
    (void)pid;
    for (unsigned i = 0; i < len; i++) ((unsigned char *)out)[i] = *cell(address + i);
    return 0;
}
int __wrap_rpc_write_raw(uint32_t pid, uint64_t address, const void *data, uint32_t len) {
    (void)pid;
    if (address == pack->nh_mb && len == 4 && *(const uint32_t *)data == 5) {
        assert(quantity_writes == expected_quantity); /* redraw runs only on the explicit action */
        int bindings = read64(pack->nh_mb + 8) == pack->base + 0x8f69400;
        assert(bindings || read64(pack->nh_mb + 8) == offset("cave"));
        const char *keys[] = {"player", "component", "total", "amount", "emit"};
        for (int i = 0; i < 5; i++) assert(read64(pack->nh_mb + 0x40 + i * 8) == offset(keys[i]));
        assert(*cell(pack->nh_mb + 0x20) == (bindings ? 7 : 5) && *cell(pack->nh_mb + 0x24) == (bindings ? 8 : 5));
        if (bindings) {
            assert(read64(pack->nh_mb + 0x68) == pack->base);
            assert(read64(pack->nh_mb + 0x70) == offset("cave"));
        }
        assert(*cell(pack->nh_shook) == 0xe9);
        queued++;
        if (fail_queue) return -1;
        uint64_t result[8] = {!no_inventory, 77777, 12345, 8765, 18, binding_status, binding_mask, 1};
        store(pack->nh_mb + 0xc0, result, sizeof result);
        uint32_t done = 2;
        store(pack->nh_mb, &done, 4);
        return 0;
    }
    store(address, data, len);
    return 0;
}
int __wrap_rpc_write_verified(uint32_t pid, uint64_t address, const void *data, uint32_t len) {
    if (address == INST + 0x18) { if (fail_quantity) return -2; quantity_writes++; }
    return __wrap_rpc_write_raw(pid, address, data, len);
}
int __wrap_rpc_bp_catch(uint32_t pid, uint64_t address, int match_reg, uint64_t match_value, int out_reg,
                        int timeout, int maxhits, uint64_t *out, char *err, int errlen) {
    (void)pid;
    (void)address;
    (void)timeout;
    (void)maxhits;
    (void)err;
    (void)errlen;
    assert(match_reg == 1 && match_value == TABLE + 8 && out_reg == 5);
    *out = INST;
    return 0;
}
static Mod *setup(void) {
    mods_free();
    memset(pages, 0, sizeof pages);
    npages = 0;
    quantity_writes = queued = fail_quantity = fail_queue = no_inventory = 0;
    expected_quantity = 1;
    logs[0] = 0;
    binding_status = 1;
    binding_mask = 15;
    FILE *file = fopen("defs/gta6_ppsa38500_0100.json", "rb");
    assert(file);
    fseek(file, 0, SEEK_END);
    long len = ftell(file);
    rewind(file);
    char *text = calloc(len + 1, 1);
    assert(fread(text, 1, len, file) == (size_t)len);
    fclose(file);
    mods_load_text(text, "cash test");
    free(text);
    pack = &g_packs[0];
    for (int i = 0; i < pack->nverify; i++) store(pack->base + pack->verify[i].off, pack->verify[i].on,
            pack->verify[i].len);
    pack_verify_all(1);
    assert(pack->verified == 1);
    Mod *m = NULL;
    for (int i = 0; i < g_nmods; i++) if (!strcmp(g_mods[i].id, "gta6_cash")) m = &g_mods[i];
    assert(m);
    put64(m->inv.table, HEADER);
    put64(HEADER + 0xb0, TABLE);
    uint16_t count = 1;
    store(HEADER + 0xb8, &count, 2);
    store(TABLE, &m->inv.item, 4);
    put64(INST, pack->base + 0x9000000);
    put64(INST + 0x38, GROUP);
    store(GROUP + 8, &m->inv.cat, 4);
    unsigned char original[] = {0x55,0x48,0x89,0xe5,0x41,0x57};
    store(pack->nh_shook, original, sizeof original);
    unsigned char marker[0x30];
    memset(marker, 0x6b, sizeof marker);
    store(pack->nh_mb + 0x90, marker, sizeof marker);
    return m;
}
static int redraw(void) {
    for (int i = 0; i < g_nmods; i++)
        if (!strcmp(g_mods[i].id, "gta6_cash_redraw")) return mod_apply(&g_mods[i], 1, 0, 0);
    assert(!"manual redraw card missing");
    return -1;
}
int main(void) {
    mods_log = log_line;
    Mod *m = setup();
    assert(mod_apply(m, 1, 0, 12345) == 0);
    assert(queued == 0 && read64(INST + 0x18) == 12345);
    assert(*cell(offset("cave")) == 0 && *cell(pack->nh_shook) == 0x55);
    assert(redraw() == 0 && queued == 1 && quantity_writes == 1);
    assert(strstr(logs, "HUD redraw unconfirmed"));
    assert(strstr(logs, "cash bindings: dispatched; listeners 1; accepted combined=1 wallet=1 stash=1 other=1"));
    assert(strstr(logs, "cash event sample before: bridge 0, manager absent"));
    assert(strstr(logs, "cash event sample after: bridge 0, manager absent"));
    assert(redraw() == 0 && queued == 2 && read64(INST + 0x18) == 12345);
    for (int i = 0; i < 0x30; i++) assert(*cell(pack->nh_mb + 0x90 + i) == 0x6b);
    m = setup();
    fail_quantity = 1;
    assert(mod_apply(m, 1, 0, 12345) != 0 && queued == 0);
    m = setup();
    fail_queue = 1;
    assert(mod_apply(m, 1, 0, 12345) == 0 && queued == 0);
    assert(redraw() != 0 && queued == 1 && read64(INST + 0x18) == 12345);
    assert(strstr(logs, "cash redraw call did not complete"));
    m = setup();
    no_inventory = 1;
    assert(mod_apply(m, 1, 0, 12345) == 0);
    assert(redraw() != 0 && strstr(logs, "no player inventory"));
    m = setup();
    *cell(offset("cave")) = 0xcc;
    assert(mod_apply(m, 1, 0, 12345) == 0 && queued == 0);
    assert(redraw() != 0 && queued == 0 && *cell(offset("cave")) == 0xcc);
    m = setup();
    pack->verified = 0;
    assert(mod_apply(m, 1, 0, 12345) == 0 && queued == 0);
    assert(redraw() != 0 && queued == 0);
    m = setup();
    pack->verified = -1;
    assert(mod_apply(m, 1, 0, 12345) != 0 && quantity_writes == 0 && queued == 0);
    assert(redraw() != 0 && queued == 0);
    m = setup();
    m->inv.item = 0x12345678;
    store(TABLE, &m->inv.item, 4);
    assert(mod_apply(m, 1, 0, 12345) == 0 && queued == 0);
    m = setup();
    m->inv.item = 0xa1768710;
    store(TABLE, &m->inv.item, 4);
    assert(mod_apply(m, 1, 0, 8765) == 0 && queued == 0);
    assert(redraw() == 0 && queued == 1);
    setup();
    expected_quantity = 0;
    assert(redraw() == 0 && quantity_writes == 0);
    for (int i = 0; i < g_nmods; i++) if (!strcmp(g_mods[i].id, "gta6_cash_redraw"))
        assert(mod_apply(&g_mods[i], 1, 1, 0) == 0 && read64(pack->nh_mb + 8) == offset("cave"));
    setup();
    expected_quantity = 0;
    binding_status = 2;
    binding_mask = 0;
    assert(redraw() != 0 && strstr(logs, "bridge disabled") && quantity_writes == 0);
    setup();
    expected_quantity = 0;
    binding_mask = 13;
    assert(redraw() != 0 && strstr(logs, "wallet=0") && quantity_writes == 0);
    setup();
    expected_quantity = 0;
    *cell(pack->base + 0x8f69400) = 0xcc;
    assert(redraw() != 0 && queued == 0 && *cell(pack->base + 0x8f69400) == 0xcc);
    mods_free();
    puts("manual cash redraw: explicit action only, no quantity writes, script mailbox, failure/build guards: PASS");
    return 0;
}
