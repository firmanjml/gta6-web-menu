/* ps5rpc.c: ps5debug client (ps4debug-compatible protocol, TCP 744).
 * Header = 12 bytes: magic(0xFFAABBCC) + cmd + datalen.
 *
 * Ported from GTA VI Live Mods v1.1 (src/ps5rpc.c, by 0x6162) from Winsock to BSD sockets so it runs
 * inside a PS5 payload and on Linux. Opcodes and framing were checked against ps5debug-NG's PROTOCOL.md
 * (v1.3.2). Added: rpc_branding / rpc_fw_version (ps5debug-NG only).
 * Not thread safe: one job at a time uses the connection (see app.c).
 */
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "plat.h"
#include "ps5rpc.h"

#define CMD_MAGIC      0xFFAABBCC
#define CMD_VERSION    0xBD000001
#define CMD_FW_VERSION 0xBD000500   /* ps5debug-NG */
#define CMD_BRANDING   0xBD000501   /* ps5debug-NG */
#define CMD_PROC_LIST  0xBDAA0001
#define CMD_PROC_READ  0xBDAA0002
#define CMD_PROC_WRITE 0xBDAA0003
#define CMD_PROC_MAPS  0xBDAA0004
#define CMD_SUCCESS    0x80000000

#define WRITE_CHUNK 0x100
#define READ_CHUNK  0x4000

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#pragma pack(push, 1)
typedef struct { uint32_t magic, cmd, datalen; } cmd_packet;
typedef struct { char name[32]; uint32_t pid; } proc_entry;
typedef struct { char name[32]; uint64_t start, end, offset; uint16_t prot; } proc_map_entry;
typedef struct { uint32_t pid; uint64_t addr; uint32_t len; } rw_req;
#pragma pack(pop)

static int g_sock = -1;
void rpc_close(void);

static int recv_sock(int s, void *buf, int n) {
    char *p = buf;
    int got = 0, r;
    while (got < n) { r = (int)recv(s, p + got, n - got, 0); if (r <= 0) return -1; got += r; }
    return got;
}
/* an I/O failure on the command socket leaves the stream out of step: drop the connection */
static int recv_all(void *buf, int n) {
    int r = g_sock < 0 ? -1 : recv_sock(g_sock, buf, n);
    if (r < 0) rpc_close();
    return r;
}

static int send_all(const void *buf, int n) {
    const char *p = buf;
    int sent = 0, r;
    if (g_sock < 0) return -1;
    while (sent < n) {
        r = (int)send(g_sock, p + sent, n - sent, MSG_NOSIGNAL);
        if (r <= 0) {
            rpc_close();
            return -1;
        }
        sent += r;
    }
    return 0;
}

static int send_cmd(uint32_t cmd, const void *data, uint32_t datalen) {
    char buf[12 + 256];
    cmd_packet pkt = { CMD_MAGIC, cmd, datalen };
    if (datalen > 256) {
        if (send_all(&pkt, sizeof pkt) != 0) return -1;
        return send_all(data, (int)datalen);
    }
    memcpy(buf, &pkt, 12);
    if (datalen) memcpy(buf + 12, data, datalen);
    return send_all(buf, 12 + (int)datalen);
}

static uint32_t read_status(void) {
    uint32_t st = 0;
    if (recv_all(&st, 4) != 4) return 0;
    return st;
}

static void set_timeouts(int s, int ms) {
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

int rpc_connected(void) { return g_sock >= 0; }

void rpc_close(void) {
    if (g_sock >= 0) { close(g_sock); g_sock = -1; }
}

int rpc_connect(const char *ip, int port, int timeout_ms, char *err, int errlen) {
    rpc_close();
    g_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_sock < 0) { snprintf(err, errlen, "socket() failed"); return -1; }
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) { snprintf(err, errlen, "bad IP: %s", ip); rpc_close(); return -1; }

    /* non-blocking connect with a timeout, so a wrong address does not hang the worker */
    int fl = fcntl(g_sock, F_GETFL, 0);
    fcntl(g_sock, F_SETFL, fl | O_NONBLOCK);
    connect(g_sock, (struct sockaddr *)&a, sizeof a);
    fd_set wf;
    FD_ZERO(&wf);
    FD_SET(g_sock, &wf);
    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    int r = select(g_sock + 1, NULL, &wf, NULL, &tv);
    int soerr = 0;
    socklen_t sl = sizeof soerr;
    if (r > 0) getsockopt(g_sock, SOL_SOCKET, SO_ERROR, &soerr, &sl);
    if (r <= 0 || soerr) {
        snprintf(err, errlen, "%s (is ps5debug loaded?)", r == 0 ? "timeout" : "connection refused");
        rpc_close();
        return -1;
    }
    fcntl(g_sock, F_SETFL, fl);

    set_timeouts(g_sock, 15000);
    int nd = 1;
    setsockopt(g_sock, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof nd);
