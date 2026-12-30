#include "httpreq.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- HTTP parsing ----------------------------------------------------------------------------------------------------------------
void http_init(HttpReq *q)
{
    memset(q, 0, sizeof(*q));
    q->state = HS_HEAD;
}

static int hexv(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Percent decoding (and '+' as a space when `plus`), into out[0..max). False when it does not fit or an escape is bad.
bool http_unescape(const char *s, int n, char *out, int max, bool plus)
{
    int o = 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '%') {
            if (i + 2 >= n) {
                return false;
            }
            int h = hexv(s[i + 1]), l = hexv(s[i + 2]);
            if (h < 0 || l < 0) {
                return false;
            }
            c = (char)(h * 16 + l);
            i += 2;
        } else if (c == '+' && plus) {
            c = ' ';
        }
        if (o >= max - 1) {
            return false;
        }
        out[o++] = c;
    }
    out[o] = 0;
    return true;
}

static bool ieq_prefix(const char *line, const char *name)
{
    size_t l = strlen(name);
    return !strncasecmp(line, name, l) && line[l] == ':';
}

static void bad(HttpReq *q, int status, const char *why = 0)
{
    q->state = HS_BAD;
    q->bad_status = status;
    q->bad_why = why;
}

// The file name of a Content-Disposition value ('form-data; name="f"; filename="game.prg"'), as trx64g takes it (fork attachment_writer.h): leading dots and slashes
// dropped, at most HTTP_NAME_MAX - 1 characters. Only a parameter of that name counts: "filename=" at the start or after ';', ' ' or a tab (not "xfilename=").
static void disposition_name(const char *v, char *out, int max)
{
    out[0] = 0;
    const char *f = strstr(v, "filename=");
    while (f && f > v && f[-1] != ';' && f[-1] != ' ' && f[-1] != '\t') {
        f = strstr(f + 9, "filename=");
    }
    if (!f) {
        return;
    }
    f += 9;
    bool quoted = *f == '"';
    f += quoted;
    while (*f == '.' || *f == '/' || *f == '\\') f++;
    int o = 0;
    while (*f && o < max - 1 && (quoted ? *f != '"' : (*f != ';' && *f != ' '))) {
        out[o++] = *f++;
    }
    out[o] = 0;
}

// T192.1: `t=<token>` is the gate's, not an argument of an operation: it is cut out of the query and kept apart.
static void cut_token_param(HttpReq *q)
{
    char rest[HTTP_QUERY_MAX];
    int o = 0;
    const char *s = q->query;
    while (*s) {
        const char *amp = strchr(s, '&');
        int len = amp ? (int)(amp - s) : (int)strlen(s);
        if (len >= 2 && s[0] == 't' && s[1] == '=') {
            int l = len - 2 < (int)sizeof(q->tok_q) - 1 ? len - 2 : (int)sizeof(q->tok_q) - 1;
            memcpy(q->tok_q, s + 2, l);
            q->tok_q[l] = 0;
        } else {
            if (o && o < (int)sizeof(rest) - 1) rest[o++] = '&';
            for (int i = 0; i < len && o < (int)sizeof(rest) - 1; i++) rest[o++] = s[i];
        }
        s = amp ? amp + 1 : s + len;
    }
    rest[o] = 0;
    memcpy(q->query, rest, o + 1);
}

