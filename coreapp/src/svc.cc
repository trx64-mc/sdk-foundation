#include "svc.h"
#include "ops_glue.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

void svc_fail(OpResult *r, int code, const char *fmt, ...)
{
    r->code = code;
    r->more = false;
    r->ndata = 0;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->msg, sizeof(r->msg), fmt, ap);
    va_end(ap);
}

// ---- the description (T389 D3) ------------------------------------------------------------------------------------------------------------------
bool (*svc_asks)(const char *op);
static const OpDesc *s_desc[8];
static int s_ndesc[8], s_ntab;

void svc_describe(const OpDesc *tab, int n)
{
    for (int i = 0; i < s_ntab; i++) {
        if (s_desc[i] == tab) {
            s_ndesc[i] = n;
            return;
        }
    }
    if (tab && s_ntab < (int)(sizeof(s_desc) / sizeof(s_desc[0]))) {
        s_desc[s_ntab] = tab;
        s_ndesc[s_ntab++] = n;
    }
}

const OpDesc *svc_desc(const char *op)
{
    for (int t = 0; t < s_ntab; t++) {
        for (int i = 0; i < s_ndesc[t]; i++) {
            if (!strcmp(s_desc[t][i].op, op)) {
                return &s_desc[t][i];
            }
        }
    }
    return 0;
}

// Two operations with one word: the first keeps it.
static const OpDesc *word_owner(CoreCtx *c, const char *word)
{
    for (int t = 0; t < s_ntab; t++) {
        for (int i = 0; i < s_ndesc[t]; i++) {
            if (s_desc[t][i].word && !strcmp(s_desc[t][i].word, word) && ops_of(c)->find_op(s_desc[t][i].op)) {
                return &s_desc[t][i];
            }
        }
    }
    return 0;
}

bool svc_internal(const char *op)
{
    const OpDesc *od = svc_desc(op);
    return od && (od->flags & OD_INTERNAL);
}

int svc_call(CoreCtx *c, const char *name, const JsonObj *args, OpResult *r)
{
    const OpDef *d = svc_internal(name) ? 0 : ops_of(c)->find_op(name);
    if (!d) {
        svc_fail(r, OPE_NOT_FOUND, "No operation \"%s\" is registered", name);
        return r->code;
    }
    OpIn in[OP_ARGS_MAX];
    int n = 0;
    if (args) {
        for (int k = 0; k < args->n; k++) {
            bool known = false;
            for (int a = 0; a < d->nargs; a++) {
                known |= !strcmp(d->args[a].name, args->key[k]);
            }
            if (!known && args->v[k].t != J_NULL) {
                svc_fail(r, OPE_ARG, "%s has no argument \"%s\"", name, args->key[k]);
                return r->code;
            }
        }
    }
    for (int a = 0; a < d->nargs; a++) {
        const ArgSpec &as = d->args[a];
        const JsonVal *v = args ? args->get(as.name) : 0;
        if (!v || v->t == J_NULL) {
            const OpDesc *od = svc_desc(name);
            if (od && a >= d->nargs - od->opt && as.type != AT_BLOB) {     // it may be left out
                in[n++] = as.type == AT_INT || as.type == AT_ENUM || as.type == AT_BOOL ? in_int(as.name, 0) : in_str(as.name, "");
            }
            continue;                                              // the registry says which one is missing
        }
        if (as.type == AT_BLOB) {
            svc_fail(r, OPE_ARG, "%s: argument \"%s\" is a blob; bytes do not travel over a transport", name, as.name);
            return r->code;
        }
        bool numeric = as.type == AT_INT || as.type == AT_ENUM || as.type == AT_BOOL;
        if (numeric) {
            if (v->t == J_NUM && !v->frac) {
                in[n++] = in_int(as.name, v->n);
            } else if (v->t == J_BOOL) {
                in[n++] = in_int(as.name, v->b ? 1 : 0);
            } else if (v->t == J_STR) {
                const char *t = v->s + (v->s[0] == '-' ? 1 : 0);
                bool digits = *t != 0;
                for (const char *q = t; *q; q++) {
                    digits &= *q >= '0' && *q <= '9';
                }
                if (digits && strlen(v->s) < 11) {
                    in[n++] = in_int(as.name, (int32_t)atol(v->s));    // a number that came as text (a query, a form): an enum takes its index so
                } else if (as.type == AT_BOOL && !strcmp(v->s, "true")) {
                    in[n++] = in_int(as.name, 1);
                } else if (as.type == AT_BOOL && !strcmp(v->s, "false")) {
                    in[n++] = in_int(as.name, 0);
                } else {
                    in[n++] = in_str(as.name, v->s);               // an enum's label, or a number as text
                }
            } else {
                svc_fail(r, OPE_ARG, "%s: argument \"%s\" is a number or a label, not a fraction", name, as.name);
                return r->code;
            }
        } else if (v->t == J_STR) {
            in[n++] = in_str(as.name, v->s);
        } else {
            svc_fail(r, OPE_ARG, "%s: argument \"%s\" is text", name, as.name);
            return r->code;
        }
    }
    return ops_call(c, name, in, n, r);
}

