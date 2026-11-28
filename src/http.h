#ifndef HTTP_H
#define HTTP_H
/* Serves the page and API on port until POST /api/shutdown. default_host = ps5debug address used when
 * /api/connect is called without one. Returns 0 on a clean stop, -1 if the port could not be opened. */
int http_serve(int port, const char *default_host);
#endif
