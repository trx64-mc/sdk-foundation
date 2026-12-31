#include "webnet.h"
#include "webui.h"
#include "webpkg.h"
#include "webapi.h"
#include "webfile.h"
#include "hostreport_live.h"
#include "svcjson.h"
#include "svc.h"
#include "ops_glue.h"
#include "hostops.h"
#include "wsproto.h"
#include "svclocal.h"
#include "hostreport.h"
#include "uic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "netalloc.h"

// A body built in place: it starts at out + BODY_AT and the header is written in front of it once its length is known, so a page is never held twice.
#define BODY_AT 640                        // the head goes in front of the body: the page's policy with its two hashes makes it long

static int finish(char *out, int cap, const char *status, const char *type, int blen, const char *extra, const char *csp = 0)
{
    // the head is written where the body will not be (the body starts at BODY_AT), then the body is moved up to it: no second buffer on the task's stack
    int h = snprintf(out, BODY_AT, "HTTP/1.1 %s\r\nServer: TRX64 host\r\nContent-Type: %s\r\n%s%s%s%sContent-Length: %d\r\nConnection: close\r\n\r\n",
                     status, type, extra, csp ? "Content-Security-Policy: " : "", csp ? csp : "", csp ? "\r\n" : "", blen);
    if (h < 0 || h >= BODY_AT || BODY_AT + blen >= cap) {
        return -1;
    }
    memmove(out + h, out + BODY_AT, blen);
    out[h + blen] = 0;
    return h + blen;
}

static int respond(char *out, int cap, const char *status, const char *type, const char *body, int len)
{
    if (BODY_AT + len >= cap) {
        return -1;
    }
    memcpy(out + BODY_AT, body, len);
    return finish(out, cap, status, type, len, "");
}

static const char *status_text(int code)
{
    return code == 400 ? "400 Bad Request" : code == 401 ? "401 Unauthorized" : code == 403 ? "403 Forbidden" : code == 405 ? "405 Method Not Allowed" : code == 409 ? "409 Conflict" :
           code == 411 ? "411 Length Required" : code == 413 ? "413 Payload Too Large" : code == 414 ? "414 URI Too Long" : code == 415 ? "415 Unsupported Media Type" :
           code == 423 ? "423 Locked" : code == 431 ? "431 Request Header Fields Too Large" : code == 501 ? "501 Not Implemented" : code == 503 ? "503 Service Unavailable" :
           code == 507 ? "507 Insufficient Storage" : code == 201 ? "201 Created" : code == 200 ? "200 OK" : code == 202 ? "202 Accepted" : code == 422 ? "422 Unprocessable Content" : code == 500 ? "500 Internal Server Error" : "404 Not Found";
}

static int respond_error(char *out, int cap, int code, const char *why = 0)
{
    char msg[300];
    int n = 0;
    if (why && why[0]) {
        bool ok = json_put(msg, sizeof(msg), &n, "{\"error\":%d,\"why\":", code) && json_put_string(msg, sizeof(msg), &n, why) && json_put(msg, sizeof(msg), &n, "}\n");
        if (!ok) n = 0;
    }
    if (!n) {
        n = snprintf(msg, sizeof(msg), "{\"error\":%d}\n", code);
    }
    return respond(out, cap, status_text(code), "application/json", msg, n);
}

// What a request renders from: its own copy of the snapshot and the note, taken at once.
struct View {
    WebSnapshot s;
    char note[96];
};

// The answer of a route that used to render the page of T106 (a POST of the old forms): the note as JSON, with the open question when there is one.
static int send_note(char *out, int cap, const char *status, const View *v, const char *note)
{
    if (cap <= BODY_AT) {
        return -1;
    }
    char *b = out + BODY_AT;
    int c = cap - BODY_AT, p = 0;
    bool ok = json_put(b, c, &p, "{\"note\":") && json_put_string(b, c, &p, note ? note : v->note);
    if (ok && v->s.q_text[0]) {
        ok = json_put(b, c, &p, ",\"q\":") && json_put_string(b, c, &p, v->s.q_id) && json_put(b, c, &p, ",\"question\":") && json_put_string(b, c, &p, v->s.q_text);
    }
    if (!ok || !json_put(b, c, &p, "}")) {
        return -1;
    }
    return finish(out, cap, status, "application/json", p, "");
}

// The page (webpkg.h): one document, gzip as it is stored. It is not cached; its policy names the hashes of its own script and style, so nothing else can run in it.
static int send_page(char *out, int cap, const WebPkgFile *f)
{
    if (cap <= BODY_AT || (int)f->gz_len + BODY_AT >= cap) {
        return -1;
    }
    memcpy(out + BODY_AT, f->gz, f->gz_len);
    static const char kPage[] = "Content-Encoding: gzip\r\nVary: Accept-Encoding\r\nCache-Control: no-cache\r\nX-Content-Type-Options: nosniff\r\n";
    return finish(out, cap, "200 OK", f->type, (int)f->gz_len, kPage, webpkg_csp());
}

