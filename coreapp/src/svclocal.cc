#include "svclocal.h"
#include "netalloc.h"
#include "uic.h"
#include <stdio.h>
#include <string.h>

// A JSON string from its opening quote: its text into name (as far as it fits, \u of ASCII decoded); returns the byte behind the closing quote.
static char *json_string(char *s, char *name, int cap)
{
    int n = 0;
    for (s++; *s && *s != '"'; s++) {
        int c = (unsigned char)*s;
        if (c == '\\' && s[1]) {
            c = (unsigned char)*++s;
            unsigned u = 0;
            if (c == 'u' && sscanf(s + 1, "%4x", &u) == 1 && strlen(s + 1) >= 4) {
                c = u < 128 ? (int)u : 1;
                s += 4;
            }
        }
        if (n < cap - 1) {
            name[n++] = (char)c;
        }
    }
    name[n] = 0;
    return *s ? s + 1 : s;
}

void svclocal_no_yes(char *text)
{
    char *s = text;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    char name[8];
    if (*s == '{') {
        while (*s) {
            if (*s != '"') {
                s++;
                continue;
            }
            s = json_string(s, name, sizeof(name));
            char *v = s;
            while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
            if (*v != ':' || strcmp(name, "yes")) {
                continue;
            }
            for (v++; *v == ' ' || *v == '\t' || *v == '\r' || *v == '\n'; v++) { }
            char *end = v;
            if (*v == '"') {
                char skip[1];
                end = json_string(v, skip, sizeof(skip));
            } else {
                while (*end && !strchr(",}] \t\r\n{[", *end)) end++;
            }
            if (end > v) {                                     // an object or a list is no yes and stays
                *v = '0';
                memset(v + 1, ' ', (size_t)(end - v - 1));
            }
            s = end;
        }
        return;
    }
    for (s = text; *s;) {                                      // a form or a query
        char *amp = strchr(s, '&'), *end = amp ? amp : s + strlen(s);
        char *eq = (char *)memchr(s, '=', (size_t)(end - s));
        if (eq && http_unescape(s, (int)(eq - s), name, sizeof(name), true) && !strcmp(name, "yes")) {
            memset(eq + 1, '0', (size_t)(end - eq - 1));
        }
        s = amp ? amp + 1 : end;
    }
}

// What could answer a question, asked already or about to be: the page's two buttons, the keys REST holds down, and every intent of the UI service that presses, types or moves the
// cursor. Of the intents an operation is left (the service refuses it while a question is open), and the cancel of a job while none is.
static bool presses(const HttpReq &q, UicService *s)
{
    if (!strcmp(q.method, "GET")) {
        return false;
    }
    if (!strncmp(q.path, "/v1/answer", 10) || !strncmp(q.path, "/v1/machine:input", 17)) {
        return true;
    }
    if (!s || strncmp(q.path, "/v1/ui/intent", 13)) {
        return false;
    }
    UicIntent *in = net_new<UicIntent>();
    bool r = true;
    if (in && uic_intent_parse(q.body, q.body_len, in)) {      // what the service's route reads (uic_net.cc)
        if (in->kind == UD_OP) {
            r = false;
        } else if (in->kind == UD_CANCEL) {
            uic_hold(s);
            r = s->q_open;                                      // cancelling a job that asks is its "no"
            uic_release(s);
        }
    }
    net_delete(in);
    return r;
}

int LocalSvc::request(const char *method, const char *address, const char *body, char *out, int cap, int *status)
{
    if (status) {
        *status = 0;
    }
    if (!method || !address || !out || cap <= 0 || address[0] != '/' || strpbrk(address, " \r\n") || strlen(method) >= sizeof(((HttpReq *)0)->method) || strpbrk(method, " \r\n")) {
        return SVCL_E_ARG;
    }
    out[0] = 0;
    UicService *s = port_.service();
    if (s && s->port.on_ui_task && s->port.on_ui_task(s->port.user)) {
        return SVCL_E_TASK;                                    // an intent waits for that task
    }
    HttpReq *q = net_new<HttpReq>();
    char *resp = (char *)NET_ALLOC((size_t)port_.out_max);
    int r = SVCL_E_MEM;
    if (q && resp) {
        const int bl = body ? (int)strlen(body) : 0;
        const char *b = body ? body : "";
        while (*b == ' ' || *b == '\r' || *b == '\n') b++;
        http_init(q);
        const int hn = snprintf(resp, (size_t)port_.out_max, "%s %s HTTP/1.1\r\nContent-Length: %d\r\nContent-Type: %s\r\n\r\n", method, address, bl,
                                *b == '{' ? "application/json" : "application/x-www-form-urlencoded");
        http_feed(q, resp, hn);
        if (bl && q->state == HS_BODY) {
            http_feed(q, body, bl);
        }
        q->local = true;
        int n;
        bool refused = false;
        if (q->state != HS_READY) {
            n = port_.serve_bad(*q, resp, port_.out_max);
        } else {
            svclocal_no_yes(q->query);
            svclocal_no_yes(q->body);
            refused = presses(*q, s);
            n = refused ? 0 : port_.serve(port_.user, *q, resp, port_.out_max);
        }
        int code = 0;
        const char *at = 0;
        if (refused) {
            code = 403;
            at = "{\"code\":-3,\"msg\":\"Not from the board itself: no keys and no answers; a question is answered at the board.\",\"more\":false}";
            n = (int)strlen(at);
        } else if (n > 0 && sscanf(resp, "HTTP/1.1 %d", &code) == 1) {
            for (int i = 0; i + 4 <= n; i++) {
                if (!memcmp(resp + i, "\r\n\r\n", 4)) {
                    at = resp + i + 4;
                    n -= i + 4;
                    break;
                }
            }
        }
        r = !at || n >= cap ? SVCL_E_FIT : n;
        if (r >= 0) {
            memcpy(out, at, (size_t)r);
            out[r] = 0;
        }
        if (status) {
            *status = code;
        }
    }
    free(resp);
    if (q) {
        http_release(q);
    }
    net_delete(q);
    return r;
}

void LocalSvc::close()
{
    if (client_) {
        uic_client_close(port_.service(), client_);
        net_delete(client_);
        client_ = 0;
    }
}

int LocalSvc::event(int owner, char *out, int cap)
{
    UicService *s = port_.service();
    if (!s) {
        return SVCL_E_NOSERVICE;
    }
    if (!out || cap < UIC_EV_MAX + 112) {
        return SVCL_E_ARG;
    }
    if (client_ && (owner != owner_ || client_->closing)) {   // another image, or it was told `resync`: from the start
        close();
    }
    if (!client_) {
        client_ = net_new<UicClient>();
        if (!client_) {
            return SVCL_E_MEM;
        }
        uic_client_open(s, client_);
        client_->snap_on = false;                              // the snapshot is read with request("GET", "/v1/ui/state", ...)
        owner_ = owner;
    }
    out[0] = 0;
    return uic_client_next(s, client_, out, cap);
}

void LocalSvc::drop(int owner)
{
    if (owner == owner_) {
        close();
    }
}
