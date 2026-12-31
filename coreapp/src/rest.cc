#include "rest.h"
#include "svclocal.h"
#include "corereport.h"
#include "webapi.h"
#include "svc.h"
#include "ops_glue.h"
#include "wsproto.h"
#include "netalloc.h"
#include "uic.h"
#include "restint.h"
#include "restxapi.h"
#include "libtab.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "gitinfo.h"


// ---- responses -------------------------------------------------------------------------------------------------------------------
static const char *reason(int status)
{
    switch (status) {
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 422: return "Unprocessable Entity";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    }
    return "Error";
}

int rest_respond(char *out, int cap, int status, const char *body, int blen)
{
    int h = snprintf(out, cap, "HTTP/1.1 %d %s\r\nServer: TRX64 core app\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                     status, reason(status), blen);
    if (h < 0 || h + blen >= cap) {
        return -1;
    }
    memcpy(out + h, body, blen);
    out[h + blen] = 0;
    return h + blen;
}

// A body built in place: it starts at out + BODY_AT, and the header is written in front of it once its length is known. A page of a listing is
// then not held twice (the task's stack is small).
int rest_respond_inplace(char *out, int cap, int status, int blen)
{
    char head[BODY_AT];
    int h = snprintf(head, sizeof(head), "HTTP/1.1 %d %s\r\nServer: TRX64 core app\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                     status, reason(status), blen);
    if (h < 0 || h >= BODY_AT || BODY_AT + blen >= cap) {
        return -1;
    }
    memmove(out + h, out + BODY_AT, blen);
    memcpy(out, head, h);
    out[h + blen] = 0;
    return h + blen;
}

int rest_respond_text(char *out, int cap, int status, const char *msg)
{
    char b[300];
    int p = 0;
    json_put(b, sizeof(b), &p, "{\"code\":%d,\"msg\":", status == 404 ? OPE_NOT_FOUND : OPE_ARG);
    json_put_string(b, sizeof(b), &p, msg);
    json_put(b, sizeof(b), &p, ",\"more\":false}");
    return rest_respond(out, cap, status, b, p);
}

int rest_serve_bad(const HttpReq &q, char *out, int cap)
{
    const RestxApi *x = restx_api();
    if (x && x->serve_bad) {
        bool handled = false;
        int n = x->serve_bad(q, out, cap, &handled);       // T268 B3: a batch above REST_INPUT_BODY_MAX, answered as trx64g answers it (400): the block's route
        if (handled) {
            return n;
        }
    }
    return rest_respond_text(out, cap, q.bad_status ? q.bad_status : 400, q.bad_why ? q.bad_why : "The request could not be read");
}

// ---- arguments from the query and the body ----------------------------------------------------------------------------------------
// Fills `o` from "a=1&b=x" (percent decoded). Later members win over earlier ones of the same name.
bool rest_form_into(const char *s, JsonObj *o, char *why, int whylen)
{
    while (s && *s) {
        const char *amp = strchr(s, '&');
        int len = amp ? (int)(amp - s) : (int)strlen(s);
        const char *eq = (const char *)memchr(s, '=', len);
        if (len > 0) {
            int kl = eq ? (int)(eq - s) : len;
            char key[JSON_KEY_MAX];
            if (kl >= (int)sizeof(key) || !http_unescape(s, kl, key, sizeof(key), true)) {
                snprintf(why, whylen, "a name in the arguments is too long or badly escaped");
                return false;
            }
            int vl = eq ? len - kl - 1 : 0;
            char *dst = o->buf + o->used;
            if (vl >= JSON_BUF_MAX - o->used || (vl && !http_unescape(eq + 1, vl, dst, JSON_BUF_MAX - o->used, true))) {
                snprintf(why, whylen, "a value in the arguments is too long or badly escaped");
                return false;
            }
            if (!vl) {
                dst[0] = 0;
            }
            int slot = -1;
            for (int k = 0; k < o->n; k++) {
                if (!strcmp(o->key[k], key)) {
                    slot = k;
                }
            }
            if (slot < 0) {
                if (o->n >= JSON_KV_MAX) {
                    snprintf(why, whylen, "more arguments than this adapter keeps");
                    return false;
                }
                slot = o->n++;
                memcpy(o->key[slot], key, strlen(key) + 1);
            }
            memset(&o->v[slot], 0, sizeof(o->v[slot]));
            o->v[slot].t = J_STR;
            o->v[slot].s = dst;
            o->used += vl + 1;
        }
        s = amp ? amp + 1 : 0;
    }
    return true;
}

bool rest_args_of(const HttpReq &q, JsonObj *o, char *why, int whylen)
{
    memset(o, 0, sizeof(*o));
    if (!rest_form_into(q.query, o, why, whylen)) {
        return false;
    }
    if (q.body_len) {
        const char *b = q.body;
        while (*b == ' ' || *b == '\r' || *b == '\n') b++;
        if (*b == '{') {
            JsonObj j;
            if (json_parse_object(q.body, q.body_len, &j, why, whylen)) {
                return false;
            }
            for (int k = 0; k < j.n; k++) {
                int slot = -1;
                for (int m = 0; m < o->n; m++) {
                    if (!strcmp(o->key[m], j.key[k])) {
                        slot = m;
                    }
                }
                if (slot < 0) {
                    if (o->n >= JSON_KV_MAX) {
                        snprintf(why, whylen, "more arguments than this adapter keeps");
                        return false;
                    }
                    slot = o->n++;
                    memcpy(o->key[slot], j.key[k], strlen(j.key[k]) + 1);
                }
                o->v[slot] = j.v[k];
                if (j.v[k].t == J_STR) {
                    int l = (int)strlen(j.v[k].s) + 1;
                    if (o->used + l > JSON_BUF_MAX) {
                        snprintf(why, whylen, "the arguments are longer than this adapter keeps");
                        return false;
                    }
                    memcpy(o->buf + o->used, j.v[k].s, l);
                    o->v[slot].s = o->buf + o->used;
                    o->used += l;
                }
            }
        } else if (!rest_form_into(q.body, o, why, whylen)) {
            return false;
        }
    }
    return true;
}

// T389 3.4: the operation started a job. The UI task gives it its number at its next pass: waited for at most a second; without it the sentence stands alone.
static int respond_job(uint32_t before, const OpResult &r, char *out, int cap)
{
    char b[700], id[8] = "";
    for (int t = 0; t < 50 && !id[0]; t++) {
        if (rest_uic->port.sleep_ms) {
            rest_uic->port.sleep_ms(rest_uic->port.user, 20);
        }
        uic_hold(rest_uic);
        for (int i = 0; i < UIC_JOBS; i++) {
            const UicJob &j = rest_uic->job[i];
            if (j.used && (int32_t)((uint32_t)atoi(j.id + 1) - before) > 0) {
                snprintf(id, sizeof(id), "%s", j.id);
            }
        }
        uic_release(rest_uic);
    }
    int p = 0;
    svc_put_result(b, sizeof(b), &p, r);
    if (id[0]) {
        p--;                                                              // before the closing brace
        json_put(b, sizeof(b), &p, ",\"job\":\"%s\"}", id);
    }
    return rest_respond(out, cap, 200, b, p);
}

// ---- routes ------------------------------------------------------------------------------------------------------------------------
static int list_events(CoreCtx *c, char *out, int cap)
{
    OpRegistry *reg = ops_of(c);
    char body[2048];
    int p = 0;
    json_put(body, sizeof(body), &p, "{\"count\":%d,\"events\":[", reg->nevents());
    for (int i = 0; i < reg->nevents(); i++) {
        if ((i && !json_put(body, sizeof(body), &p, ",")) || !svc_put_event(body, sizeof(body), &p, *reg->event_at(i))) {
            break;
        }
    }
    json_put(body, sizeof(body), &p, "]}");
    return rest_respond(out, cap, 200, body, p);
}

static RestHooks s_hooks;

static int respond_result(char *out, int cap, const OpResult &r)
{
    char b[OP_MSG_MAX * 2 + 64 + 400];
    int p = 0;
    svc_put_result(b, sizeof(b), &p, r);
    return rest_respond(out, cap, svc_http_status(r.code), b, p);
}


UicService *rest_uic;
bool (*rest_ui_op_destructive)(const char *op);
bool (*rest_ui_op_ask)(const char *op, const char *query, const char *body, int body_len, char *reply, int cap, int *status);

int rest_op_exec(CoreCtx *c, const char *name, const char *query, const char *body, int body_len, OpResult *r)
{
    HttpReq *q = net_new<HttpReq>();
    JsonObj *a = net_new<JsonObj>();
    if (!q || !a) {                                                       // no memory (the board's `new` would halt): the call fails, it does not run
        net_delete(q);
        net_delete(a);
        svc_fail(r, OPE_FAILED, "no memory for the request");
        return OPE_FAILED;
    }
    memset(q, 0, sizeof(*q));
    snprintf(q->query, sizeof(q->query), "%s", query ? query : "");
    int bl = body_len < HTTP_BODY_MAX ? body_len : HTTP_BODY_MAX;
    if (bl > 0) memcpy(q->body, body, bl);
    q->body_len = bl;
    char why[160];
    int rc;
    if (!rest_args_of(*q, a, why, sizeof(why))) {
        svc_fail(r, OPE_ARG, "%s", why);
        rc = OPE_ARG;
    } else {
        svc_take_yes(a);                    // T389 §6: a call that brought it and was asked anyway (svc_yes_counts)
        rc = svc_call(c, name, a, r);
    }
    net_delete(a);
    net_delete(q);
    return rc;
}
bool rest_body_yes(const char *op, const char *body)
{
    HttpReq *q = net_new<HttpReq>();
    JsonObj *a = net_new<JsonObj>();
    bool yes = false;
    if (q && a) {
        memset(q, 0, sizeof(*q));
        const int n = (int)strlen(body) < HTTP_BODY_MAX ? (int)strlen(body) : HTTP_BODY_MAX;
        memcpy(q->body, body, n);
        q->body_len = n;
        char why[160];
        yes = rest_args_of(*q, a, why, sizeof(why)) && svc_take_yes(a) && svc_yes_counts(op, *a);
    }
    net_delete(a);
    net_delete(q);
    return yes;
}
int svc_call_net(CoreCtx *c, const char *name, const JsonObj *args, OpResult *r)
{
    if (rest_ui_op_destructive && rest_ui_op_destructive(name)) {
        svc_fail(r, OPE_FAILED, "%s asks for a confirmation first: POST /v1/ops/%s and answer the question it opens", name, name);
        return r->code;
    }
    return svc_call(c, name, args, r);
}
int (*rest_report)(CoreCtx *c, char *body, int cap, char *stamp, int stamplen);

bool rest_token_ok(const char *t)
{
    return rest_uic && uic_token_ok(rest_uic, t);
}

// T162: the report as a download - plain text, and the browser saves it under <YYYYMMDD-HHMMSS>.txt
static int respond_report(CoreCtx *c, char *out, int cap)
{
    if (!rest_report) {
        return rest_respond_text(out, cap, 501, "This build has no bug report");
    }
    char stamp[24];
    int n = rest_report(c, out + BODY_AT, cap - BODY_AT, stamp, sizeof(stamp));
    if (n < 0) {
        return rest_respond_text(out, cap, 503, "The bug report is being made or does not fit; try again");
    }
    char head[BODY_AT];
    int h = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nServer: TRX64 core app\r\nContent-Type: text/plain; charset=utf-8\r\n"
                     "Content-Disposition: attachment; filename=\"%s.txt\"\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", stamp, n);
    if (h < 0 || h >= BODY_AT) {
        return -1;
    }
    memmove(out + h, out + BODY_AT, n);
    memcpy(out, head, h);
    out[h + n] = 0;
    return h + n;
}

static char s_start_what[200];
static volatile bool s_start_gate, s_start_done;

void rest_starting(const char *what)
{
    if (s_start_done) {
        return;
    }
    snprintf(s_start_what, sizeof(s_start_what), "%s", what ? what : "");   // a request may read it meanwhile: the text can be torn, never unterminated
    s_start_gate = true;
}

void rest_started(void)
{
    s_start_done = true;
    s_start_gate = false;
}

bool rest_start_gate(void)
{
    return s_start_gate;
}

int rest_object_members(const char *obj, char *buf, int cap)
{
    int a = 0, b = obj ? (int)strlen(obj) : 0;
    while (a < b && isspace((unsigned char)obj[a])) a++;
    while (b > a && isspace((unsigned char)obj[b - 1])) b--;
    if (b - a < 2 || obj[a] != '{' || obj[b - 1] != '}') {
        return -1;
    }
    a++;
    b--;
    while (a < b && isspace((unsigned char)obj[a])) a++;
    while (b > a && isspace((unsigned char)obj[b - 1])) b--;
    if (b - a >= cap) {
        return -1;
    }
    memcpy(buf, obj + a, b - a);
    buf[b - a] = 0;
    return b - a;
}

void rest_set_hooks(const RestHooks &h)
{
    s_hooks = h;
}
const RestHooks &rest_hooks()
{
    return s_hooks;
}

// The table of the block ultimate_rest (restxapi.h): null when the application is built without it (the record's [core] no_ultimate_rest) or a bench does not link it.
const RestxApi *restx_api()
{
    uint32_t size = 0;
    const RestxApi *x = (const RestxApi *)libtab_export(RESTX_API_NAME, 1, &size);
    return x && size >= sizeof(RestxApi) ? x : 0;
}

// The gates every request passes before any route, in this order: the start (T192.3), the service switch (T228 R21), the name in Host and the page that sent the request (T377, the host's rules:
// uic.h), the password (T228 R21), the access key (T192.1 D-G, T360 D17) with its brake on guessing.
// The password is not asked of the page and of the UI service it talks to: a browser cannot send X-Password with a page or a socket, and there the access key is the lock (all but hello need it).
enum { GATE_OK = 0, GATE_START, GATE_OFF, GATE_NAME, GATE_SITE, GATE_PASSWORD, GATE_TOKEN, GATE_GUESS, GATE_UNREAD };
static bool ui_path(const char *path) { return rest_uic && (!strcmp(path, "/") || !strncmp(path, "/v1/ui/", 7)); }
static int gate_of(const HttpReq &q)
{
    if (s_start_gate) {
        return GATE_START;
    }
    if (q.local) {                                          // T324 D10: an application on the board: no network, no key
        return GATE_OK;
    }
    if (s_hooks.enabled && !s_hooks.enabled()) {
        return GATE_OFF;
    }
    if (!uic_host_ok(q.host)) {
        return GATE_NAME;
    }
    if ((q.ws_upgrade || strcmp(q.method, "GET") || !uic_route_public(q.method, q.path)) && uic_cross_site(q.origin, q.host, q.fetch_site)) {
        return GATE_SITE;
    }
    if (s_hooks.password && !ui_path(q.path)) {
        const char *pw = s_hooks.password();
        if (pw && pw[0] && strcmp(q.password, pw) != 0) {                // a missing header is an empty string: it never equals a set password
            return GATE_PASSWORD;
        }
    }
    const int key = rest_uic ? uic_gate(rest_uic, q.method, q.path, q.tok_q, q.tok_bearer, q.tok_x, q.peer) : 0;    // S2: before every route
    if (key) {
        return key == 429 ? GATE_GUESS : key == 503 ? GATE_UNREAD : GATE_TOKEN;
    }
    return GATE_OK;
}

int rest_gate_http(const HttpReq &q)
{
    static const int code[] = { 0, 503, 503, 403, 403, 403, 401, 429, 503 };     // the order of the GATE_ values
    return code[gate_of(q)];
}

bool rest_open(const HttpReq &q)
{
    const int g = gate_of(q);
    return g == GATE_OK || g == GATE_TOKEN || g == GATE_GUESS || g == GATE_UNREAD;
}

// The table of the block web (webapi.h): null when the application is built without it.
const WebApi *web_api()
{
    uint32_t size = 0;
    const WebApi *x = (const WebApi *)libtab_export(WEB_API_NAME, 1, &size);
    return x && size >= sizeof(WebApi) ? x : 0;
}

// A refusal of a gate: `msg` for our own clients, `errors` beside it for the Ultimate's (T268 B2).
static int refuse(char *out, int cap, int status, const char *msg)
{
    char b[900];
    int p = 0;
    json_put(b, sizeof(b), &p, "{\"code\":%d,\"msg\":", OPE_ARG);
    json_put_string(b, sizeof(b), &p, msg);
    json_put(b, sizeof(b), &p, ",\"more\":false,\"errors\":[");
    json_put_string(b, sizeof(b), &p, msg);
    json_put(b, sizeof(b), &p, "]}");
    return rest_respond(out, cap, status, b, p);
}

int rest_serve(CoreCtx *c, const HttpReq &q, char *out, int cap, bool *ws)
{
    *ws = false;
    const int gate = gate_of(q);
    if (gate == GATE_START) {                                             // before the token gate exists: nothing of the service is reached
        char what[sizeof(s_start_what)];
        memcpy(what, s_start_what, sizeof(what));
        what[sizeof(what) - 1] = 0;
        char b[300];
        int p = 0;
        const char *msg = what[0] ? what : "Starting";
        int keep = (int)strlen(msg);                                      // too long for b: cut the text until the string and the tail fit, the JSON stays valid
        for (;;) {
            char cut[sizeof(s_start_what)];
            memcpy(cut, msg, keep);
            cut[keep] = 0;
            p = 0;
            bool ok = json_put(b, sizeof(b), &p, "{\"code\":-1,\"msg\":") && json_put_string(b, sizeof(b), &p, cut)
                      && json_put(b, sizeof(b), &p, ",\"starting\":true,\"more\":false}");
            if (ok || keep == 0) {
                break;
            }
            keep -= keep > 16 ? 16 : keep;
        }
        return rest_respond(out, cap, 503, b, p);
    }
    if (gate == GATE_OFF) {
        return rest_respond_text(out, cap, 503, "The web remote control service is disabled");
    }
    if (gate == GATE_NAME) {
        return refuse(out, cap, 403, "The board does not answer to this name, for your protection against pages of the internet that borrow its address. "
                                     "Open it by its address (http://192.168...), by a name without a dot or by a name ending in .local.");
    }
    if (gate == GATE_SITE) {
        return refuse(out, cap, 403, "The request comes from another web page or site; the board answers only requests of its own page.");
    }
    if (gate == GATE_PASSWORD) {                                          // T268 B2: trx64g's answer (FW api/routes.h:324-335), which C64RE reads as "wants its password"
        static const char forbidden[] = "{\"errors\":[\"Forbidden.\"]}";
        return rest_respond(out, cap, 403, forbidden, (int)sizeof(forbidden) - 1);
    }
    if (gate == GATE_TOKEN) {                                             // T192.1 D-G: the token gate comes before every route (S2); T268 B2: `errors` beside `msg`
        const bool is_ws_path = !strcmp(q.path, "/v1/ws") || !strcmp(q.path, "/v1/ui/ws");
        return refuse(out, cap, 401, is_ws_path ? "This needs the access key of the board: ws://host/v1/ui/ws?t=<key>. The key is in the host menu, F8, tab Network."
                                                : "This needs the access key of the board: t=<key>, Authorization: Bearer <key> or X-Trx-Token. The key is in the host menu, F8, tab Network.");
    }
    if (gate == GATE_UNREAD) {
        return refuse(out, cap, 503, UIC_KEY_UNREAD_WHY);
    }
    if (gate == GATE_GUESS) {
        return refuse(out, cap, 429, "Too many wrong access keys from this device. Wait 30 seconds, then try again.");
    }
    if (rest_uic && !strcmp(q.path, "/")) {
        if (strcmp(q.method, "GET")) {
            return rest_respond_text(out, cap, 405, "GET only");
        }
        char b[260];
        int p = 0;
        json_put(b, sizeof(b), &p, "{\"app\":\"TRX64 core application\",\"hello\":\"/v1/ui/hello\",\"login\":\"t=<key>: the access key of the host menu, F8, tab Network\"}");
        return rest_respond(out, cap, 200, b, p);
    }
    if (q.ws_upgrade && !strcmp(q.method, "GET") && (!strcmp(q.path, "/v1/ws") || (rest_uic && !strcmp(q.path, "/v1/ui/ws")))) {
        char acc[32];
        ws_accept_key(q.ws_key, acc);
        int n = snprintf(out, cap, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
        if (n < 0 || n >= cap) {
            return -1;
        }
        *ws = true;
        return n;
    }
    const bool get = !strcmp(q.method, "GET"), post = !strcmp(q.method, "POST");
    if (strncmp(q.path, "/v1/", 4) != 0 && strcmp(q.path, "/v1")) {
        return rest_respond_text(out, cap, 404, "Nothing here: the interface is under /v1/");
    }
    if (!strcmp(q.path, "/v1/info")) {
        if (!get) {
            return rest_respond_text(out, cap, 405, "GET only");
        }
        char b[1280];
        int p = 0;
        OpRegistry *reg = ops_of(c);
        json_put(b, sizeof(b), &p, "{\"api\":2,\"core\":");
        json_put_string(b, sizeof(b), &p, c->desc ? c->desc->cor_name : "");
        json_put(b, sizeof(b), &p, ",\"version\":");
        json_put_string(b, sizeof(b), &p, c->core_version);
        json_put(b, sizeof(b), &p, ",\"app\":");                       // T221: the core app and the host gateware, SemVer strings
        json_put_string(b, sizeof(b), &p, APP_VERSION_STRING);
        json_put(b, sizeof(b), &p, ",\"host\":");
        json_put_string(b, sizeof(b), &p, c->host_version);
        json_put(b, sizeof(b), &p, ",\"ops\":%d,\"state\":%d,\"events\":%d", reg->nops(), reg->nstates(), reg->nevents());
        const char *uid = s_hooks.unique_id ? s_hooks.unique_id() : 0;
        if (uid && uid[0]) {
            json_put(b, sizeof(b), &p, ",\"unique_id\":");
            json_put_string(b, sizeof(b), &p, uid);
        }
        if (s_hooks.ident) {                                              // T268 B2: the Ultimate's members (none of them is one of the base's)
            char id[700];
            int n = s_hooks.ident(id, sizeof(id));
            if (n > 0) {
                json_put(b, sizeof(b), &p, ",%s", id);
            }
        }
        if (!restx_api()) {                                               // T354 D16: said only when the routes are off, so that the answer of a core that has them stays as it was
            json_put(b, sizeof(b), &p, ",\"ultimate_rest\":false");
        }
        json_put(b, sizeof(b), &p, ",\"errors\":[]}");
        return rest_respond(out, cap, 200, b, p);
    }
    if (rest_uic && strncmp(q.path, "/v1/ui/", 7) == 0) {
        int status = 200;
        int n = uic_http(rest_uic, q.method, q.path, q.body, q.body_len, out + BODY_AT, cap - BODY_AT - 1, &status);
        if (n >= 0) {
            return rest_respond_inplace(out, cap, status, n);
        }
        if (n == -1) {
            return rest_respond_text(out, cap, 507, "The answer does not fit");
        }
    }
    if (!strcmp(q.path, "/v1/report")) {
        return get ? respond_report(c, out, cap) : rest_respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/ops")) {
        return get ? rest_respond_inplace(out, cap, 200, svc_ops_page(c, svc_from(q.query), out + BODY_AT, cap - BODY_AT - 1)) : rest_respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/state")) {
        return get ? rest_respond_inplace(out, cap, 200, svc_states_page(c, svc_from(q.query), out + BODY_AT, cap - BODY_AT - 1)) : rest_respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/list") || !strncmp(q.path, "/v1/list/", 9)) {
        if (!get) {
            return rest_respond_text(out, cap, 405, "GET only");
        }
        int status = 200;
        const int n = svc_list(c, q.path[8] ? q.path + 9 : "", q.query, out + BODY_AT, cap - BODY_AT - 1, &status);
        return n < 0 ? rest_respond_text(out, cap, 507, "The answer does not fit") : rest_respond_inplace(out, cap, status, n);
    }
    if (!strcmp(q.path, "/v1/events")) {
        return get ? list_events(c, out, cap) : rest_respond_text(out, cap, 405, "GET only");
    }
    if (!strncmp(q.path, "/v1/ops/", 8)) {
        const char *name = q.path + 8;
        if (get) {
            const OpDef *d = ops_of(c)->find_op(name);
            if (!d) {
                OpResult r;
                svc_fail(&r, OPE_NOT_FOUND, "No operation \"%s\" is registered", name);
                return respond_result(out, cap, r);
            }
            char b[1500];
            int p = 0;
            svc_put_op(c, b, sizeof(b), &p, *d);
            return rest_respond(out, cap, 200, b, p);
        }
        if (!post) {
            return rest_respond_text(out, cap, 405, "GET describes an operation, POST calls it");
        }
        JsonObj a;
        char why[160];
        const bool parsed = rest_args_of(q, &a, why, sizeof(why));
        const bool yes = parsed && svc_take_yes(&a) && svc_yes_counts(name, a);             // T389 §6: the answer that came with the call
        if (!yes && rest_ui_op_destructive && rest_ui_op_ask && rest_ui_op_destructive(name)) {     // D18, D19a: else no REST path runs a destructive operation unasked
            char b[300];
            int status = 202;
            rest_ui_op_ask(name, q.query, q.body, q.body_len, b, sizeof(b), &status);
            return rest_respond(out, cap, status, b, (int)strlen(b));
        }
        OpResult r;
        if (!parsed) {
            svc_fail(&r, OPE_ARG, "%s", why);
            return respond_result(out, cap, r);
        }
        const OpDesc *od = svc_desc(name);
        const uint32_t jobs = rest_uic ? rest_uic->job_n : 0;
        svc_call(c, name, &a, &r);
        if (r.code == OPE_OK && od && (od->flags & OD_JOB) && rest_uic) {
            return respond_job(jobs, r, out, cap);
        }
        return respond_result(out, cap, r);
    }
    if (!strncmp(q.path, "/v1/state/", 10)) {
        if (!get) {
            return rest_respond_text(out, cap, 405, "GET only");
        }
        const StateDef *d = ops_of(c)->find_state(q.path + 10);
        if (!d) {
            return rest_respond_text(out, cap, 404, "No such state value");
        }
        char b[600];
        int p = 0;
        svc_put_state(c, b, sizeof(b), &p, *d);
        return rest_respond(out, cap, 200, b, p);
    }
    // the Ultimate's routes (T268, T354 D16): the block ultimate_rest, when the application has it; without it every one of them is a path nobody knows
    const RestxApi *x = restx_api();
    if (x && x->serve) {
        bool handled = false;
        int n = x->serve(c, q, out, cap, &handled);
        if (handled) {
            return n;
        }
    }
    return rest_respond_text(out, cap, 404, "No such route");
}

// ---- the body path (T268 B1) ----------------------------------------------------------------------------------------------------------
static RestTemp s_temp;
void rest_set_temp(const RestTemp &t)
{
    s_temp = t;
}
const RestTemp &rest_temp()
{
    return s_temp;
}

int rest_body_plan(CoreCtx *c, HttpReq *q)
{
    if (gate_of(*q) != GATE_OK) {                                         // refused before any route: the answer needs no body, none is read
        q->skip_body = true;
        return 0;
    }
    const RestxApi *x = restx_api();
    return x && x->body_plan ? x->body_plan(c, q) : 0;                    // the Ultimate's routes plan their bodies; every other route takes the inline body
}

// ---- the group `svc` (T324 D10) ------------------------------------------------------------------------------------------------------
static int local_serve(void *user, const HttpReq &q, char *out, int cap)
{
    bool ws = false;
    return rest_serve((CoreCtx *)user, q, out, cap, &ws);
}
static UicService *local_service(void) { return rest_uic; }

LocalSvc *rest_local_svc(CoreCtx *c)
{
    static const LocalPort port = { 0, local_serve, rest_serve_bad, local_service, CORE_REPORT_MAX + 4096 };      // out_max as restsrv.cc's
    static LocalSvc svc(port);
    svc.set_user(c);
    return &svc;
}