// GET of anything that is not under /v1/: "/" and every path without a file name are the page; a path with a file name is not found. -1: does not fit; -3: not found.
static int serve_static(const char *path, char *out, int cap)
{
    const char *last = strrchr(path, '/');
    last = last ? last + 1 : path;
    if (strchr(last, '.') && strcmp(last, "index.html")) {
        return -3;
    }
    const WebPkgFile *f = webpkg_find("index.html");
    return f ? send_page(out, cap, f) : -3;
}

// GET /v1/report: the text (up to HOST_REPORT_MAX) goes out in the same piece as its headers; the buffer is released when it is copied.
static int send_report(char *out, int cap, const View *v)
{
    int len = 0;
    const char *text = hostreport_make(&v->s, &len);
    if (!text) {
        return respond_error(out, cap, 503);
    }
    bool valid;
    uint32_t ft = hostreport_fattime(&valid);
    char extra[200];
    web_report_head(ft, valid, extra, sizeof(extra));
    char head[420];
    int h = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nServer: TRX64 host\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n", extra, len);
    int r = -1;
    if (h > 0 && h + len < cap) {
        memcpy(out + h, text, len);
        memcpy(out, head, h);
        out[h + len] = 0;
        r = h + len;
    }
    hostreport_release();
    return r;
}

static UicService *g_uic;

void webnet_set_service(UicService *svc) { g_uic = svc; }
UicService *webnet_service() { return g_uic; }

// T389 3.2: the addresses of the operations, the states and the lists
static bool api_route(const char *path)
{
    static const char *const R[] = { "/v1/ops", "/v1/state", "/v1/list" };
    for (const char *r : R) {
        const size_t n = strlen(r);
        if (!strncmp(path, r, n) && (!path[n] || path[n] == '/')) {
            return true;
        }
    }
    return !strcmp(path, "/v1/info");
}

// T360 A (T200 P1): which requests need the access key. Everything that is not a plain read of the page or of the open facts: every method but GET under /v1/, the log, the web API's reads
// (they list files) and the service's routes but hello. The page, its files (/w/) and /v1/status are open reads as before.
static bool needs_token(const HttpReq &q)
{
    const bool get = !strcmp(q.method, "GET");
    if (!strncmp(q.path, "/v1/ui/", 7)) {
        return !uic_route_public(q.method, q.path);
    }
    if (!strcmp(q.path, "/v1/report") || !strncmp(q.path, "/v1/web/", 8) || api_route(q.path)) {
        return true;
    }
    return !get && !strncmp(q.path, "/v1/", 4);
}

// 0: go on; 400: a path that is none; 401: no valid key; 503: the key cannot be read now; 403: another site; 429: this address guesses; WEBNET_NAME: a name that is not the board's. The path is judged as it is served: percent-decoded, alone.
// A '?' or '#' that was sent as %3F or %23 is no path of the host: a route would be told apart from the text behind it in another way than here. The token is the header's or `t=` as before; a form of another site is stopped by the cross-site check, not by where the token is.
#define WEBNET_NAME 4031
static int guard(const HttpReq &q)
{
    if (strpbrk(q.path, "?#")) {
        return 400;
    }
    if (q.local) {                             // T324 D10: an application on the board: no network, no key
        return 0;
    }
    if (!uic_host_ok(q.host)) {
        return WEBNET_NAME;
    }
    if (!g_uic) {
        return 0;
    }
    const bool need = needs_token(q);
    if ((need || q.ws_upgrade || strcmp(q.method, "GET")) && uic_cross_site(q.origin, q.host, q.fetch_site)) {
        return 403;
    }
    if (!need) {
        return 0;
    }
    return uic_gate(g_uic, q.method, q.path, q.tok_q, q.tok_bearer, q.tok_x, q.peer);
}

// Asked again when the answer is made: a new access key may have taken the place of the one the request came with while it waited for the UI task, and the answer may show the new one (the
// row Access key of F8). No count of guesses here.
static bool still_in(const HttpReq &q)
{
    return q.local || !g_uic || !g_uic->port.file_load || !needs_token(q) || uic_token_ok(g_uic, q.tok_q) || uic_token_ok(g_uic, q.tok_bearer) || uic_token_ok(g_uic, q.tok_x);
}

bool webnet_authorized(const HttpReq &q) { return guard(q) == 0; }
int webnet_guard(const HttpReq &q) { const int g = guard(q); return g == WEBNET_NAME ? 403 : g; }