int svc_http_status(int code)
{
    switch (code) {
    case OPE_OK: return 200;
    case OPE_ARG: return 400;
    case OPE_NOT_FOUND: return 404;
    case OPE_IO: return 500;
    case OPE_FORMAT: return 422;
    case OPE_BUSY: return 503;
    case OPE_UNSUPPORTED: return 501;
    case OPE_FAILED: return 409;
    }
    return 500;
}

bool svc_put_result(char *out, int cap, int *pos, const OpResult &r)
{
    int p = *pos;
    char b64[((OP_DATA_MAX + 2) / 3) * 4 + 4];
    b64[0] = 0;
    if (r.ndata > 0) {
        b64_encode(r.data, r.ndata, b64, sizeof(b64));
    }
    if (!json_put(out, cap, &p, "{\"code\":%d,\"msg\":", r.code) || !json_put_string(out, cap, &p, r.msg) ||
        (r.ndata > 0 && (!json_put(out, cap, &p, ",\"data\":") || !json_put_string(out, cap, &p, b64))) ||
        !json_put(out, cap, &p, ",\"more\":%s}", r.more ? "true" : "false")) {
        out[*pos] = 0;
        return false;
    }
    *pos = p;
    return true;
}

static const char *type_name(uint8_t t)
{
    static const char *const n[] = { "int", "bool", "enum", "string", "path", "slot", "blob" };
    return t < 7 ? n[t] : "?";
}

static bool put_arg(char *out, int cap, int *p, const ArgSpec &a, bool optional = false)
{
    if (!json_put(out, cap, p, "{\"name\":") || !json_put_string(out, cap, p, a.name) || !json_put(out, cap, p, ",\"type\":\"%s\"%s", type_name(a.type), optional ? ",\"optional\":true" : "")) {
        return false;
    }
    if (a.type == AT_INT) {
        return json_put(out, cap, p, ",\"min\":%d,\"max\":%d}", (int)a.lo, (int)a.hi);
    }
    if (a.type == AT_ENUM) {
        if (!json_put(out, cap, p, ",\"labels\":[")) {
            return false;
        }
        for (int32_t k = a.lo; k <= a.hi; k++) {
            if ((k > a.lo && !json_put(out, cap, p, ",")) || !json_put_string(out, cap, p, a.labels[k])) {
                return false;
            }
        }
        return json_put(out, cap, p, "]}");
    }
    if (a.type == AT_STRING || a.type == AT_PATH || a.type == AT_SLOT) {
        return json_put(out, cap, p, ",\"maxlen\":%u}", (unsigned)a.maxlen);
    }
    return json_put(out, cap, p, "}");
}

bool svc_put_op(CoreCtx *c, char *out, int cap, int *pos, const OpDef &d)
{
    int p = *pos;
    bool ok = json_put(out, cap, &p, "{\"name\":") && json_put_string(out, cap, &p, d.name) && json_put(out, cap, &p, ",\"owner\":") &&
              json_put_string(out, cap, &p, d.owner) && json_put(out, cap, &p, ",\"args\":[");
    const OpDesc *od = svc_desc(d.name);
    for (int i = 0; ok && i < d.nargs; i++) {
        ok = (i == 0 || json_put(out, cap, &p, ",")) && put_arg(out, cap, &p, d.args[i], od && i >= d.nargs - od->opt);
    }
    ok = ok && json_put(out, cap, &p, "]");
    if (od && od->title) ok = ok && json_put(out, cap, &p, ",\"title\":") && json_put_string(out, cap, &p, od->title);
    if (od && od->help) ok = ok && json_put(out, cap, &p, ",\"help\":") && json_put_string(out, cap, &p, od->help);
    if (od && od->word && word_owner(c, od->word) == od) ok = ok && json_put(out, cap, &p, ",\"word\":") && json_put_string(out, cap, &p, od->word);
    if ((od && (od->flags & OD_ASKS)) || (svc_asks && svc_asks(d.name))) ok = ok && json_put(out, cap, &p, ",\"asks\":true");
    if (od && (od->flags & OD_JOB)) ok = ok && json_put(out, cap, &p, ",\"job\":true");
    ok = ok && json_put(out, cap, &p, "}");
    if (!ok) {
        out[*pos] = 0;
        return false;
    }
    *pos = p;
    return true;
}

