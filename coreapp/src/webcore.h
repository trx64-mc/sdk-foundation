// T389 3.2, S13: files up and down while a core runs, the address the host has (webfile.cc): PUT and GET /v1/web/fs/file, and GET /v1/web/fs/check which a client asks before it
// sends a body. Over the core's CoreFs, so the file rules of the core (a read only medium, /Flash) hold. Part of the block `web`.
#ifndef COREAPP_WEBCORE_H
#define COREAPP_WEBCORE_H

#include "ctx.h"
#include "webfile.h"

// Before webfile_*: the file system the routes work on. `is_private`, `is_busy` and the critical section are the board's (null in a test).
void webcore_start(CoreCtx *c, bool (*is_private)(const char *), bool (*is_busy)(const char *), void (*crit_enter)(void), void (*crit_exit)(void));
// HttpReq::plan: -1 not a route of this module (rest_body_plan is asked), else as HttpReq::plan.
int webcore_body_plan(HttpReq *q);
// A ready request: the length of the answer in out, -1 when it does not fit; -2: not a route of this module, or refused by a gate (rest_serve answers).
int webcore_serve(const HttpReq &q, char *out, int cap);
// GET /v1/web/fs/file as a stream (a refusal is one too); null: not this route.
NetStream *webcore_stream(const HttpReq &q);

#endif