static int deny(char *out, int cap, int code)
{
    if (code == 400) {
        return respond_error(out, cap, 400, "That is not a path of the host.");
    }
    if (code == WEBNET_NAME) {
        return respond_error(out, cap, 403, "The host does not answer to this name, for your protection against pages of the internet that borrow its address. "
                                            "Open it by its address (http://192.168...), by a name without a dot or by a name ending in .local.");
    }
    static const char b401[] = "{\"error\":401,\"why\":\"This needs the access key of the board: host menu, F8, tab Network, row Access key. "
                               "Send it as Authorization: Bearer <key> or X-Trx-Token.\"}";
    static const char b429[] = "{\"error\":429,\"why\":\"Too many wrong access keys from this device. Wait 30 seconds, then try again.\"}";
    if (code == 503) {
        return respond_error(out, cap, 503, UIC_KEY_UNREAD_WHY);
    }
    if (code == 429) {
        return respond(out, cap, "429 Too Many Requests", "application/json", b429, sizeof(b429) - 1);
    }
    static const char b403[] = "{\"error\":403,\"why\":\"The request comes from another web page or site; the host answers only requests of its own page.\"}";
    return code == 403 ? respond(out, cap, "403 Forbidden", "application/json", b403, sizeof(b403) - 1)
                       : respond(out, cap, "401 Unauthorized", "application/json", b401, sizeof(b401) - 1);
}

