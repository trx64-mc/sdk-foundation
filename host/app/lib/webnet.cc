#include "webnet.h"
#include "webui.h"
#include "webpkg.h"
#include "webapi.h"
#include "webfile.h"
#include "hostreport_live.h"
#include "svcjson.h"
#include "wsproto.h"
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
           code == 507 ? "507 Insufficient Storage" : code == 201 ? "201 Created" : "404 Not Found";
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

// T360 A (T200 P1): which requests need the token. Everything that is not a plain read of the page or of the open facts: every method but GET under /v1/, the log, the web API's reads
// (they list files) and the service's routes but hello and grant. The page, its files (/w/) and /v1/status are open reads as before.
static bool needs_token(const HttpReq &q)
{
    const bool get = !strcmp(q.method, "GET");
    if (!strncmp(q.path, "/v1/ui/", 7)) {
        return !uic_route_public(q.method, q.path);
    }
    if (!strcmp(q.path, "/v1/report") || !strncmp(q.path, "/v1/web/", 8)) {
        return true;
    }
    return !get && !strncmp(q.path, "/v1/", 4);
}

// The browser's own words: Origin names the page that sent the request, Host the address it was sent to. A request made by a page of another origin (a cross-site form, a fetch,
// a WebSocket from another site) is refused whatever it carries; a script or a tool sends neither header and passes. The host sends no Access-Control header, so no other
// page can read an answer either.
static bool cross_site(const HttpReq &q)
{
    if (!strcasecmp(q.fetch_site, "cross-site")) {
        return true;
    }
    if (!q.origin[0]) {
        return false;
    }
    const char *o = strstr(q.origin, "://");
    o = o ? o + 3 : q.origin;
    return !q.host[0] || strcasecmp(o, q.host) != 0;
}