bool svc_put_state(CoreCtx *c, char *out, int cap, int *pos, const StateDef &d)
{
    uint32_t rev = 0;
    const char *v = ops_of(c)->state(c, d.name, &rev);
    int p = *pos;
    bool ok = json_put(out, cap, &p, "{\"name\":") && json_put_string(out, cap, &p, d.name) && json_put(out, cap, &p, ",\"owner\":") &&
              json_put_string(out, cap, &p, d.owner) && json_put(out, cap, &p, ",\"value\":") &&
              (v ? json_put_string(out, cap, &p, v) : json_put(out, cap, &p, "null")) && json_put(out, cap, &p, ",\"rev\":%u}", (unsigned)rev);
    if (!ok) {
        out[*pos] = 0;
        return false;
    }
    *pos = p;
    return true;
}

bool svc_put_event(char *out, int cap, int *pos, const EventDef &d)
{
    int p = *pos;
    bool ok = json_put(out, cap, &p, "{\"name\":") && json_put_string(out, cap, &p, d.name) && json_put(out, cap, &p, ",\"owner\":") &&
              json_put_string(out, cap, &p, d.owner) && json_put(out, cap, &p, ",\"payload\":");
    ok = ok && (d.has_payload ? put_arg(out, cap, &p, d.payload) : json_put(out, cap, &p, "null")) && json_put(out, cap, &p, "}");
    if (!ok) {
        out[*pos] = 0;
        return false;
    }
    *pos = p;
    return true;
}

// ---- the pages ----------------------------------------------------------------------------------------------------------------------------------
static bool put_cut(char *out, int cap, int *p, const char *name)
{
    return json_put(out, cap, p, "{\"name\":") && json_put_string(out, cap, p, name) && json_put(out, cap, p, ",\"cut\":true}");
}

int svc_ops_page(CoreCtx *c, int from, char *body, int cap)
{
    OpRegistry *reg = ops_of(c);
    int p = 0, i = from < 0 ? 0 : from, count = 0;
    bool first = true;
    for (int k = 0; k < reg->nops(); k++) {
        count += !svc_internal(reg->op_at(k)->name);
    }
    json_put(body, cap, &p, "{\"count\":%d,\"ops\":[", count);
    for (; i < reg->nops(); i++) {
        if (svc_internal(reg->op_at(i)->name)) {
            continue;
        }
        int mark = p;
        if ((!first && !json_put(body, cap - 40, &p, ",")) || !svc_put_op(c, body, cap - 40, &p, *reg->op_at(i))) {
            p = mark;
            if (!first || !put_cut(body, cap - 40, &p, reg->op_at(i)->name)) {
                break;
            }
        }
        first = false;
    }
    json_put(body, cap, &p, "],\"next\":");
    json_put(body, cap, &p, i < reg->nops() && !first ? "%d}" : "null}", i);
    return p;
}

int svc_states_page(CoreCtx *c, int from, char *body, int cap)
{
    OpRegistry *reg = ops_of(c);
    from = from < 0 ? 0 : from;
    int p = 0, i = from;
    json_put(body, cap, &p, "{\"count\":%d,\"state\":[", reg->nstates());
    for (; i < reg->nstates(); i++) {
        int mark = p;
        if ((i > from && !json_put(body, cap - 40, &p, ",")) || !svc_put_state(c, body, cap - 40, &p, *reg->state_at(i))) {
            p = mark;
            if (i > from || !put_cut(body, cap - 40, &p, reg->state_at(i)->name)) {
                break;
            }
        }
    }
    json_put(body, cap, &p, "],\"next\":");
    json_put(body, cap, &p, i < reg->nstates() && i > from ? "%d}" : "null}", i);
    return p;
}

// ---- the lists (T389 3.2) -------------------------------------------------------------------------------------------------------------------------
#define LIST_TAIL 200                     // kept free for the end of the body
ListW::ListW(char *o, int c, const char *name) : out(o), cap(c - LIST_TAIL), p(0), n(0), next(-1), ok(c > LIST_TAIL), mark(0)
{
    ok = ok && json_put(out, cap, &p, "{\"name\":") && json_put_string(out, cap, &p, name) && json_put(out, cap, &p, ",\"items\":[");
}

bool ListW::item()
{
    mark = p;
    return ok && (!n++ || json_put(out, cap, &p, ","));
}

void ListW::full(int i)
{
    p = mark;
    n--;
    next = i;
    ok = ok && n > 0;                     // not one item fits: no page of this list can be made
    out[p] = 0;
}