static void parse_head(HttpReq *q)
{
    char *line = q->head;
    char *eol = strstr(line, "\r\n");
    if (!eol) {
        bad(q, 400);
        return;
    }
    *eol = 0;
    // request line: METHOD SP target SP HTTP/1.x
    char *sp1 = strchr(line, ' ');
    char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : 0;
    if (!sp1 || !sp2 || strncmp(sp2 + 1, "HTTP/1.", 7) != 0 || sp1 - line >= (int)sizeof(q->method)) {
        bad(q, 400);
        return;
    }
    memcpy(q->method, line, sp1 - line);
    q->method[sp1 - line] = 0;
    char *target = sp1 + 1;
    *sp2 = 0;
    char *qm = strchr(target, '?');
    int plen = (int)(qm ? qm - target : (int)strlen(target));
    if (!http_unescape(target, plen, q->path, sizeof(q->path), false) || q->path[0] != '/') {
        bad(q, 400);
        return;
    }
    if (qm) {
        if (strlen(qm + 1) >= sizeof(q->query)) {
            bad(q, 414);
            return;
        }
        strcpy(q->query, qm + 1);
        cut_token_param(q);
    }
    bool upgrade = false, conn_upgrade = false;
    char *p = eol + 2;
    while (*p) {
        char *e = strstr(p, "\r\n");
        if (!e) {
            break;
        }
        *e = 0;
        if (ieq_prefix(p, "Content-Length")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            char *end;
            long n = strtol(v, &end, 10);
            if (*end || n < 0 || n > 0x7FFFFFFFL) {
                bad(q, 400);
                return;
            }
            q->content_length = (int)n;                            // the plan decides what is too long (T268 B1)
        } else if (ieq_prefix(p, "Content-Type")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->ctype, sizeof(q->ctype), "%s", v);
        } else if (ieq_prefix(p, "Content-Disposition")) {
            disposition_name(strchr(p, ':') + 1, q->cd_name, sizeof(q->cd_name));
        } else if (ieq_prefix(p, "Authorization")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            if (!strncasecmp(v, "Bearer ", 7)) {
                v += 7;
                while (*v == ' ') v++;
                snprintf(q->tok_bearer, sizeof(q->tok_bearer), "%s", v);
            }
        } else if (ieq_prefix(p, "X-Trx-Token")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->tok_x, sizeof(q->tok_x), "%s", v);
        } else if (ieq_prefix(p, "If-None-Match")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->inm, sizeof(q->inm), "%s", v);
        } else if (ieq_prefix(p, "Origin")) {                       // T360 A: the browser's own words about who sent the request
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->origin, sizeof(q->origin), "%s", v);
        } else if (ieq_prefix(p, "Host")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->host, sizeof(q->host), "%s", v);
        } else if (ieq_prefix(p, "Sec-Fetch-Site")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->fetch_site, sizeof(q->fetch_site), "%s", v);
        } else if (ieq_prefix(p, "X-Password")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            snprintf(q->password, sizeof(q->password), "%s", v);
        } else if (ieq_prefix(p, "Transfer-Encoding")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            if (strcasecmp(v, "chunked")) {
                bad(q, 501, "Only the transfer encoding chunked is read");
                return;
            }
            q->chunked = true;
        } else if (ieq_prefix(p, "Upgrade")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            upgrade = !strcasecmp(v, "websocket");
        } else if (ieq_prefix(p, "Connection")) {
            conn_upgrade = false;                                  // "Connection: keep-alive, Upgrade": a token of the list, in any case
            for (const char *w = p; *w; w++) {
                conn_upgrade |= !strncasecmp(w, "upgrade", 7);
            }
        } else if (ieq_prefix(p, "Sec-WebSocket-Key")) {
            char *v = strchr(p, ':') + 1;
            while (*v == ' ') v++;
            if (strlen(v) >= sizeof(q->ws_key)) {
                bad(q, 400);
                return;
            }
            strcpy(q->ws_key, v);
        }
        p = e + 2;
    }
    q->ws_upgrade = upgrade && conn_upgrade && q->ws_key[0];
    q->state = q->content_length || q->chunked ? HS_BODY : HS_READY;
}

// ---- the body (T268 B1) ----------------------------------------------------------------------------------------------------------------
enum { CK_SIZE = 1, CK_EXT, CK_SIZE_LF, CK_DATA, CK_DATA_CR, CK_DATA_LF, CK_TRAILER, CK_TRAILER_LINE, CK_TRAILER_LF, CK_DONE };
enum { MP_DATA = 1, MP_AFTER, MP_AFTER_DASH, MP_AFTER_LF, MP_HEAD, MP_END };

static void sink_fail(HttpReq *q, int st, const char *why)
{
    if (q->sink && !q->dec.aborted) {
        q->sink->abort();
        q->dec.aborted = true;
    }
    bad(q, st, why);
}