#ifdef SO_NOSIGPIPE
    setsockopt(g_sock, SOL_SOCKET, SO_NOSIGPIPE, &nd, sizeof nd);
#endif
    return 0;
}

int rpc_version(char *out, int outlen) {
    out[0] = 0;
    if (send_cmd(CMD_VERSION, NULL, 0) != 0) return -1;
    uint32_t len = 0;
    if (recv_all(&len, 4) != 4 || len == 0 || len >= 256) return -1;
    char v[256] = {0};
    if (recv_all(v, (int)len) != (int)len) return -1;
    snprintf(out, outlen, "%s", v);
    return 0;
}

/* ps5debug-NG only. Other servers may not answer these opcodes, so the reply is awaited for 1.5 s only,
 * and on any failure the connection is CLOSED (a late reply would put the stream out of step): the caller
 * reconnects and carries on without the extra information. */
int rpc_branding(char *out, int outlen) {
    out[0] = 0;
    set_timeouts(g_sock, 1500);
    uint32_t len = 0;
    char v[1024] = {0};
    int ok = send_cmd(CMD_BRANDING, NULL, 0) == 0 && recv_all(&len, 4) == 4 && len > 0 && len < sizeof v &&
             recv_all(v, (int)len) == (int)len;
    if (!ok) { rpc_close(); return -1; }
    set_timeouts(g_sock, 15000);
    snprintf(out, outlen, "%s", v);   /* brand string ends at the first NUL; a capability level follows it */
    return 0;
}

int rpc_fw_version(int *fw) {
    *fw = 0;
    set_timeouts(g_sock, 1500);
    uint16_t v = 0;
    int ok = send_cmd(CMD_FW_VERSION, NULL, 0) == 0 && recv_all(&v, 2) == 2;
    if (!ok) { rpc_close(); return -1; }
    set_timeouts(g_sock, 15000);
    *fw = v;   /* decimal: 1001 = 10.01 */
    return 0;
}

uint32_t rpc_find_pid(const char *name) {
    if (send_cmd(CMD_PROC_LIST, NULL, 0) != 0) return 0;
    if (read_status() != CMD_SUCCESS) return 0;
    uint32_t count = 0;
    if (recv_all(&count, 4) != 4 || count == 0 || count > 10000) return 0;
    uint32_t pid = 0;
    for (uint32_t i = 0; i < count; i++) {
        proc_entry e;
        if (recv_all(&e, sizeof e) != sizeof e) return 0;
        e.name[31] = 0;
        if (!pid && strcmp(e.name, name) == 0) pid = e.pid;
    }
    return pid;
}

int rpc_find_base(uint32_t pid, uint64_t *base_out) {
    *base_out = 0;
    if (send_cmd(CMD_PROC_MAPS, &pid, 4) != 0) return -1;
    if (read_status() != CMD_SUCCESS) return -1;
    uint32_t count = 0;
    if (recv_all(&count, 4) != 4 || count == 0 || count > 65536) return -1;
    uint64_t found = 0;
    for (uint32_t i = 0; i < count; i++) {
        proc_map_entry e;
        if (recv_all(&e, sizeof e) != sizeof e) return -1;
        e.name[31] = 0;
        if (!found && strcmp(e.name, "executable") == 0 && e.start != 0) found = e.start;
    }
    if (!found) return -1;
    *base_out = found;
    return 0;
}

int rpc_read(uint32_t pid, uint64_t addr, void *out, uint32_t len) {
    unsigned char *o = out;
    while (len) {
        uint32_t n = len > READ_CHUNK ? READ_CHUNK : len;
        rw_req r = { pid, addr, n };
        if (send_cmd(CMD_PROC_READ, &r, sizeof r) != 0) return -1;
        if (read_status() != CMD_SUCCESS) return -1;
        if (recv_all(o, (int)n) != (int)n) return -1;
        o += n;
        addr += n;
        len -= n;
    }
    return 0;
}

int rpc_write_raw(uint32_t pid, uint64_t addr, const void *data, uint32_t len) {
    const unsigned char *d = data;
    while (len) {
        uint32_t n = len > WRITE_CHUNK ? WRITE_CHUNK : len;
        rw_req r = { pid, addr, n };
        if (send_cmd(CMD_PROC_WRITE, &r, sizeof r) != 0) return -1;
        if (read_status() != CMD_SUCCESS) return -1;
        if (send_all(d, (int)n) != 0) return -1;
        if (read_status() != CMD_SUCCESS) return -1;
        d += n;
        addr += n;
        len -= n;
    }
    return 0;
}