int ListW::end(const char *more)
{
    cap += LIST_TAIL;
    if (!ok || !json_put(out, cap, &p, "]%s,\"next\":", more ? more : "")) {
        return -1;
    }
    return json_put(out, cap, &p, next >= 0 ? "%d}" : "null}", next) ? p : -1;
}

static const SvcList *s_list[4];
static int s_nlist[4], s_nltab;

void svc_lists(const SvcList *tab, int n)
{
    for (int i = 0; i < s_nltab; i++) {
        if (s_list[i] == tab) {
            s_nlist[i] = n;
            return;
        }
    }
    if (tab && s_nltab < (int)(sizeof(s_list) / sizeof(s_list[0]))) {
        s_list[s_nltab] = tab;
        s_nlist[s_nltab++] = n;
    }
}

int svc_list_fail(char *out, int cap, int *status, int code, const char *why)
{
    *status = code;
    int p = 0;
    return json_put(out, cap, &p, "{\"code\":%d,\"msg\":", code == 404 ? OPE_NOT_FOUND : code == 503 ? OPE_BUSY : code == 400 ? OPE_ARG : OPE_FAILED) && json_put_string(out, cap, &p, why) &&
           json_put(out, cap, &p, "}") ? p : -1;
}

bool svc_qfield(const char *query, const char *key, char *out, int max)
{
    const int kl = (int)strlen(key);
    for (const char *s = query; s && *s;) {
        const char *amp = strchr(s, '&');
        if (!strncmp(s, key, kl) && s[kl] == '=') {
            const char *v = s + kl + 1;
            const int len = (int)((amp ? amp : v + strlen(v)) - v);
            int o = 0;
            for (int i = 0; i < len && o < max - 1; i++) {
                if (v[i] == '%' && i + 2 < len) {
                    char h[3] = { v[i + 1], v[i + 2], 0 };
                    const long ch = strtol(h, 0, 16);
                    if (!ch) {
                        return false;                              // no name or path holds a NUL
                    }
                    out[o++] = (char)ch;
                    i += 2;
                } else {
                    out[o++] = v[i] == '+' ? ' ' : v[i];
                }
            }
            out[o] = 0;
            return true;
        }
        s = amp ? amp + 1 : 0;
    }
    return false;
}

int svc_from(const char *query)
{
    char v[12];
    const int n = svc_qfield(query, "from", v, sizeof(v)) ? atoi(v) : 0;
    return n > 0 ? n : 0;
}

int svc_list(CoreCtx *c, const char *name, const char *query, char *out, int cap, int *status)
{
    *status = 200;
    if (!name[0]) {
        ListW w(out, cap, "");
        int i = 0;
        for (int t = 0; t < s_nltab; t++) {
            for (int k = 0; k < s_nlist[t]; k++, i++) {
                if (!w.item() || !json_put_string(w.out, w.cap, &w.p, s_list[t][k].name)) {
                    w.full(i);
                    break;
                }
            }
        }
        return w.end();
    }
    for (int t = 0; t < s_nltab; t++) {
        for (int k = 0; k < s_nlist[t]; k++) {
            if (!strcmp(s_list[t][k].name, name)) {
                return s_list[t][k].page(c, query, svc_from(query), out, cap, status);
            }
        }
    }
    return svc_list_fail(out, cap, status, 404, "There is no list of that name. GET /v1/list names them.");
}

bool svc_take_yes(JsonObj *a)
{
    for (int i = 0; i < a->n; i++) {
        if (strcmp(a->key[i], "yes")) {
            continue;
        }
        const JsonVal &v = a->v[i];
        const bool yes = (v.t == J_BOOL && v.b) || (v.t == J_STR && !strcmp(v.s, "true"));      // a form or a query has text only
        for (int k = i + 1; k < a->n; k++) {
            memcpy(a->key[k - 1], a->key[k], sizeof(a->key[0]));
            a->v[k - 1] = a->v[k];
        }
        a->n--;
        return yes;
    }
    return false;
}

bool svc_yes_counts(const char *op, const JsonObj &a)
{
    if (!strncmp(op, "firmware.", 9) || !strncmp(op, "flash.", 6) || !strcmp(op, "files.format")) {
        return false;
    }
    for (int i = 0; i < a.n; i++) {
        const char *s = a.v[i].t == J_STR ? a.v[i].s : "";
        while (s[0] == '/' && s[1] == '/') {                              // "//Flash" and "/Flash." are the same folder to the file system
            s++;
        }
        if (!strncasecmp(s, "/flash", 6)) {
            const char *e = s + 6;
            while (*e == '.' || *e == ' ') {
                e++;
            }
            if (!*e || *e == '/') {
                return false;
            }
        }
    }
    return true;
}