static const char *sink_why(const HttpReq *q, int st)
{
    if (q->sink && q->sink->why()) {
        return q->sink->why();
    }
    return st == 413 ? "The body is longer than this route takes" : st == 507 ? "The upload could not be written" : "The upload was refused";
}

// Decoded bytes of the body that are the file (or the whole body when it is not multipart).
static void put(HttpReq *q, const char *d, int n)
{
    if (n <= 0 || q->state != HS_BODY) {
        return;
    }
    if (q->sink) {
        int st = q->sink->write(d, n);
        if (st) {
            sink_fail(q, st, sink_why(q, st));
        }
        return;
    }
    if (q->body_len + n > HTTP_BODY_MAX) {
        bad(q, 413, "The body is longer than this route takes");
        return;
    }
    memcpy(q->body + q->body_len, d, n);
    q->body_len += n;
    q->body[q->body_len] = 0;
}

// A part begins (its head is read): the first one is the file (trx64g takes the file of the first part, fork route_runners.cc get_filename(0)); the others are dropped.
static void mp_part_begins(HttpReq *q)
{
    HttpBodyDec &b = q->dec;
    b.mp_part++;
    if (b.mp_part == 0 && q->sink) {
        int st = q->sink->open(b.mp_name);
        if (st) {
            sink_fail(q, st, sink_why(q, st));
        }
    }
}

// multipart/form-data, one byte at a time between the parts' data runs (which go out in pieces). The delimiter is "\r\n--" + boundary; the body is read as if a "\r\n"
// stood in front of it, so the first boundary needs none. A partly matched delimiter is not kept: it is the delimiter's own prefix and is written out from there.
static void mp_feed(HttpReq *q, const char *d, int n)
{
    HttpBodyDec &b = q->dec;
    char out[256];
    int o = 0;
    for (int i = 0; i < n && q->state == HS_BODY; i++) {
        char c = d[i];
        switch (b.mp) {
        case MP_DATA:
            if (c == b.mp_delim[b.mp_m]) {
                if (++b.mp_m == b.mp_dlen) {
                    if (b.mp_part == 0) {
                        put(q, out, o);
                    }
                    o = 0;
                    b.mp_m = 0;
                    b.mp = MP_AFTER;
                }
                break;
            }
            for (int k = 0; k < b.mp_m; k++) {                     // the matched part was data after all
                if (o == (int)sizeof(out)) {
                    if (b.mp_part == 0) put(q, out, o);
                    o = 0;
                }
                out[o++] = b.mp_delim[k];
            }
            b.mp_m = 0;
            if (c == b.mp_delim[0]) {                              // '\r' stands only at the start of the delimiter (a boundary has none)
                b.mp_m = 1;
                break;
            }
            if (o == (int)sizeof(out)) {
                if (b.mp_part == 0) put(q, out, o);
                o = 0;
            }
            out[o++] = c;
            break;
        case MP_AFTER:
            if (c == '-') b.mp = MP_AFTER_DASH;
            else if (c == '\r') b.mp = MP_AFTER_LF;
            else if (c != ' ' && c != '\t') sink_fail(q, 400, "The multipart body is malformed");
            break;
        case MP_AFTER_DASH:
            if (c == '-') b.mp = MP_END;
            else sink_fail(q, 400, "The multipart body is malformed");
            break;
        case MP_AFTER_LF:
            if (c != '\n') {
                sink_fail(q, 400, "The multipart body is malformed");
                break;
            }
            b.mp = MP_HEAD;
            b.mp_llen = 0;
            b.mp_hbytes = 0;
            b.mp_name[0] = 0;
            break;
        case MP_HEAD:
            if (++b.mp_hbytes > 2048) {
                sink_fail(q, 431, "A part's head is too long");
                break;
            }
            if (c != '\n') {
                if (b.mp_llen < (int)sizeof(b.mp_line) - 1) b.mp_line[b.mp_llen++] = c;
                break;
            }
            if (b.mp_llen && b.mp_line[b.mp_llen - 1] == '\r') b.mp_llen--;
            b.mp_line[b.mp_llen] = 0;
            if (!b.mp_llen) {                                      // the empty line: the data follows
                mp_part_begins(q);
                b.mp = MP_DATA;
                b.mp_m = 0;
            } else if (ieq_prefix(b.mp_line, "Content-Disposition")) {
                disposition_name(strchr(b.mp_line, ':') + 1, b.mp_name, sizeof(b.mp_name));
            }
            b.mp_llen = 0;
            break;
        default:                                                   // MP_END: the epilogue is dropped
            break;
        }
    }
    if (o && b.mp == MP_DATA && b.mp_part == 0) {
        put(q, out, o);
    }
}