// The name the browser used for this board. A page of the internet can point a name of its own at the board's address (DNS rebinding); its requests then look like the board's own page,
// Origin and Host alike. So the host answers only to names nobody outside can make: an IPv4 address, a name without a dot (localhost, the board's name in a LAN), and names that end in a
// top level that the public DNS does not have (.local, .lan, .home, .internal, .home.arpa) or, for .fritz.box, that the maker of the router owns. A name of the person's own
// domain is refused: the address works. No Host at all is a script (every browser sends one).
bool webnet_host_ok(const char *host)
{
    if (!host[0]) {
        return true;
    }
    char h[64];
    size_t n = strlen(host);
    if (n >= sizeof(h) - 1) {
        return false;                                    // HttpReq keeps 63 characters: a longer name was cut and its end is not known
    }
    memcpy(h, host, n + 1);
    char *colon = strrchr(h, ':');
    if (colon && strspn(colon + 1, "0123456789") == strlen(colon + 1)) {
        *colon = 0;
    }
    n = strlen(h);
    if (n && h[n - 1] == '.') {
        h[--n] = 0;
    }
    if (!n || strspn(h, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._") != n) {
        return false;
    }
    if (!strchr(h, '.')) {
        return true;
    }
    int parts = 0;
    const char *p = h;
    for (; parts < 4; parts++) {                         // four numbers up to 255
        const size_t d = strspn(p, "0123456789");
        if (d < 1 || d > 3 || atoi(p) > 255) {
            break;
        }
        p += d;
        if (*p != '.') {
            parts++;
            break;
        }
        p++;
    }
    if (parts == 4 && !*p) {
        return true;
    }
    static const char *const local[] = { ".local", ".lan", ".home", ".internal", ".home.arpa", ".fritz.box" };
    for (const char *l : local) {
        const size_t k = strlen(l);
        if ((n > k && !strcasecmp(h + n - k, l)) || !strcasecmp(h, l + 1)) {
            return true;
        }
    }
    return false;
}

// 0: go on; 400: a path that is none; 401: no valid token; 403: another site; WEBNET_NAME: a name that is not the board's. The path is judged as it is served: percent-decoded, alone.
// A '?' or '#' that was sent as %3F or %23 is no path of the host: a route would be told apart from the text behind it in another way than here. The token is the header's or `t=` as before; a form of another site is stopped by the cross-site check, not by where the token is.
#define WEBNET_NAME 4031
static int guard(const HttpReq &q)
{
    if (strpbrk(q.path, "?#")) {
        return 400;
    }
    if (!webnet_host_ok(q.host)) {
        return WEBNET_NAME;
    }
    if (!g_uic) {
        return 0;
    }
    const bool grant = !strcmp(q.method, "POST") && !strcmp(q.path, "/v1/ui/grant");
    const bool need = needs_token(q);
    if ((need || grant || q.ws_upgrade) && cross_site(q)) {
        return 403;
    }
    if (!need) {
        return 0;
    }
    return uic_gate(g_uic, q.method, q.path, q.tok_q, q.tok_bearer, q.tok_x) == 0 ? 0 : 401;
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
    static const char b401[] = "{\"error\":401,\"why\":\"This route needs the access token. Ask for it with POST /v1/ui/grant and a secret of your own (8 to 32 letters or digits): "
                               "the board shows a question with a four digit code, a yes there hands the token out. Then send it as Authorization: Bearer <token> or X-Trx-Token.\"}";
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
    int n = uic_http(g_uic, q.method, q.path, q.body, q.body_len, out + BODY_AT, cap - BODY_AT - 1, &status, q.peer);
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

static volatile uint32_t g_page_epoch, g_page_drop;
static void (*g_crit_enter)();
static void (*g_crit_leave)();
void webnet_set_crit(void (*enter)(), void (*leave)()) { g_crit_enter = enter; g_crit_leave = leave; }
// The generation of the drops that the request saw BEFORE its token was checked (webnet_serve), kept for the connection until its socket claims the page: a "Remove all web access" that
// falls between the check and the claim is a later generation, so this socket is dropped at its first turn and does not survive with a token that is gone. The connection is told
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
void webnet_page_claim(WebnetPage *p)
{
    uint32_t gen = 0;
    if (g_crit_enter) g_crit_enter();
    p->epoch = ++g_page_epoch;
    if (g_crit_leave) g_crit_leave();
    p->drop = mark_take(&gen) ? gen : g_page_drop;
    p->told = false;
}
int webnet_page_next(WebnetPage *p, char *out, int cap)
{
    if (p->told || p->epoch == g_page_epoch) return 0;
    static const char m[] = "{\"t\":\"taken\"}";
    if (cap < (int)sizeof(m)) return 0;
    memcpy(out, m, sizeof(m) - 1);
    p->told = true;
    return (int)sizeof(m) - 1;
}
bool webnet_page_gone(const WebnetPage *p) { return p->told || p->drop != g_page_drop; }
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
        in.kind = UD_OP;
        snprintf(in.item, sizeof(in.item), "entry.remove");
        snprintf(in.target, sizeof(in.target), "#%d", atoi(val));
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
    if (!strcmp(q.path, "/v1/web/menu")) {
        n = webapi_menu(&v->s, b, c, &st);
    } else if (!strcmp(q.path, "/v1/web/fs/volumes")) {
        n = webapi_volumes(b, c, &st);
    } else if (!strcmp(q.path, "/v1/web/fs/list")) {
        n = webapi_list(q.query, b, c, &st);
    } else if (!strcmp(q.path, "/v1/web/registry") || !strcmp(q.path, "/v1/web/roms") || !strcmp(q.path, "/v1/web/settings")) {
        n = webapi_model(&v->s, !strcmp(q.path, "/v1/web/registry") ? 1 : !strcmp(q.path, "/v1/web/roms") ? 2 : 3, q.query, b, c, &st);
    } else if (!strcmp(q.path, "/v1/web/icon")) {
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
        return respond_error(out, cap, 404);
    }
    if (n < 0) {
        return -1;
    }
    const char *t = st == 200 ? "200 OK" : st == 400 ? "400 Bad Request" : st == 404 ? "404 Not Found" : st == 409 ? "409 Conflict" : "503 Service Unavailable";
    return finish(out, cap, t, "application/json", n, "Cache-Control: no-store\r\n");
}

static int serve_with(const HttpReq &q, View *v, char *out, int cap, bool *ws)
{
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

int webnet_serve(const HttpReq &q, char *out, int cap, bool *ws)
{
    const uint32_t drops = g_page_drop;                  // before the token is looked at (see mark_put)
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
