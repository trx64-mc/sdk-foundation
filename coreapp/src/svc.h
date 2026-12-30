// The service layer's door for transports (T104.1 D3): REST and WS JSON-RPC are adapters that turn text into the typed call the registry takes and the
// result back into text. This file is what they share; neither of them names an operation (S2): the names come from the request, the types from what
// the contributors registered. A call goes through ops_call, so it runs on the executor like the menu's calls do.
#ifndef COREAPP_SVC_H
#define COREAPP_SVC_H

#include "ctx.h"
#include "svcjson.h"

// Calls operation `name` with the members of `args` (null: none). The members are matched to the operation's registered arguments by name and
// handed over as text or numbers for the registry to check against their types. A member the operation has no argument of, a blob argument, a text
// where a number is wanted - each is OPE_ARG with the reason in r->msg, and nothing runs. An unknown operation is OPE_NOT_FOUND, and so is an internal one
// (OD_INTERNAL): the menu calls those through ops_call.
int svc_call(CoreCtx *c, const char *name, const JsonObj *args, OpResult *r);

// The HTTP status a result code is carried as by REST (200 for OPE_OK).
int svc_http_status(int code);

// JSON writers; each returns false when the text does not fit the buffer (*pos unchanged then).
// {"code":0,"msg":"...","more":false}
bool svc_put_result(char *out, int cap, int *pos, const OpResult &r);
// One operation: {"name":"..","owner":"..","args":[{"name":"..","type":"int","min":0,"max":9}, ...]} and, when it is described: "title", "help", "word", "asks", "job", and "optional" on
// the arguments that may be left out.
bool svc_put_op(CoreCtx *c, char *out, int cap, int *pos, const OpDef &d);
// One state value: {"name":"..","owner":"..","value":"..","rev":3} (value null: nothing)
bool svc_put_state(CoreCtx *c, char *out, int cap, int *pos, const StateDef &d);
bool svc_put_event(char *out, int cap, int *pos, const EventDef &d);

// ---- T389 D3: the description of an operation, beside the register (ops.h stays as it is) -------------------------------------------------------------------------------
enum OpDescFlag {
    OD_ASKS = 1,                          // a person is asked before it does anything, whoever calls it
    OD_JOB = 2,                           // it answers `job` at once and goes on; progress and cancel are the service's (/v1/ui/state)
    OD_INTERNAL = 4                       // a helper of the menu: not listed, and no transport calls it (svc_call)
};
struct OpDesc {
    const char *op, *title, *help;        // help: one line
    const char *word;                     // the terminal's short word with its sign, "/start", "!copy", "*"; null: none
    uint8_t opt;                          // how many of the last arguments may be left out: they arrive as "" or 0
    uint8_t flags;                        // OpDescFlag
};
void svc_describe(const OpDesc *tab, int n);      // adds a table (the base's, the host's, the core's own); it stays where it is. The same table again: nothing
const OpDesc *svc_desc(const char *op);           // null: it is shown by its name
bool svc_internal(const char *op);                // OD_INTERNAL
extern bool (*svc_asks)(const char *op);          // what the application knows beside OD_ASKS (a core: rest_ui_op_destructive's list); null: nothing

// The pages of GET /v1/ops and GET /v1/state: from the `from`th on, as many as fit; the length of the body. One that is too
// long for a whole page stands there by its name with "cut":true, and the list goes on.
int svc_ops_page(CoreCtx *c, int from, char *body, int cap);
int svc_states_page(CoreCtx *c, int from, char *body, int cap);

// ---- T389 3.2: GET /v1/list/<name>: {"name":"..","items":[..],"next":N|null}. `from` in, `next` out -----------------------------------------------------------------
struct SvcList {
    const char *name;
    // Writes the whole body with ListW and sets *status; -1: not even an empty list fits. `query`: the request's, as sent (its other members are the list's own).
    int (*page)(CoreCtx *c, const char *query, int from, char *out, int cap, int *status);
};
struct ListW {
    char *out;
    int cap, p, n, next;
    bool ok;
    ListW(char *o, int c, const char *name);
    // Before and after each item: `if (!w.item() || !json_put(w.out, w.cap, &w.p, ...)) { w.full(i); break; }` - full() takes the item that does not fit back; its number is `next`.
    bool item();
    void full(int i);
    int end(const char *more = 0);        // `more`: members after the list (",\"total\":3"); the length, -1 when even that does not fit
private:
    int mark;
};
void svc_lists(const SvcList *tab, int n);        // adds a table, as svc_describe
int svc_list(CoreCtx *c, const char *name, const char *query, char *out, int cap, int *status);    // "" names the lists there are
int svc_list_fail(char *out, int cap, int *status, int code, const char *why);                     // {"code":..,"msg":".."}
bool svc_qfield(const char *query, const char *key, char *out, int max);                           // one member of a query, percent-decoded; false: not there, or a %00 in it
int svc_from(const char *query);                  // its `from`, 0 without

// T389 §6: the answer that comes with a call. svc_take_yes() takes the member "yes" out of the arguments and says whether it was true; svc_yes_counts() says whether it may stand in
// for the question: not for an update, a restore, a format or anything on the flash (no operation of those names, no argument that names a place on /Flash).
bool svc_take_yes(JsonObj *a);
bool svc_yes_counts(const char *op, const JsonObj &a);

// A result of this layer's own (not an operation's): code and sentence.
void svc_fail(OpResult *r, int code, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
