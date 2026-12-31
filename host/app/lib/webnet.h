// The host application's answers on the shared network transport (T192.1 P6, Q5): the page (T360, webpkg.h), GET /v1/status, GET /v1/report, the POST forms and the
// WebSocket endpoint /v1/ws, as functions of a parsed request. Pure - no socket, no RTOS; nettransport.h (coreapp/src) is the socket loop around it and
// the glue that starts it is at the end of webui.cc.
#ifndef HOST_WEBNET_H
#define HOST_WEBNET_H

#include <stdint.h>
#include "httpreq.h"

// The whole response (status line, headers, body) for a ready request into out[0..cap); -1 when it does not fit. *ws is set when the 101 of an
// accepted WebSocket upgrade is in it.
int webnet_serve(const HttpReq &q, char *out, int cap, bool *ws);
// Its one lock: calls of different tasks wait for each other (web_env_init).
void webnet_set_lock(void (*take)(), void (*give)());
// T324 D10: webnet_serve for the host's applications (the group api->svc, svclocal.h). One per image.
class LocalSvc *webnet_local_svc();
// The answer for a request that never became ready.
int webnet_serve_bad(const HttpReq &q, char *out, int cap);

// The seam for the token (T192.1 P1): asked for every /v1/ui/ request, the UI socket's upgrade included. The routes the host had before the service (the page,
// /v1/status, /v1/report, the POST forms, /v1/ws) are open as they were; a build without the service (a bench) has no token and accepts everything.
bool webnet_authorized(const HttpReq &q);
int webnet_guard(const HttpReq &q);          // 0 or the refusing status (401, 403, 429, 503); the transport's body plan and stream ask it before any body is read

// The UI service of the host (hostdomain.h); null: no /v1/ui/ routes. Set once, before the first request.
struct UicService;
void webnet_set_service(UicService *svc);
UicService *webnet_service();

// One /v1/ui/ws connection: a client session of the service. The transport closes it when `done` says so (after a `resync`).
struct UicClient;
UicClient *webnet_ui_open();
void webnet_ui_close(UicClient *c);
int webnet_ui_handle(UicClient *c, const char *msg, int n, char *out, int cap);
int webnet_ui_next(UicClient *c, char *out, int cap);
bool webnet_ui_done(UicClient *c);


// T360 D14: ONE web page at a time. Every /v1/ui/ws session claims the page when it opens (the newest wins: a sleeping phone or a forgotten tab never locks anybody out); a session
// that is not the newest any more is told once ({"t":"taken"}) and then closed (1001) by the transport; it takes nothing back by itself, the page offers "Use it here".
// Scripts and other clients of the HTTP routes are not sessions of this socket and keep the slots they have.
struct WebnetPage {
    uint32_t epoch, drop;
    bool terminal, told;
};
void webnet_page_claim(WebnetPage *p, bool terminal = false);   // this session is now the page, or the terminal beside it (/v1/ui/ws?client=terminal, T386 D12)
int webnet_page_next(WebnetPage *p, char *out, int cap);  // the one message of a session that was taken over; 0 otherwise (and after it)
bool webnet_page_gone(const WebnetPage *p);               // taken over and told, or dropped: the transport closes the connection
void webnet_drop_pages();                                 // a new access key was made: every open session of the socket ends (the key is looked at only when one opens)
void webnet_set_conn_id(uint32_t (*id)());               // who serves this connection (the task); the generation of the drops seen before the token check is kept per connection until its socket claims the page
void webnet_set_crit(void (*enter)(), void (*leave)());   // the claim is one counter touched by several client tasks: the image's critical section; a bench has none

// One WebSocket connection. `hello` is queued for the client as the first notification; a method call `hello` answers the same facts.
struct WebnetWs {
    bool hello_sent;
    char app[24], build[32], host_ver[24];       // taken when the connection opens
};
void webnet_ws_open(WebnetWs *w);
int webnet_ws_handle(WebnetWs *w, const char *msg, int n, char *out, int cap);
int webnet_ws_next(WebnetWs *w, char *out, int cap);

#endif
