// The REST adapter of the service layer (T104.1 D3, Q2, Q8): HTTP/1.1 requests in, the registry's operations and state values out. Pure - the bytes
// come and go through the caller, so tests/coreapp/ drives it without a socket, and restsrv.cc (board only) is the socket loop around it.
//
//   GET  /v1/info                       what this is: the core, the counts, and the Ultimate's members (product, versions, `trx64`; T268 B2)
//   GET  /v1/ops[?from=N]               the registered operations with their argument types, in pages
//   GET  /v1/ops/<name>                 one operation
//   POST /v1/ops/<name>                 calls it; arguments as a JSON object, a form body or the query: {"code":0,"msg":"..","more":false}
//   GET  /v1/state[?from=N]             the state values, in pages
//   GET  /v1/state/<name>               one state value with its revision
//   GET  /v1/events                     the events a WS client can subscribe to
//   and the Ultimate's routes of the block ultimate_rest (restx.h, T354 D16; an application whose record has no_ultimate_rest has none of them and answers 404): GET /v1/version,
//   GET /v1/drives (from the drive library's table, T268 B5; RestHooks::drive_table), GET and POST /v1/machine:input (what REST holds down, a batch of key, joystick and mouse events, T268 B3),
//   PUT /v1/apps:run_file and /v1/apps/<name>:run, and the alias table: the paths our board tests, deploy scripts and JTAG tools use today (Q2), each one naming an operation.
//
// The adapter has no operation names of its own except in that alias table. A native route takes the name from the path, so an operation a library
// registers tomorrow is reachable without a line changed here (S2).
#ifndef COREAPP_REST_H
#define COREAPP_REST_H

#include "ctx.h"
#include "svcjson.h"
#include "httpreq.h"
#include <stdint.h>

// The whole response (status line, headers, body) for a ready request in out[0..cap); returns its length, or -1 when it does not fit. *ws is set
// when the request was a WebSocket handshake that was accepted: out then holds the 101 and the caller speaks frames from here.
int rest_serve(CoreCtx *c, const HttpReq &q, char *out, int cap, bool *ws);

// T324 D10: rest_serve for the applications of this core (the group api->svc, svclocal.h). One per image.
class LocalSvc *rest_local_svc(CoreCtx *c);

// T228 R21, the network settings as TRX64-Ultimate's REST reads them. password (api/routes.h:325-335): when it returns a non-empty string, a request without the
// header `X-Password: <it>` is answered 403 {"errors":["Forbidden."]} before any route (the token gate included; T268 B2: the status and body of trx64g's); /v1/ui/ws
// is checked by its token alone, a browser cannot set the header on a socket. enabled (httpd.cc:24, 32): false = every request is refused 503 (FW closes the port;
// here the shared transport stays open, see restsrv.cc). unique_id (api/routes.cc:218-223): a non-empty string is added to /v1/info. ident (T268 B2): the members
// of the Ultimate's /v1/info (product, versions, host name, MACs, `trx64`) without the braces, written into buf; their length, -1 when they do not fit; netsvc.cc
// builds them with the UDP ident reply's builder. drive_table (T268 B5): the drive library's export "cbm1541" major 1 (cbm1541_api.h) and its size, null when the
// app has none (netsvc.cc: libtab_export). rpc_port (T268 B7): apps:run_file and apps/<id>:run answer 423 while it is not 0 (the runtime service is the core's,
// it runs already), 404 otherwise. No hooks (the benches): nothing is asked, nothing is added.
struct RestHooks {
    const char *(*password)(void);
    bool (*enabled)(void);
    const char *(*unique_id)(void);
    int (*ident)(char *buf, int cap);
    const void *(*drive_table)(uint32_t *size);
    uint16_t (*rpc_port)(void);                   // T268 B7: the runtime service's announced TCP port, 0 none (appsvc_rpc_port)
};
void rest_set_hooks(const RestHooks &h);
// The members of a rendered JSON object without its own braces, for ident to hand over (api/json.h JSON_Object::render: "{ \n", the members, "}"):
// one '{' and one '}' and the blanks around them go, nothing else (a member that is an object keeps its own braces). Its length, -1 when obj is
// no object or the members do not fit cap (with the 0).
int rest_object_members(const char *obj, char *buf, int cap);