// The routes of the UI service (uic_http), the socket's upgrade. -2: not ours.
static int serve_ui(const HttpReq &q, char *out, int cap, bool *ws)
{
    if (!g_uic || strncmp(q.path, "/v1/ui/", 7) != 0) {
        return -2;
    }
    if (!strcmp(q.path, "/v1/ui/ws")) {
        if (!q.ws_upgrade || strcmp(q.method, "GET")) {
            return respond_error(out, cap, 405);
        }
        char acc[32];
        ws_accept_key(q.ws_key, acc);
        int n = snprintf(out, cap, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
        if (n < 0 || n >= cap) {
            return -1;
        }
        *ws = true;
        return n;
    }
    if (cap <= BODY_AT + 1) {
        return -1;
    }
    int status = 200;
    int n = uic_http(g_uic, q.method, q.path, q.body, q.body_len, out + BODY_AT, cap - BODY_AT - 1, &status);
    if (n == -2) {
        return respond_error(out, cap, 404);
    }
    if (n < 0) {
        return -1;
    }
    const char *st = status == 200 ? "200 OK" : status == 202 ? "202 Accepted" : status == 400 ? "400 Bad Request" : status == 401 ? "401 Unauthorized" :
                     status == 403 ? "403 Forbidden" : status == 404 ? "404 Not Found" : status == 405 ? "405 Method Not Allowed" : status == 409 ? "409 Conflict" :
                     status == 503 ? "503 Service Unavailable" : status == 504 ? "504 Gateway Timeout" : "500 Internal Server Error";
    return finish(out, cap, st, "application/json", n, "");
}

static volatile uint32_t g_page_epoch[2], g_page_drop;          // the page, the terminal
static void (*g_crit_enter)();
static void (*g_crit_leave)();
// What ends the open pages: webnet_drop_pages, and a key that ended in the service by any way (its file exchanged or gone, the settings moved; T360 D17).
static uint32_t page_gen() { return g_page_drop + (g_uic ? g_uic->key_gen : 0); }
void webnet_set_crit(void (*enter)(), void (*leave)()) { g_crit_enter = enter; g_crit_leave = leave; }
// The generation of the drops that the request saw BEFORE its token was checked (webnet_serve), kept for the connection until its socket claims the page: a new access key that
// falls between the check and the claim is a later generation, so this socket is dropped at its first turn and does not survive with a key that is gone. The connection is told
// apart by the task that serves it (webnet_set_conn_id); a bench without tasks has one connection at a time.
static uint32_t (*g_conn_id)();
struct WsMark { uint32_t id, gen; bool used; };
static WsMark g_marks[8];
static unsigned g_mark_next;
void webnet_set_conn_id(uint32_t (*id)()) { g_conn_id = id; }
static void mark_put(uint32_t gen)
{
    const uint32_t id = g_conn_id ? g_conn_id() : 0;
    if (g_crit_enter) g_crit_enter();
    int at = -1;
    for (int i = 0; i < 8 && at < 0; i++) {
        if (g_marks[i].used && g_marks[i].id == id) at = i;
    }
    if (at < 0) at = (int)(g_mark_next++ % 8);
    g_marks[at].id = id;
    g_marks[at].gen = gen;
    g_marks[at].used = true;
    if (g_crit_leave) g_crit_leave();
}
static bool mark_take(uint32_t *gen)
{
    const uint32_t id = g_conn_id ? g_conn_id() : 0;
    bool found = false;
    if (g_crit_enter) g_crit_enter();
    for (int i = 0; i < 8 && !found; i++) {
        if (g_marks[i].used && g_marks[i].id == id) {
            *gen = g_marks[i].gen;
            g_marks[i].used = false;
            found = true;
        }
    }
    if (g_crit_leave) g_crit_leave();
    return found;
}
void webnet_page_claim(WebnetPage *p, bool terminal)
{
    uint32_t gen = 0;
    if (g_crit_enter) g_crit_enter();
    p->terminal = terminal;
    p->epoch = ++g_page_epoch[terminal];
    if (g_crit_leave) g_crit_leave();
    p->drop = mark_take(&gen) ? gen : page_gen();
    p->told = false;
}
int webnet_page_next(WebnetPage *p, char *out, int cap)
{
    if (p->told || p->epoch == g_page_epoch[p->terminal]) return 0;
    static const char m[] = "{\"t\":\"taken\"}";
    if (cap < (int)sizeof(m)) return 0;
    memcpy(out, m, sizeof(m) - 1);
    p->told = true;
    return (int)sizeof(m) - 1;
}
bool webnet_page_gone(const WebnetPage *p) { return p->told || p->drop != page_gen(); }
void webnet_drop_pages() { g_page_drop = g_page_drop + 1; }

UicClient *webnet_ui_open()
{
    if (!g_uic) return 0;
    UicClient *c = net_new<UicClient>();
    if (c) uic_client_open(g_uic, c);
    return c;
}
void webnet_ui_close(UicClient *c)
{
    if (c && g_uic) uic_client_close(g_uic, c);
    net_delete(c);
}
int webnet_ui_handle(UicClient *c, const char *msg, int n, char *out, int cap) { return uic_client_in(g_uic, c, msg, n, out, cap); }
int webnet_ui_next(UicClient *c, char *out, int cap) { return uic_client_next(g_uic, c, out, cap); }
bool webnet_ui_done(UicClient *c) { return c->closing; }

int webnet_serve_bad(const HttpReq &q, char *out, int cap)
{
    return respond_error(out, cap, q.bad_status ? q.bad_status : 400, q.bad_why);
}

// D19a for the T106 forms (POST /v1/menu/remove, /v1/answer; they need the token since T360 A): the question the remove form opened. Only that one is shown in the answer and only that one /v1/answer takes.
static char g_web_q[12];

// Under the service's lock: g_web_q is shared by the client tasks, the question's fields are the UI task's.
static void attach_question(WebSnapshot *s)
{
    s->q_id[0] = s->q_text[0] = 0;
    if (!g_uic) {
        return;
    }
    uic_hold(g_uic);
    if (g_web_q[0]) {
        if (g_uic->q_open && !strcmp(g_uic->q_id, g_web_q)) {
            snprintf(s->q_id, sizeof(s->q_id), "%s", g_web_q);
            snprintf(s->q_text, sizeof(s->q_text), "%s", g_uic->q.text);
        } else {
            g_web_q[0] = 0;                                   // answered, timed out or closed
        }
    }
    uic_release(g_uic);
}

// POST /v1/menu/remove and POST /v1/answer with the service up. 0: not these routes.
static int serve_gate(const HttpReq &q, View *v, char *out, int cap)
{
    if (!g_uic || strcmp(q.method, "POST")) {
        return 0;
    }
    const bool rm = !strcmp(q.path, "/v1/menu/remove"), an = !strcmp(q.path, "/v1/answer");
    if (!rm && !an) {
        return 0;
    }
    UicIntent in;
    memset(&in, 0, sizeof(in));
    char val[24], note[120];
    int status = 404;
    note[0] = 0;
    if (rm) {
        if (!web_form_field(q.body, "index", val, sizeof(val)) || atoi(val) < 0 || atoi(val) >= v->s.n || !val[0]) {
            return respond_error(out, cap, 400);
        }
        in.kind = UD_OP;                                      // another name for the operation menu.remove (T389 3.2)
        char id[16];
        webapi_make_id(atoi(val), v->s.path[atoi(val)], id);
        snprintf(in.item, sizeof(in.item), "menu.remove");
        snprintf(in.args, sizeof(in.args), "{\"entry\":\"%s\"}", id);
    } else {
        char qid[12], choice[8];
        if (!web_form_field(q.body, "q", qid, sizeof(qid)) || !web_form_field(q.body, "choice", choice, sizeof(choice)) || (strcmp(choice, "yes") && strcmp(choice, "no"))) {
            return respond_error(out, cap, 400);
        }
        uic_hold(g_uic);
        bool mine = g_web_q[0] && !strcmp(qid, g_web_q);
        uic_release(g_uic);
        if (!mine) {
            return respond_error(out, cap, 409);              // not the page's question (a flow's question is the API's, with its token)
        }
        in.kind = UD_ANSWER;
        snprintf(in.q, sizeof(in.q), "%s", qid);
        snprintf(in.choice, sizeof(in.choice), "%s", choice);
    }
    UicReply r;
    uic_submit(g_uic, in, &r);
    if (rm) {
        if (r.r == UR_ASKED) {
            uic_hold(g_uic);
            snprintf(g_web_q, sizeof(g_web_q), "%s", r.q);
            uic_release(g_uic);
            status = 202;
            snprintf(note, sizeof(note), "a question is open - nothing is removed before Yes (question %s)", r.q);
        } else {
            status = r.r == UR_GONE ? 404 : r.r == UR_BAD ? 400 : 409;
            snprintf(note, sizeof(note), "not asked: %s", r.why[0] ? r.why : uic_r_name(r.r));
        }
    } else {
        status = r.r == UR_TAKEN ? 200 : 409;
        snprintf(note, sizeof(note), r.r == UR_TAKEN ? "answered: %s" : "not answered: %s", r.r == UR_TAKEN ? in.choice : (r.why[0] ? r.why : uic_r_name(r.r)));
        if (r.r == UR_TAKEN) {
            uic_hold(g_uic);
            g_web_q[0] = 0;
            uic_release(g_uic);
        }
    }
    attach_question(&v->s);
    if (rm && r.r == UR_ASKED && !v->s.q_text[0]) {           // the question text is the service's own: read it now
        uic_hold(g_uic);
        snprintf(v->s.q_id, sizeof(v->s.q_id), "%s", g_web_q);
        snprintf(v->s.q_text, sizeof(v->s.q_text), "%s", g_uic->q.text);
        uic_release(g_uic);
    }
    const char *st = status == 200 ? "200 OK" : status == 202 ? "202 Accepted" : status == 400 ? "400 Bad Request" : status == 404 ? "404 Not Found" : "409 Conflict";
    return send_note(out, cap, st, v, note);
}

// GET /v1/web/...: the page's reads (webapi.h). The token was checked by guard().
static int serve_web(const HttpReq &q, const View *v, char *out, int cap)
{
    if (cap <= BODY_AT + 1) {
        return -1;
    }
    char *b = out + BODY_AT;
    int c = cap - BODY_AT - 1, st = 404, n;
    if (!strcmp(q.path, "/v1/web/icon")) {
        uint32_t tag = 0;
        if (c < 2048) {
            return -1;
        }
        const int ic = webapi_icon(&v->s, q.query, (uint8_t *)b, &tag);       // the bytes go where the body starts
        if (ic == 2048) {
            char etag[40], extra[96];
            snprintf(etag, sizeof(etag), "\"%08x\"", (unsigned)tag);
            snprintf(extra, sizeof(extra), "ETag: %s\r\nCache-Control: private, no-cache\r\n", etag);
            if (!strcmp(q.inm, etag)) {
                return finish(out, cap, "304 Not Modified", "application/octet-stream", 0, extra);
            }
            return finish(out, cap, "200 OK", "application/octet-stream", 2048, extra);
        }
        return respond_error(out, cap, ic == -2 ? 503 : 404);
    } else if (!strcmp(q.path, "/v1/web/fs/check")) {
        const char *why = "";
        int pc = webfile_precheck(q.query, 0, &why);                  // the upload's plan, asked before the body is sent
        if (pc) {
            return respond_error(out, cap, pc, why);
        }
        n = snprintf(b, c, "{\"ok\":true}");
        st = 200;
    } else {
        return respond_error(out, cap, 404, "This page is from another version of the host. Load it again.");
    }
    if (n < 0) {
        return -1;
    }
    const char *t = st == 200 ? "200 OK" : st == 400 ? "400 Bad Request" : st == 404 ? "404 Not Found" : st == 409 ? "409 Conflict" : "503 Service Unavailable";
    return finish(out, cap, t, "application/json", n, "Cache-Control: no-store\r\n");
}

// a=1&b=2 as the JSON object an intent carries
static bool form_args(const char *f, char *val, int vcap, char *out, int cap)
{
    int p = 0;
    bool ok = json_put(out, cap, &p, "{");
    for (const char *s = f; ok && *s;) {
        const char *amp = strchr(s, '&'), *eq = strchr(s, '=');
        const int n = amp ? (int)(amp - s) : (int)strlen(s);
        char key[JSON_KEY_MAX];
        if (eq && eq > s && eq - s < n && eq - s < JSON_KEY_MAX) {
            memcpy(key, s, eq - s);
            key[eq - s] = 0;
            ok = svc_qfield(s, key, val, vcap) && json_put(out, cap, &p, p > 1 ? "," : "") && json_put_string(out, cap, &p, key) && json_put(out, cap, &p, ":") &&
                 json_put_string(out, cap, &p, val);
        }
        s = amp ? amp + 1 : s + n;
    }
    return ok && json_put(out, cap, &p, "}");
}

// POST /v1/ops/<name>: the call as an intent, through the door of every client (hostdomain.cc do_op). The arguments: a JSON object or a form in the body, else the query.
static int call_op(const char *name, const char *a, char *out, int cap)
{
    struct Call { UicIntent in; UicReply r; char val[UIC_ARGS_MAX]; };
    Call *c = g_uic && strlen(name) <= UIC_ID_MAX ? net_new<Call>() : 0;
    int code = OPE_BUSY, status = 503;
    char *b = out + BODY_AT;
    const int bc = cap - BODY_AT - 1;
    int p = 0;
    const char *why = "The host is not ready for calls yet.";
    if (c) {
        memset(c, 0, sizeof(*c));
        c->in.kind = UD_OP;
        snprintf(c->in.item, sizeof(c->in.item), "%s", name);
        while (*a == ' ' || *a == '\r' || *a == '\n') a++;
        if (!ops_of(hostops_ctx())->find_op(name)) {
            code = OPE_NOT_FOUND;
            why = "There is no operation of that name. GET /v1/ops names them.";
        } else if (*a == '{' ? strlen(a) >= sizeof(c->in.args) : !form_args(a, c->val, sizeof(c->val), c->in.args, sizeof(c->in.args))) {
            code = OPE_ARG;
            why = "The arguments are too long.";
        } else {
            if (*a == '{') {
                snprintf(c->in.args, sizeof(c->in.args), "%s", a);
            }
            uic_submit(g_uic, c->in, &c->r);
            code = hostops_ope(c->r.r);
            why = c->r.r == UR_ASKED ? "A question is open. Nothing is done before its answer." : c->r.why;
        }
        status = c->r.r == UR_ASKED ? 202 : svc_http_status(code);
    }
    bool ok = json_put(b, bc, &p, "{\"code\":%d,\"msg\":", code) && json_put_string(b, bc, &p, why) && json_put(b, bc, &p, ",\"more\":false");
    if (ok && c && c->r.q[0]) {
        ok = json_put(b, bc, &p, ",\"q\":\"%s\"", c->r.q);
    }
    if (ok && c && c->r.job[0]) {
        ok = json_put(b, bc, &p, ",\"job\":\"%s\"", c->r.job);
    }
    ok = ok && json_put(b, bc, &p, "}");
    net_delete(c);
    return ok ? finish(out, cap, status_text(status), "application/json", p, "Cache-Control: no-store\r\n") : -1;
}

// GET /v1/info, /v1/ops, /v1/state, /v1/list and what is below them; POST /v1/ops/<name>
static int serve_api(const HttpReq &q, const View *v, char *out, int cap)
{
    if (cap <= BODY_AT + 1) {
        return -1;
    }
    const bool get = !strcmp(q.method, "GET");
    if (!strcmp(q.method, "POST") && !strncmp(q.path, "/v1/ops/", 8)) {
        return call_op(q.path + 8, q.body_len ? q.body : q.query, out, cap);
    }
    if (!get) {
        return respond_error(out, cap, 405);
    }
    char *b = out + BODY_AT;
    const int c = cap - BODY_AT - 1;
    int p = 0, st = 200;
    if (!strcmp(q.path, "/v1/info")) {
        const bool ok = json_put(b, c, &p, "{\"api\":2,\"app\":\"host\",\"version\":") && json_put_string(b, c, &p, v->s.app) && json_put(b, c, &p, ",\"host\":") &&
                        json_put_string(b, c, &p, v->s.host_ver) && json_put(b, c, &p, ",\"ops\":%d,\"state\":%d}", ops_of(hostops_ctx())->nops(), ops_of(hostops_ctx())->nstates());
        p = ok ? p : -1;
    } else if (!strcmp(q.path, "/v1/ops")) {
        p = svc_ops_page(hostops_ctx(), svc_from(q.query), b, c);
    } else if (!strcmp(q.path, "/v1/state")) {
        p = svc_states_page(hostops_ctx(), svc_from(q.query), b, c);
    } else if (!strncmp(q.path, "/v1/ops/", 8)) {
        const OpDef *d = ops_of(hostops_ctx())->find_op(q.path + 8);
        if (!d) {
            p = svc_list_fail(b, c, &st, 404, "There is no operation of that name. GET /v1/ops names them.");
        } else if (!svc_put_op(hostops_ctx(), b, c, &p, *d)) {
            p = -1;
        }
    } else if (!strncmp(q.path, "/v1/state/", 10)) {
        const StateDef *d = ops_of(hostops_ctx())->find_state(q.path + 10);
        if (!d) {
            p = svc_list_fail(b, c, &st, 404, "There is no state of that name. GET /v1/state names them.");
        } else if (!svc_put_state(hostops_ctx(), b, c, &p, *d)) {
            p = -1;
        }
    } else {
        p = svc_list(hostops_ctx(), q.path[8] ? q.path + 9 : "", q.query, b, c, &st);
    }
    return p < 0 ? -1 : finish(out, cap, status_text(st), "application/json", p, "Cache-Control: no-store\r\n");
}

static int serve_with(const HttpReq &q, View *v, char *out, int cap, bool *ws)
{
    if (api_route(q.path)) {
        web_request_snap = &v->s;
        const int r = serve_api(q, v, out, cap);
        web_request_snap = 0;
        return r;
    }
    if (g_uic && !strcmp(q.method, "POST") && !strcmp(q.path, "/v1/powercycle")) {      // T389 3.2: it asks first, as the board does
        return call_op("board.power_cycle", "", out, cap);
    }
    attach_question(&v->s);
    {
        int r = serve_gate(q, v, out, cap);
        if (r) {
            return r;
        }
    }
    if (!strcmp(q.method, "GET")) {
        WebGet route = web_get_route(q.path);
        if (route == WEBGET_STATUS) {
            if (cap <= BODY_AT) {
                return -1;
            }
            int n = web_json(&v->s, v->note, out + BODY_AT, cap - BODY_AT);
            return finish(out, cap, "200 OK", "application/json", n, "");
        }
        if (route == WEBGET_REPORT) {
            return send_report(out, cap, v);
        }
        if (q.ws_upgrade && !strcmp(q.path, "/v1/ws")) {
            char acc[32];
            ws_accept_key(q.ws_key, acc);
            int n = snprintf(out, cap, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
            if (n < 0 || n >= cap) {
                return -1;
            }
            *ws = true;
            return n;
        }
        if (!strncmp(q.path, "/v1/web/", 8)) {
            return serve_web(q, v, out, cap);
        }
        if (!strncmp(q.path, "/v1/", 4)) {
            return respond_error(out, cap, 405);
        }
        int f = serve_static(q.path, out, cap);        // every other path is the page: a phone types no routes
        return f == -3 ? respond_error(out, cap, 404) : f;
    }
    if (!strcmp(q.method, "PUT") && !strcmp(q.path, "/v1/web/fs/file")) {           // T360 B: the upload is in the sink, complete; an empty file never reached it
        const char *path = "", *why = "";
        uint64_t size = 0;
        char made[220];
        if (!webfile_upload_result(q, &path, &size)) {
            int st = webfile_put_empty(q, 0, &why, made, sizeof(made));
            if (st) {
                return respond_error(out, cap, st, why);
            }
            path = made;
        }
        if (cap <= BODY_AT + 1) {
            return -1;
        }
        int p = 0;
        char *b = out + BODY_AT;
        char szs[24];
        webapi_u64(szs, size);                                                          // the board's printf has no %llu
        if (!(json_put(b, cap - BODY_AT - 1, &p, "{\"ok\":true,\"size\":%s,\"path\":", szs) && json_put_string(b, cap - BODY_AT - 1, &p, path) &&
              json_put(b, cap - BODY_AT - 1, &p, "}"))) {
            return -1;
        }
        return finish(out, cap, "201 Created", "application/json", p, "Cache-Control: no-store\r\n");
    }
    if (!strcmp(q.method, "POST")) {
        WebCmd c;
        int status = 404;
        if (web_parse(q.path, q.query, q.body, &c, &v->s, &status)) {
            if (!web_post(&c)) {
                return respond_error(out, cap, 409);   // the UI task has not taken the last command yet
            }
            return send_note(out, cap, "200 OK", v, "accepted - the menu applies it in a moment");
        }
        if (status == 400 && web_parse_why()[0]) {
            char msg[160];
            int n = snprintf(msg, sizeof(msg), "{\"error\":400,\"reason\":\"%s\"}\n", web_parse_why());
            return respond(out, cap, "400 Bad Request", "application/json", msg, n);
        }
        return respond_error(out, cap, status);
    }
    return respond_error(out, cap, 404);
}

static int serve_in(const HttpReq &q, char *out, int cap, bool *ws)
{
    const uint32_t drops = page_gen();                  // before the token is looked at (see mark_put)
    {
        int g = guard(q);
        if (g) {
            return deny(out, cap, g);
        }
    }
    {
        int r = serve_ui(q, out, cap, ws);               // the service's routes need no snapshot copy of the T106 page
        if (r >= 0 && ws && *ws) {
            mark_put(drops);
        }
        if (r != -2) {
            return r;
        }
    }
    View *v = net_new<View>();          // too big for a task's stack; null (no memory) answers 503
    if (!v) {
        return respond_error(out, cap, 503);
    }
    web_copy(&v->s, v->note, sizeof(v->note));
    int r = serve_with(q, v, out, cap, ws);
    net_delete(v);
    return r;
}

// T324 D10: the requests of an application come on its own task, the network's on the transport's: one at a time (web_request_snap, the page's question)
static void (*g_lock_take)(), (*g_lock_give)();
void webnet_set_lock(void (*take)(), void (*give)()) { g_lock_take = take; g_lock_give = give; }

int webnet_serve(const HttpReq &q, char *out, int cap, bool *ws)
{
    if (g_lock_take) {
        g_lock_take();
    }
    int r = serve_in(q, out, cap, ws);
    if (r > 0 && !(ws && *ws) && strncmp(out, "HTTP/1.1 4", 10) && strncmp(out, "HTTP/1.1 5", 10) && !still_in(q)) {       // a refusal stays what it is
        r = deny(out, cap, 401);                         // a key that ended meanwhile is refused now
    }
    if (g_lock_give) {
        g_lock_give();
    }
    return r;
}

static int local_serve(void *, const HttpReq &q, char *out, int cap)
{
    bool ws = false;
    return webnet_serve(q, out, cap, &ws);
}

LocalSvc *webnet_local_svc()
{
    static const LocalPort port = { 0, local_serve, webnet_serve_bad, webnet_service,
                                    HOST_REPORT_OUT_MAX > WEB_PAGE_MAX ? HOST_REPORT_OUT_MAX : WEB_PAGE_MAX };      // out_max as webui.cc's
    static LocalSvc svc(port);
    return &svc;
}

// ---- WebSocket: JSON-RPC 2.0, the one method `hello` (the service layer plugs in behind it) -------------------------------------
void webnet_ws_open(WebnetWs *w)
{
    w->hello_sent = false;
    View *v = net_new<View>();
    memset(w->app, 0, sizeof(w->app));
    memset(w->build, 0, sizeof(w->build));
    memset(w->host_ver, 0, sizeof(w->host_ver));
    if (v) {
        web_copy(&v->s, v->note, sizeof(v->note));
        snprintf(w->app, sizeof(w->app), "%s", v->s.app);
        snprintf(w->build, sizeof(w->build), "%s", v->s.app_date);
        snprintf(w->host_ver, sizeof(w->host_ver), "%s", v->s.host_ver);
        net_delete(v);
    }
}

static int put_hello(const WebnetWs *w, char *out, int cap, const char *id)
{
    int p = 0;
    bool ok = id ? json_put(out, cap, &p, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":", id)
                 : json_put(out, cap, &p, "{\"jsonrpc\":\"2.0\",\"method\":\"hello\",\"params\":");
    ok = ok && json_put(out, cap, &p, "{\"role\":\"host\",\"transport\":1,\"auth\":\"none\",\"app\":") && json_put_string(out, cap, &p, w->app);
    ok = ok && json_put(out, cap, &p, ",\"build\":") && json_put_string(out, cap, &p, w->build);
    ok = ok && json_put(out, cap, &p, ",\"host_version\":") && json_put_string(out, cap, &p, w->host_ver);
    ok = ok && json_put(out, cap, &p, "}}");
    return ok ? p : -1;
}

int webnet_ws_next(WebnetWs *w, char *out, int cap)
{
    if (w->hello_sent) {
        return 0;
    }
    w->hello_sent = true;
    int n = put_hello(w, out, cap, 0);
    return n < 0 ? 0 : n;
}

int webnet_ws_handle(WebnetWs *w, const char *msg, int n, char *out, int cap)
{
    JsonRpcReq r;
    int code = 0;
    char why[64];
    int p = 0;
    if (json_parse_rpc(msg, n, &r, &code, why, sizeof(why)) < 0) {
        return json_put(out, cap, &p, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":%d,\"message\":", code) && json_put_string(out, cap, &p, why) &&
               json_put(out, cap, &p, "}}") ? p : -1;
    }
    if (!r.has_id) {
        return 0;
    }
    if (!strcmp(r.method, "hello")) {
        return put_hello(w, out, cap, r.id);
    }
    return json_put(out, cap, &p, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32601,\"message\":\"No such method\"}}", r.id) ? p : -1;
}
