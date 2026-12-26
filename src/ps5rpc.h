/* ps5rpc.h: ps5debug client (ps4debug-compatible protocol, TCP 744). One connection, not thread safe. */
#ifndef PS5RPC_H
#define PS5RPC_H
#include <stdint.h>

int  rpc_connect(const char *ip, int port, int timeout_ms, char *err, int errlen);
void rpc_close(void);
int  rpc_connected(void);
int  rpc_version(char *out, int outlen);
/* ps5debug-NG only; on failure the connection is closed (reconnect and go on without them) */
int  rpc_branding(char *out, int outlen);
int  rpc_fw_version(int *fw);
/* pid of the first process with that name, or 0 */
uint32_t rpc_find_pid(const char *name);
/* executable base address of pid via CMD_PROC_MAPS (handles ASLR); 0 on success, -1 if unavailable */
int  rpc_find_base(uint32_t pid, uint64_t *base_out);

/* Memory access; 0 on success. Writes go out in chunks of at most 0x100 bytes. */
int  rpc_read(uint32_t pid, uint64_t addr, void *out, uint32_t len);
int  rpc_write_raw(uint32_t pid, uint64_t addr, const void *data, uint32_t len);
/* write, read back, compare: -1 = the write failed, -2 = the bytes read back differ */
int  rpc_write_verified(uint32_t pid, uint64_t addr, const void *data, uint32_t len);

/* A temporary execution breakpoint at addr: waits for a hit where reg[match_reg] == match_val and returns
 * reg[out_reg] in *out. Register numbers: 0=r15 1=r14 2=r13 3=r12 4=r11 5=r10 6=r9 7=r8 8=rdi 9=rsi 10=rbp
 * 11=rbx 12=rdx 13=rcx 14=rax. The game is resumed after every hit; on failure err says why. */
int  rpc_bp_catch(uint32_t pid, uint64_t addr, int match_reg, uint64_t match_val, int out_reg,
                  int timeout_ms, int maxhits, uint64_t *out, char *err, int errlen);

#endif