// The start gate (T192.3 section 5, board 2026-11-09): the application opens its port before its start sequence, which can wait for as long as it
// takes (a missing ROM, the medium), so a client reaches it then and learns why. While the gate is on, every request is answered 503
// {"code":-1,"msg":<what the start is doing>,"starting":true}, the service untouched. rest_starting turns it on and names the step (copied; ignored
// once rest_started ran); rest_started turns it off for good, after the UI service and its token gate are up. The benches never turn it on.
void rest_starting(const char *what);
void rest_started(void);
bool rest_start_gate(void);                       // true while the gate answers 503: the transport serves one client from static buffers

// T162: GET /v1/report. The application sets this to diag_report_rest (the text into body, its length, -1 when busy or too small; the file name for the
// download in stamp); null (the benches, a build without it): the route answers 501.
extern int (*rest_report)(CoreCtx *c, char *body, int cap, char *stamp, int stamplen);

// T192.1 MVP: the UI service (uicore) of the application, set by uiapp_init; null (the benches, a build without it): no token, no /v1/ui/ routes. With it, every request passes uic_gate first, and the destructive operations ask (D19a).
struct UicService;
extern UicService *rest_uic;
extern bool (*rest_ui_op_destructive)(const char *op);
extern bool (*rest_ui_op_ask)(const char *op, const char *query, const char *body, int body_len, char *reply, int cap, int *status);
// A POST /v1/ops/<name> as REST would run it, from the stored query and body (the menu task runs a destructive call after its question was answered).
// Every operation a network path calls (REST, the JSON-RPC sockets) goes through this and not through svc_call: a destructive one does not run, it fails with the way to ask
// (D19a, one gate for every route). Without the service nothing is destructive and it is svc_call.
int svc_call_net(CoreCtx *c, const char *name, const JsonObj *args, OpResult *r);
// T268 B8: `t` is the UI service's token (uic_token_ok of rest_uic); false without the service. SvcNet::token_ok (appsvc.cc) is this.
bool rest_token_ok(const char *t);
int rest_op_exec(CoreCtx *c, const char *name, const char *query, const char *body, int body_len, OpResult *r);
bool rest_body_yes(const char *op, const char *body);      // T389 §6: the body brought "yes":true, and it counts for this operation

// The answer for a request that never became ready (HS_BAD): a status and a short JSON body.
int rest_serve_bad(const HttpReq &q, char *out, int cap);

// T268 B1 (TRX64-Ultimate U24): where a body goes (HttpReq::plan, asked by the transport once the head is read). A request the gates refuse (start, service off,
// password, token) is answered without its body (skip_body); an upload route (RestAlias::body REST_BODY_FILE) streams into a temp file through RestTemp, refused 413
// when Content-Length is above the free space; every other route takes the inline body (HTTP_BODY_MAX), chunked or not. 0, or the status that refuses.
int rest_body_plan(CoreCtx *c, HttpReq *q);

// The temp files of the uploads. On the board (restsrv.cc) the file manager's managed temp files on the volume "Temp" (create_temp_file, as trx64g's
// attachment_writer.h); a bench gives its own. create: a new file named after `name` ("upload.prg"), its path into path[0..len), a handle or null; write: all n
// bytes or false; close: false when the file is not complete; free_bytes: false when the volume is not there.
struct RestTemp {
    void *(*create)(const char *name, char *path, int len);
    bool (*write)(void *h, const void *d, int n);
    bool (*close)(void *h);
    void (*remove)(const char *path);
    bool (*free_bytes)(uint64_t *out);
};
void rest_set_temp(const RestTemp &t);

// True when a request passes the gates that stand before the token: the start is over, the services are on, the name in Host is the board's, no other site sent it, the password is right where one
// is asked for (T377: the page at "/").
bool rest_open(const HttpReq &q);
// The same gates, the token's among them, as the status a request is refused with; 0: it passes. The file routes of a core (webcore.cc) stream and ask here.
int rest_gate_http(const HttpReq &q);

#endif
