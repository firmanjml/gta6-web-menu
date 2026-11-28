/* ps5rpc.h — عميل بروتوكول ps5debug (المنفذ 744) — مأخوذ من ps5ctl.c */
#ifndef PS5RPC_H
#define PS5RPC_H
#include <stdint.h>

int  rpc_connect(const char *ip, int port, int timeout_ms, char *err, int errlen);
void rpc_close(void);
int  rpc_connected(void);
int  rpc_version(char *out, int outlen);
/* ps5debug-NG only; on failure the connection is closed (reconnect and skip them) */
int  rpc_branding(char *out, int outlen);
int  rpc_fw_version(int *fw);
/* يرجّع pid أول عملية بالاسم المطلوب، أو 0 */
uint32_t rpc_find_pid(const char *name);
/* قراءة/كتابة — ترجع 0 عند النجاح. الكتابة مقسّمة (≤ 0x100) وتتحقّق بالقراءة الراجعة */
int  rpc_read(uint32_t pid, uint64_t addr, void *out, uint32_t len);
int  rpc_write_raw(uint32_t pid, uint64_t addr, const void *data, uint32_t len);
int  rpc_write_verified(uint32_t pid, uint64_t addr, const void *data, uint32_t len);

/* خريطة ذاكرة العملية (CMD_PROC_MAPS). *out يتحرّر بـ free */
#pragma pack(push, 1)
typedef struct { char name[32]; uint64_t start, end, offset; uint16_t prot; } rpc_map;
#pragma pack(pop)
/* نقطة توقف تنفيذ مؤقتة: تنتظر إصابة فيها reg[match_reg]==match_val وترجّع reg[out_reg].
 * ترتيب المسجّلات: 0=r15 1=r14 2=r13 3=r12 4=r11 5=r10 6=r9 7=r8 8=rdi 9=rsi 10=rbp 11=rbx 12=rdx 13=rcx 14=rax */
int  rpc_bp_catch(uint32_t pid, uint64_t addr, int match_reg, uint64_t match_val, int out_reg,
                 int timeout_ms, int maxhits, uint64_t *out, char *err, int errlen);
int  rpc_maps(uint32_t pid, rpc_map **out, uint32_t *n);

#endif