/* write + read back + compare: any difference is a failure */
int rpc_write_verified(uint32_t pid, uint64_t addr, const void *data, uint32_t len) {
    if (rpc_write_raw(pid, addr, data, len) != 0) return -1;
    unsigned char *chk = malloc(len);
    if (!chk) return -1;
    int ok = rpc_read(pid, addr, chk, len) == 0 && memcmp(chk, data, len) == 0;
    free(chk);
    return ok ? 0 : -2;
}

/* ===== temporary execution breakpoint (to read an address out of a register) =====
 * After ATTACH the server connects BACK to the client's IP on TCP 755. When this code runs on the PS5
 * itself (connected to 127.0.0.1) that is a loopback connection to our own listener.
 * Every hit = a 0x4A0 packet, registers at +48 in this order:
 * r15 r14 r13 r12 r11 r10 r9 r8 rdi rsi rbp rbx rdx rcx rax, and RIP at +48+136.
 * We resume right after every hit, and at the end switch the breakpoint off and DETACH. */
#define CMD_DEBUG_ATTACH  0xBDBB0001
#define CMD_DEBUG_DETACH  0xBDBB0002
#define CMD_DEBUG_WATCHPT 0xBDBB0004
#define CMD_DEBUG_STOPGO  0xBDBB0010
#define DBG_INT_SIZE 0x4A0
#pragma pack(push, 1)
typedef struct { uint32_t index, enabled, length, breaktype; uint64_t address; } watch_req;
#pragma pack(pop)

int rpc_bp_catch(uint32_t pid, uint64_t addr, int match_reg, uint64_t match_val, int out_reg,
                 int timeout_ms, int maxhits, uint64_t *out, char *err, int errlen) {
    *out = 0; err[0] = 0;
    int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in la;
    memset(&la, 0, sizeof la);
    la.sin_family = AF_INET;
    la.sin_port = htons(755);
    la.sin_addr.s_addr = INADDR_ANY;
    if (ls < 0 || bind(ls, (struct sockaddr *)&la, sizeof la) || listen(ls, 1)) {
        snprintf(err, errlen, "cannot listen on port 755");
        if (ls >= 0) close(ls);
        return -1;
    }
    if (send_cmd(CMD_DEBUG_ATTACH, &pid, 4) != 0 || read_status() != CMD_SUCCESS) {
        snprintf(err, errlen, "debugger attach refused");
        close(ls);
        return -1;
    }
    fd_set fs;
    FD_ZERO(&fs);
    FD_SET(ls, &fs);
    struct timeval tv = { 10, 0 };
    int ds = -1;
    if (select(ls + 1, &fs, NULL, NULL, &tv) == 1) ds = accept(ls, NULL, NULL);
    close(ls);
    int rc = -1;
    watch_req w = { 0, 1, 0, 0, addr };          /* execute, one byte */
    if (ds < 0) { snprintf(err, errlen, "no debugger connection on 755 (firewall?)"); goto detach; }
    if (send_cmd(CMD_DEBUG_WATCHPT, &w, sizeof w) != 0 || read_status() != CMD_SUCCESS) {
        snprintf(err, errlen, "breakpoint refused");
        goto off;
    }
    unsigned char *pk = malloc(DBG_INT_SIZE);
    DWORD t_start = GetTickCount();
    snprintf(err, errlen, "no hit within %d s", timeout_ms / 1000);
    for (int h = 0; pk && h < maxhits; h++) {
        DWORD gone = GetTickCount() - t_start;
        DWORD left = (DWORD)timeout_ms > gone ? (DWORD)timeout_ms - gone : 0;
        struct timeval rt = { (long)(left / 1000), (long)(left % 1000) * 1000 };
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ds, &rf);
        if (!left || select(ds + 1, &rf, NULL, NULL, &rt) != 1) break;           /* a real timeout */
        if (recv_sock(ds, pk, DBG_INT_SIZE) != DBG_INT_SIZE) break;
        uint64_t mv, ov;
        memcpy(&mv, pk + 48 + match_reg * 8, 8);
        memcpy(&ov, pk + 48 + out_reg * 8, 8);
        uint32_t go = 0;
        int resumed = send_cmd(CMD_DEBUG_STOPGO, &go, 4) == 0 && read_status() == CMD_SUCCESS;
        if (mv == match_val) { *out = ov; rc = 0; err[0] = 0; }
        if (!resumed) { snprintf(err, errlen, "resume failed"); rc = -1; break; }
        if (rc == 0) break;
    }
    free(pk);
off:
    w.enabled = 0;
    if (send_cmd(CMD_DEBUG_WATCHPT, &w, sizeof w) == 0) read_status();
detach:
    if (send_cmd(CMD_DEBUG_DETACH, NULL, 0) == 0) read_status();
    if (ds >= 0) close(ds);
    return rc;
}