static void deliver(HttpReq *q, const char *d, int n)
{
    q->body_total += n;
    if (q->dec.mp) {
        mp_feed(q, d, n);
    } else {
        put(q, d, n);
    }
}

// The body is complete: the multipart must have ended, the sink closes.
static void body_done(HttpReq *q)
{
    if (q->state != HS_BODY) {
        return;
    }
    if (q->dec.mp && q->dec.mp != MP_END) {
        sink_fail(q, 400, "The multipart body ends without its closing boundary");
        return;
    }
    if (q->sink) {
        int st = q->sink->close();
        if (st) {
            sink_fail(q, st, sink_why(q, st));
            return;
        }
    }
    q->state = HS_READY;
}

// The boundary of a multipart Content-Type into the delimiter; false when the type is not multipart/form-data or the boundary is missing or too long.
static bool mp_setup(HttpReq *q)
{
    if (strncasecmp(q->ctype, "multipart/form-data", 19)) {
        return false;
    }
    const char *b = 0;
    for (const char *s = q->ctype; *s && !b; s++) {
        if (!strncasecmp(s, "boundary=", 9)) b = s + 9;
    }
    if (!b) {
        return false;
    }
    bool quoted = *b == '"';
    b += quoted;
    int l = 0;
    while (b[l] && (quoted ? b[l] != '"' : (b[l] != ';' && b[l] != ' '))) l++;
    HttpBodyDec &d = q->dec;
    if (l < 1 || l > 70) {
        return false;
    }
    memcpy(d.mp_delim, "\r\n--", 4);
    memcpy(d.mp_delim + 4, b, l);
    d.mp_dlen = 4 + l;
    d.mp_delim[d.mp_dlen] = 0;
    d.mp = MP_DATA;
    d.mp_m = 2;                                                    // as if the body began with "\r\n"
    d.mp_part = -1;
    return true;
}

// The head is read and announces a body: the plan says where it goes.
static void body_begin(HttpReq *q)
{
    int st = q->plan ? q->plan(q->plan_user, q) : -1;
    if (st < 0) {                                                  // no plan: the body into `body`, as before T268
        if (q->chunked) {
            bad(q, 501, "Chunked requests are not read here");
        } else if (q->content_length > HTTP_BODY_MAX) {
            bad(q, 413);
        }
        return;
    }
    if (st > 0) {
        sink_fail(q, st, q->bad_why);                              // the plan may have named the reason
        return;
    }
    if (q->skip_body) {
        q->state = HS_READY;
        return;
    }
    if (!q->sink && !q->chunked && q->content_length > HTTP_BODY_MAX) {
        bad(q, 413);
        return;
    }
    if (q->chunked) {
        q->dec.ck = CK_SIZE;
    }
    if (q->sink && !mp_setup(q)) {
        if (!strncasecmp(q->ctype, "multipart/", 10)) {
            sink_fail(q, 415, "A multipart body needs multipart/form-data with a boundary");
            return;
        }
        int r = q->sink->open(q->cd_name);                         // a raw upload: the file begins with the body
        if (r) {
            sink_fail(q, r, sink_why(q, r));
        }
    }
}

static int hexd(char c)
{
    return hexv((unsigned char)c);
}

