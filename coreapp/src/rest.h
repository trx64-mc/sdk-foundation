// The REST adapter of the service layer (T104.1 D3, Q2, Q8): HTTP/1.1 requests in, the registry's operations and state values out. Pure - the bytes
// come and go through the caller, so tests/coreapp/ drives it without a socket, and restsrv.cc (board only) is the socket loop around it.
//
//   GET  /v1/info                       what this is: the core, the counts, and the Ultimate's members (product, versions, `trx64`; T268 B2)
//   GET  /v1/version                    the version of the Ultimate's REST interface it answers as, {"version":"0.1"} (T268 B2)
//   GET  /v1/ops[?from=N]               the registered operations with their argument types, in pages
//   GET  /v1/ops/<name>                 one operation
//   POST /v1/ops/<name>                 calls it; arguments as a JSON object, a form body or the query: {"code":0,"msg":"..","more":false}
//   GET  /v1/state[?from=N]             the state values, in pages
//   GET  /v1/state/<name>               one state value with its revision
//   GET  /v1/events                     the events a WS client can subscribe to
//   GET  /v1/drives                     the Ultimate's list of the drives, from the drive library's table (T268 B5; RestHooks::drive_table)
//   GET  /v1/machine:input              what REST holds down (T268 B3; rest_input); POST applies a batch of key, joystick and mouse events
//   and the alias table below: the paths our board tests, deploy scripts and JTAG tools use today (Q2), each one naming an operation.
//
// The adapter has no operation names of its own except in the alias table. A native route takes the name from the path, so an operation a library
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

// T268 B3: POST and GET /v1/machine:input. The application sets these to restinput_serve and restinput_release_all (restinput.h; restsrv.cc on the board); null
// (a bench without them): the route answers 501, a reset releases nothing. A POST's body is read into a buffer of REST_INPUT_BODY_MAX bytes, trx64g's cap (fork
// route_input.cc INPUT_JSON_BODY_MAX_SIZE); a longer one is 400 {"errors":["JSON body is too large."]}, trx64g's answer.
#define REST_INPUT_BODY_MAX 4096
extern int (*rest_input)(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status);
extern void (*rest_input_release)(void);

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

// The alias table is data; tests read it too. The first row that matches method and path is taken. T268 D2 (TRX64-Ultimate U24 D4, Alex 2026-11-28: the token
// counts as the person's consent): a request that carries the UI service's token runs the operation of every row, a destructive one (D19a) included, without the
// question on the screen; without a token (a build without the UI service's token) a row of a destructive operation is refused, it cannot wait for the answer.
struct RestAlias {
    const char *method;                   // "PUT"
    const char *pattern;                  // "/v1/machine:reset", or segments with {name} (becomes the argument `name`; it ends at '/' or at the pattern's next character) and {_} (ignored)
    const char *ops;                      // the operation name; null: a row that only refuses (status, refuse)
    const char *from;                     // an argument the client names `from` is `to` for the operation; null: none renamed
    const char *to;
    int body;                             // T268 B1: REST_BODY_INLINE (the request's body holds arguments), REST_BODY_FILE (the body is a file: an upload)
    const char *ext;                      // REST_BODY_FILE: the upload's extension ("prg"); null: the client's file name decides. "=name" (T268 B5): the argument `name` is the
                                          // file's extension - an upload's temp file is named after it, the `path` of a file must end in it; it is not passed on
    const char *fixed;                    // T268 B5: arguments the row sets, form text ("slot=drive_a&value=1"); a name with '?' in front is a default, set only when the client gave none
    const char *maps;                     // T268 B5: the values an argument may take, "mode:readwrite=rw,unlinked;type:d64,g64": "a=b" passes b on, a value not listed is 400
                                          // "Invalid <Name> '<value>'" (trx64g's words, fork route_drives.cc)
    const char *before;                   // T268 B6: an operation called first with its arguments, "stream.stop?id=2"; its result is not looked at
    int status;                           // T268 B5: a row that refuses (ops null): the status, and `refuse` the text, its %s the value of the pattern's first {name}
    const char *refuse;
    int flags;                            // T268 B7: REST_RELEASE_INPUT - after the operation succeeded, every REST key, line and button is let go (rest_input_release)
                                          // T268 B6: REST_NAME_NOCASE - the pattern's last segment before ':' is matched without case (trx64g's stream names)
};
enum { REST_RELEASE_INPUT = 1, REST_NAME_NOCASE = 2 };
enum { REST_BODY_INLINE = 0, REST_BODY_FILE = 1 };
extern const RestAlias rest_aliases[];
extern const int rest_naliases;

#endif
