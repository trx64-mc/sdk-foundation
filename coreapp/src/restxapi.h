// The kernel's side of the block ultimate_rest (T354 D16, issue #505): the Ultimate's REST routes (T268) - the alias table with its drives, runners, streams and configs, GET /v1/version,
// /v1/machine:input, GET /v1/drives and PUT /v1/apps:run_file and /v1/apps/<name>:run. The block (restx.cc, restinput_http.cc, restx_block.cc) exports ONE table, "restx", and rest.cc asks it for
// every request none of the base's own routes took (/v1/ui, ops, state, events, report, info and the WebSocket stay in the base, and so do all operations the routes call). A core whose record
// has `no_ultimate_rest` is built without the block: the table is not there, and each of these paths is a path nobody knows (404 "No such route").
#ifndef COREAPP_RESTXAPI_H
#define COREAPP_RESTXAPI_H

#include <stdint.h>
#include "ctx.h"
#include "httpreq.h"

#define RESTX_API_NAME "restx"

struct RestxApi {
    uint32_t size;                                                                          // sizeof(RestxApi), the table's first word (libslot.h)
    // The whole response for a request that is one of the block's routes (*handled true); *handled false: it is not, and the base answers 404.
    int (*serve)(CoreCtx *c, const HttpReq &q, char *out, int cap, bool *handled);
    // Where the body of such a request goes (rest_body_plan after the gates): 0 or the status that refuses, as HttpReq::plan.
    int (*body_plan)(CoreCtx *c, HttpReq *q);
    // The answer for a request of the block's that never became ready (the batch above its size is 400, as trx64g answers it).
    int (*serve_bad)(const HttpReq &q, char *out, int cap, bool *handled);
};

// The table, or null when the application has not the block.
const RestxApi *restx_api();

#endif