// Transfer-Encoding chunked: sizes in hex, an extension after ';' ignored, the trailer read and dropped.
static int dechunk(HttpReq *q, const char *data, int n)
{
    HttpBodyDec &b = q->dec;
    int i = 0;
    while (i < n && q->state == HS_BODY && b.ck != CK_DONE) {
        char c = data[i];
        switch (b.ck) {
        case CK_SIZE:
            if (hexd(c) >= 0) {
                if (b.ck_left > 0x7FFFFF) {
                    bad(q, 413, "A chunk is too long");
                    break;
                }
                b.ck_left = b.ck_left * 16 + hexd(c);
                b.ck_digits++;
            } else if (c == ';' || c == ' ' || c == '\t') {
                b.ck = CK_EXT;
            } else if (c == '\r') {
                b.ck = CK_SIZE_LF;
            } else {
                sink_fail(q, 400, "The chunked body is malformed");
            }
            i++;
            break;
        case CK_EXT:
            if (c == '\r') b.ck = CK_SIZE_LF;
            i++;
            break;
        case CK_SIZE_LF:
            if (c != '\n' || !b.ck_digits) {
                sink_fail(q, 400, "The chunked body is malformed");
            } else {
                b.ck = b.ck_left ? CK_DATA : CK_TRAILER;
            }
            i++;
            break;
        case CK_DATA: {
            int take = n - i < b.ck_left ? n - i : b.ck_left;
            deliver(q, data + i, take);
            i += take;
            b.ck_left -= take;
            if (!b.ck_left) b.ck = CK_DATA_CR;
            break;
        }
        case CK_DATA_CR:
        case CK_DATA_LF:
            if (c != (b.ck == CK_DATA_CR ? '\r' : '\n')) {
                sink_fail(q, 400, "The chunked body is malformed");
            } else if (b.ck == CK_DATA_CR) {
                b.ck = CK_DATA_LF;
            } else {
                b.ck = CK_SIZE;
                b.ck_left = 0;
                b.ck_digits = 0;
            }
            i++;
            break;
        case CK_TRAILER:
            b.ck = c == '\r' ? CK_TRAILER_LF : CK_TRAILER_LINE;
            i++;
            break;
        case CK_TRAILER_LINE:
            if (c == '\n') b.ck = CK_TRAILER;
            i++;
            break;
        case CK_TRAILER_LF:
            if (c != '\n') {
                sink_fail(q, 400, "The chunked body is malformed");
            } else {
                b.ck = CK_DONE;
            }
            i++;
            break;
        }
    }
    if (b.ck == CK_DONE) {
        body_done(q);
    }
    return i;
}

int http_feed(HttpReq *q, const char *data, int n)
{
    int used = 0;
    while (used < n && q->state == HS_HEAD) {
        if (q->head_len >= HTTP_HEAD_MAX) {
            bad(q, 431);
            return used;
        }
        q->head[q->head_len++] = data[used++];
        q->head[q->head_len] = 0;
        if (q->head_len >= 4 && !memcmp(q->head + q->head_len - 4, "\r\n\r\n", 4)) {
            parse_head(q);
            if (q->state == HS_BODY) {
                body_begin(q);
            }
        }
    }
    if (used < n && q->state == HS_BODY) {
        if (q->chunked) {
            used += dechunk(q, data + used, n - used);
        } else {
            int want = q->content_length - q->body_total;
            int take = n - used < want ? n - used : want;
            deliver(q, data + used, take);
            used += take;
            if (q->body_total == q->content_length) {
                body_done(q);
            }
        }
    }
    return used;
}

void http_release(HttpReq *q)
{
    if (q->sink) {
        if (q->state != HS_READY && !q->dec.aborted) {
            q->sink->abort();
        }
        q->sink->free_self();
        q->sink = 0;
    }
}

bool http_read_overdue(const HttpReq *q, unsigned elapsed_ms)
{
    if (q->state != HS_HEAD && q->state != HS_BODY) {
        return false;
    }
    const unsigned long long allowed = HTTP_READ_GRACE_MS + (unsigned long long)(q->body_total > 0 ? q->body_total : 0) * 1000u / HTTP_READ_MIN_BPS;
    return elapsed_ms > allowed;
}

bool http_terminal(const char *query)
{
    static const char want[] = "client=terminal";
    const size_t n = sizeof(want) - 1;
    for (const char *s = query; s; s = strchr(s, '&') ? strchr(s, '&') + 1 : 0) {
        if (!strncmp(s, want, n) && (!s[n] || s[n] == '&')) {
            return true;
        }
    }
    return false;
}
