/* main.c: GTA VI Web Menu.
 *
 * A web mod menu for GTA VI story mode on a jailbroken PS5 (PPSA38500 01.002.001). It runs ON the console
 * as a payload: load ps5debug (ps5debug-NG) first, then this payload, then open http://<PS5 IP>:8744 on a
 * phone. The page shows the GTA VI Live Mods cards plus a vehicle spawner; this program applies them
 * through ps5debug on 127.0.0.1:744.
 *
 * The same sources also build for Linux (make linux): there it takes the PS5's IP and acts as a relay on
 * a PC, and it is what the tests run against.
 *
 * Built on GTA VI Live Mods by 0x6162 and XeMo's Basic Menu. See README.md for credits and license.
 */
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "app.h"
#include "http.h"

#define DEFAULT_PORT 8744

#ifdef __PROSPERO__
typedef struct notify_request { char useless1[45]; char message[3075]; } notify_request_t;
int sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int);
static void notify(const char *msg) {
    notify_request_t req;
    memset(&req, 0, sizeof req);
    snprintf(req.message, sizeof req.message, "%s", msg);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}
#else
static void notify(const char *msg) { (void)msg; }
#endif

/* this machine's LAN address: the source address the system would use for an outside destination
 * (connect() on a UDP socket sends nothing). Returns 0 if there is no route. */
static int lan_ip(char *out, size_t len) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    int ok = 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    inet_pton(AF_INET, "192.0.2.1", &a.sin_addr);
    socklen_t sl = sizeof a;
    if (s >= 0 && connect(s, (struct sockaddr *)&a, sizeof a) == 0 && getsockname(s, (struct sockaddr *)&a, &sl) == 0 &&
        a.sin_addr.s_addr != 0 && inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)len)) ok = 1;
    if (s >= 0) close(s);
    return ok;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stderr, NULL, _IOLBF, 0);

    /* usage (Linux): gta6-web-menu [ps5-ip] [http-port]. On the PS5 there are no arguments. */
    const char *host = "127.0.0.1";
    int port = DEFAULT_PORT;
#ifdef __PROSPERO__
    const char *platform = "ps5";
    (void)argc;
    (void)argv;
#else
    const char *platform = "linux";
    if (argc > 1) host = argv[1];
    if (argc > 2) port = atoi(argv[2]);
    if (getenv("GTA6_REMOTE_PORT")) port = atoi(getenv("GTA6_REMOTE_PORT"));
    struct in_addr chk;
    if (inet_pton(AF_INET, host, &chk) != 1 || port < 1 || port > 65535) {
        fprintf(stderr, "usage: %s [ps5-ip] [http-port]\n", argv[0]);
        return 2;
    }
#endif

    app_init(platform, host);

    char ip[64], msg[200];
    if (lan_ip(ip, sizeof ip)) snprintf(msg, sizeof msg, APP_NAME "\nOpen http://%s:%d on your phone", ip, port);
    else snprintf(msg, sizeof msg, APP_NAME "\nOpen http://<PS5 IP>:%d on your phone", port);
    fprintf(stderr, "%s\n", msg);

#ifdef __PROSPERO__
    notify(msg);
    app_connect(host);   /* ps5debug is expected to be running already; connecting only reads */
#endif

    int rc = http_serve(port, host);
    if (rc != 0) { snprintf(msg, sizeof msg, APP_NAME ": could not open port %d", port); notify(msg); return 1; }
    notify(APP_NAME " stopped");
    return 0;
}
