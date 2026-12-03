/* app.h: session state between the HTTP server and the mod engine. */
#ifndef APP_H
#define APP_H

#define APP_NAME    "GTA VI Web Menu"
#define APP_VERSION "0.3.1"

void  app_init(const char *platform, const char *default_host);

/* Each of these starts one job on a worker thread and returns at once:
 * 0 = started, -1 = another job is running (nothing was queued), -2 = bad request, -3 = not connected. */
int   app_connect(const char *host);
int   app_disconnect(void);
int   app_apply(const char *id, int opt, double value, int off);
int   app_spawn(const char *id, const char *hash_hex, int opts);   /* opts: ped card only, see ps_run in mods.c */

/* malloc'd JSON; the caller frees it. since = last log sequence number the client already has. */
char *app_state_json(unsigned since);
char *app_vehicles_json(void);

/* waits (up to ms) for the running job to finish, so the process never exits in the middle of a device write */
void  app_wait_idle(int ms);
/* waits (up to ms) until the state's "rev" is no longer rev: the long poll of a page watching a running job */
void  app_wait_rev(unsigned rev, int ms);

/* embedded files (src/assets.S): the page and its assets, by URL path; NULL when there is no such file */
typedef struct { const char *path, *type; const unsigned char *data, *end; } Asset;
const Asset *app_asset(const char *path);

#endif
