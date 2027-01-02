// The terminal on the board (term.h). The command code is uicore/term/termcmd.c, the same the terminal on the computer links; what a line does with its answer is that program's
// session (trx64-mc/terminal, src/session.rs), with the same sentences. Differences that come from the board: a question is asked by the base's popup and answered there (T324 D10),
// so the log says what was asked and what was answered; there is no !put and !get.
#include "term.h"
#include "tjson.h"
#include "termcmd.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum {
    LOG_W = TERM_COLS - 4,                  // "| " text " |"
    RESP_MIN = 32 * 1024,                   // a core's answers are at most this long
    RESP_MAX = 152 * 1024,                  // over the host's longest answer (webnet.cc out_max, 256 entries)
    BODY_MAX = 1024,                        // svc_local.h
    OPS_CAP = 448, LISTS_CAP = 16, QUEUE = 4, ROWS_CAP = 1024, JOBS = 8, NPANEL = 6, PROW = 6,
    CHUNK = 8 * 1024
};
enum { END_OK = 0, END_FAILED, END_NOBOARD };

// ---- memory ------------------------------------------------------------------------------------------------------------------------------
struct Chunk { Chunk *next; uint32_t used, cap; };
struct Arena { Chunk *head; };

struct LogLine { char text[LOG_W + 1]; uint8_t attr; };
struct Job { char id[12], title[64], step[64], phase[12], text[200]; int64_t done, total; bool cancelable, ok; };
struct Choice { char id[24], label[32]; };
struct Snap {
    bool ok;
    char qid[24], qtext[240];
    Choice choice[6];
    int nchoice, njob;
    Job job[JOBS];
    char note[200];
    bool bad;
};
struct Panel { char title[20]; int n; struct { char label[16], value[48]; } row[PROW]; };

struct Term {
    TermPort port;
    int rows;

    // ---- what the menu's task and the application's task share (under the port's lock) ----
    LogLine log[TERM_LOG];
    int head, count, scroll, page;
    uint32_t pushed;                        // lines ever written to the log
    char line[TC_LINE];
    int len, cur;
    char hist[TERM_HISTORY][TC_LINE];
    int hn, hfirst, hpos;                   // hpos == hn: not in the history
    char saved[TC_LINE];
    char queue[QUEUE][TC_LINE];
    int qn;
    bool tabreq, busy, cancel;
    char tabline[TC_LINE];
    char prompt[300];
    Panel panel[NPANEL];
    int npanel;
    Job show;                               // the job of the panel JOB; id "": none
    bool ready;
    uint32_t rev;

    // ---- the grid (the menu's task) ----
    char grid[TERM_ROWS_MAX][TERM_COLS + 1];
    uint8_t gattr[TERM_ROWS_MAX];
    int cx, cy;
    uint32_t drawn;
    char in_text[TC_LINE + 8];

    // ---- the application's task ----
    Arena fixed, lists_mem;
    TcOp *op;
    int nops;
    TcList settings_kept;                   // which settings are secrets, for the line as it is typed
    TcList list[LISTS_CAP];
    int nlists;
    char cwd[256];
    char title[80], word[16];
    char *resp;
    int respcap;
    char err[240];
    uint32_t lists_at, polled;
    char qseen[24], qchoice[24];            // the last question told, and what was answered to it ("" not known)
    Choice qlabel[6];
    int nqlabel;
    bool qopen, asked;                      // asked: a question came up since the call began
    bool stopped;                           // RUN/STOP or /cancel: no further file of this line is started
    bool cut, cut_seen;                     // the list just read is not whole; one of this line's lists was not
    char own_job[12], told[12];
    char last[LOG_W + 1];
    TcCall call;
    TcComp comp;
    Snap snap, before;
};

static void lock(Term *t) { t->port.lock(t->port.user); }
static void unlock(Term *t) { t->port.unlock(t->port.user); }
static void *take(Term *t, uint32_t n) { return t->port.alloc(t->port.user, n); }
static void give(Term *t, void *p) { if (p) t->port.release(t->port.user, p); }
static uint32_t now(Term *t) { return t->port.ms(t->port.user); }
static bool stopping(Term *t) { return t->port.stop(t->port.user); }

static void *amem(Term *t, Arena *a, uint32_t n)
{
    n = (n + 7) & ~7u;
    if (!a->head || a->head->used + n > a->head->cap) {
        const uint32_t cap = n > CHUNK ? n : (uint32_t)CHUNK;
        Chunk *c = (Chunk *)take(t, sizeof(Chunk) + 8 + cap);
        if (!c) return 0;
        c->used = 0;
        c->cap = cap;
        c->next = a->head;
        a->head = c;
    }
    char *base = (char *)(((uintptr_t)(a->head + 1) + 7) & ~(uintptr_t)7);
    void *p = base + a->head->used;
    a->head->used += n;
    return p;
}
static const char *adup(Term *t, Arena *a, const char *s)
{
    if (!*s) return "";
    const uint32_t n = (uint32_t)strlen(s) + 1;
    char *p = (char *)amem(t, a, n);
    if (!p) return "";
    memcpy(p, s, n);
    return p;
}
static void areset(Term *t, Arena *a)
{
    while (a->head) {
        Chunk *c = a->head;
        a->head = c->next;
        give(t, c);
    }
}

static void copy(char *o, int cap, const char *s)
{
    int n = 0;
    while (s[n] && n < cap - 1) n++;
    while (n && s[n] && ((unsigned char)s[n] & 0xC0) == 0x80) n--;      // not in the middle of a character
    memcpy(o, s, (size_t)n);
    o[n] = 0;
}

// ---- the log ------------------------------------------------------------------------------------------------------------------------------
// One byte for one cell: the font has ASCII only, so a character beyond it is a '?'.
static int cells(const char *s, char *o, int cap)
{
    int n = 0;
    for (; *s && n < cap - 1; s++) {
        const unsigned char c = (unsigned char)*s;
        if ((c & 0xC0) == 0x80) continue;
        if (c == '\t') {
            for (int i = 0; i < 4 && n < cap - 1; i++) o[n++] = ' ';
        } else if (c >= 0x80) {
            o[n++] = '?';
        } else if (c >= 0x20 && c != 0x7F) {
            o[n++] = (char)c;
        }
    }
    o[n] = 0;
    return n;
}

static void push_locked(Term *t, int attr, const char *s, int n, int indent)
{
    LogLine *l;
    if (t->count < TERM_LOG) {
        l = &t->log[(t->head + t->count++) % TERM_LOG];
    } else {
        l = &t->log[t->head];
        t->head = (t->head + 1) % TERM_LOG;
    }
    memset(l->text, ' ', (size_t)indent);
    memcpy(l->text + indent, s, (size_t)n);
    l->text[indent + n] = 0;
    l->attr = (uint8_t)attr;
    t->pushed++;
    t->scroll = 0;
    t->rev++;
}

// One line of text without '\n', broken behind a blank where there is one; the rest hangs at `hang`.
static void wrap_locked(Term *t, int attr, const char *s, int hang)
{
    char c[600];
    const int n = cells(s, c, sizeof(c));
    int from = 0, indent = 0;
    for (;;) {
        const int room = LOG_W - indent;
        if (n - from <= room) break;
        int to = room;
        while (to > room / 2 && c[from + to] != ' ') to--;
        if (c[from + to] != ' ') to = room;
        push_locked(t, attr, c + from, to, indent);
        from += to;
        while (c[from] == ' ') from++;
        indent = hang;
    }
    push_locked(t, attr, c + from, n - from, indent);
}

static void say(Term *t, int attr, const char *text)
{
    char part[600];
    for (;;) {
        const char *nl = strchr(text, '\n');
        int n = nl ? (int)(nl - text) : (int)strlen(text);
        if (n > (int)sizeof(part) - 1) n = sizeof(part) - 1;
        memcpy(part, text, (size_t)n);
        part[n] = 0;
        int indent = 0;
        while (part[indent] == ' ' && indent < 8) indent++;
        lock(t);
        wrap_locked(t, attr, part, indent);
        unlock(t);
        if (!nl) break;
        text = nl + 1;
    }
    cells(part, t->last, sizeof(t->last));
}

static void sayf(Term *t, int attr, const char *f, ...) __attribute__((format(printf, 3, 4)));
static void sayf(Term *t, int attr, const char *f, ...)
{
    char s[600];
    va_list ap;
    va_start(ap, f);
    vsnprintf(s, sizeof(s), f, ap);
    va_end(ap);
    say(t, attr, s);
}

// the end of a job is said twice, as the job and as a note: once is enough
static void tell(Term *t, int attr, const char *s)
{
    char c[LOG_W + 1];
    cells(s, c, sizeof(c));
    if (strcmp(c, t->last)) say(t, attr, s);
}

// ---- asking the board ------------------------------------------------------------------------------------------------------------------
static char *enc(char *o, char *end, const char *s)
{
    static const char H[] = "0123456789ABCDEF";
    for (; *s && o + 4 < end; s++) {
        const unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-._~", c)) {
            *o++ = (char)c;
        } else {
            *o++ = '%';
            *o++ = H[c >> 4];
            *o++ = H[c & 15];
        }
    }
    *o = 0;
    return o;
}

struct Doc { J *nodes; J *root; int status; };

// The words of a refusal: the host says `why` or `msg`, a core `msg`, the Ultimate's addresses `errors`.
static void words(Term *t, const J *v, int status)
{
    static const char *const K[] = { "msg", "why", "reason", "error" };
    for (int i = 0; i < 4; i++) {
        if (json_str(v, K[i])[0]) {
            copy(t->err, sizeof(t->err), json_str(v, K[i]));
            return;
        }
    }
    const J *e = json_first(v, "errors");
    if (e && e->type == J_STR) copy(t->err, sizeof(t->err), e->str);
    else if (status == 503) copy(t->err, sizeof(t->err), "The board is busy; try again in a moment.");
    else snprintf(t->err, sizeof(t->err), "The board answered %d.", status);
}

static void done(Term *t, Doc *d)
{
    give(t, d->nodes);
    d->nodes = 0;
    d->root = 0;
}

// An answer as data, good until the next request. False: t->err says why; d->status is the HTTP status, 0 when there was no answer. Any status is an answer here (`d->root` may be null).
static bool ask(Term *t, const char *method, const char *path, const char *body, Doc *d)
{
    d->nodes = d->root = 0;
    d->status = 0;
    if (stopping(t)) {                                           // the base waits for the application to end
        copy(t->err, sizeof(t->err), "The terminal is closing.");
        return false;
    }
    int n = t->port.request(t->port.user, method, path, body, t->resp, t->respcap, &d->status);
    char *big = 0;
    if (n == -4 && !strcmp(method, "GET") && t->respcap < RESP_MAX) {      // SVCL_E_FIT: the host's pages are longer than a core's
        big = (char *)take(t, RESP_MAX);
        if (big) {
            give(t, t->resp);
            t->resp = big;
            t->respcap = RESP_MAX;
            n = t->port.request(t->port.user, method, path, body, t->resp, t->respcap, &d->status);
        }
    }
    if (n < 0) {
        snprintf(t->err, sizeof(t->err), n == -4 ? "The answer of the board is too long for the terminal." : n == -5 ? "Not enough memory." : "The terminal could not ask the board (%d).", n);
        d->status = 0;
        return false;
    }
    const int max = json_count(t->resp);
    d->nodes = (J *)take(t, (uint32_t)max * sizeof(J));
    if (!d->nodes) {
        copy(t->err, sizeof(t->err), "Not enough memory.");
        return false;
    }
    d->root = json_parse(t->resp, d->nodes, max);
    return true;
}

// ... and for 200 only
static bool get(Term *t, const char *path, Doc *d)
{
    if (!ask(t, "GET", path, 0, d)) return false;
    if (d->status == 200 && d->root) return true;
    words(t, d->root, d->status);
    done(t, d);
    return false;
}

// All pages of a list that is read in parts: `from` in, `next` out. 0 ok, else the status (-1: no answer); t->err says why.
typedef void (*item_fn)(Term *t, const J *item, void *user);
static int pages(Term *t, const char *path, const char *member, item_fn fn, void *user)
{
    int64_t from = 0;
    for (int k = 0; k < 1000; k++) {
        char p[700];
        if (from) snprintf(p, sizeof(p), "%s%cfrom=%d", path, strchr(path, '?') ? '&' : '?', (int)from);
        Doc d;
        if (!ask(t, "GET", from ? p : path, 0, &d)) return -1;
        if (d.status != 200 || !d.root) {
            words(t, d.root, d.status);
            done(t, &d);
            return d.status ? d.status : -1;
        }
        for (const J *i = json_first(d.root, member); i; i = i->next) fn(t, i, user);
        const int64_t next = json_num(d.root, "next");
        done(t, &d);
        if (next <= from) break;
        from = next;
    }
    return 0;
}

// ---- rows of a list (board.rs row_of) --------------------------------------------------------------------------------------------------------
struct Rows { TcRow *row; int n, cap; const char *list; Arena *mem; bool media_dirs, cut; };

static const char *first(const J *v, const char *const *k, int n)
{
    for (int i = 0; i < n; i++) {
        if (json_str(v, k[i])[0]) return json_str(v, k[i]);
    }
    return "";
}

static bool secret_row(const J *v)
{
    char id[160];
    snprintf(id, sizeof(id), "%s%s", json_str(v, "id"), json_str(v, "key"));
    for (char *c = id; *c; c++) *c = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
    const char *last = id;
    for (const char *c = id; *c; c++) {
        if (*c == '.' || *c == ':' || *c == ' ') last = c + 1;
    }
    static const char *const N[] = { "webkey", "webpin", "pin", "password", "token" };
    for (int i = 0; i < 5; i++) {
        if (!strcmp(last, N[i])) return true;
    }
    return !strcmp(json_str(v, "kind"), "secret") || !strncmp(json_str(v, "value"), "trx_", 4);
}

static void append(char *o, int cap, const char *s)
{
    const int n = (int)strlen(o);
    if (n && n + 2 < cap) strcpy(o + n, "  ");
    const int m = (int)strlen(o);
    copy(o + m, cap - m, s);
}

static TcRow *row_new(Term *t, Rows *r)
{
    if (r->n == r->cap) {
        const int cap = r->cap ? r->cap * 2 : 32;
        TcRow *n = cap <= ROWS_CAP ? (TcRow *)amem(t, r->mem, (uint32_t)cap * sizeof(TcRow)) : 0;
        if (!n) {
            r->cut = true;
            return 0;
        }
        if (r->n) memcpy(n, r->row, (size_t)r->n * sizeof(TcRow));
        r->row = n;
        r->cap = cap;
    }
    TcRow *x = &r->row[r->n++];
    memset(x, 0, sizeof(*x));
    x->name = x->id = x->title = x->value = "";
    x->size = -1;
    return x;
}

static void add_row(Term *t, const J *v, void *user)
{
    Rows *r = (Rows *)user;
    const char *list = r->list;
    if (r->media_dirs) {                                          // "/" lists the drives
        if (!strcmp(json_str(v, "type"), "slot")) return;
        TcRow *x = row_new(t, r);
        if (!x) return;
        x->name = x->id = adup(t, r->mem, json_str(v, "name"));
        x->flags = TC_DIR;
        return;
    }
    if (v->type == J_STR) {
        TcRow *x = row_new(t, r);
        if (x) x->name = x->id = adup(t, r->mem, v->str);
        return;
    }
    // a core says `visible: false` for a setting that does not apply now; the host's rows name their F8 tab, and `visible` there means the tab the board has up
    const J *vis = json_get(v, "visible");
    if (!json_get(v, "tab") && vis && vis->type == J_BOOL && !vis->num) return;
    TcRow *x = row_new(t, r);
    if (!x) return;
    const bool by_name = !strcmp(list, "media") || !strcmp(list, "files") || !strcmp(list, "states");
    static const char *const NAMES[] = { "name", "n" }, *const IDS[] = { "id", "key", "name", "ssid" }, *const FIELDS[] = { "value", "state", "mark", "version", "installed", "before", "skipped", "medium", "auth", "url" },
                      *const TITLES[] = { "name", "title" }, *const HEAD[] = { "title", "name" }, *const FLAGS[] = { "auto", "running", "official" };
    const char *id = by_name ? first(v, NAMES, 2) : first(v, IDS, 4);
    const bool secret = secret_row(v);
    char val[200] = "", one[120];
    for (size_t i = 0; i < sizeof(FIELDS) / sizeof(FIELDS[0]); i++) {
        const char *s = json_str(v, FIELDS[i]);
        if (!*s || (!strcmp(FIELDS[i], "medium") && !strcmp(list, "cores") && !json_str(v, "installed")[0])) continue;
        if (!strcmp(FIELDS[i], "installed") || !strcmp(FIELDS[i], "before") || !strcmp(FIELDS[i], "skipped")) {   // T412 D5: F5's two other versions
            snprintf(one, sizeof(one), "(%s %s)", FIELDS[i], s);
            s = one;
        }
        append(val, sizeof(val), s);
    }
    if (!strcmp(json_str(v, "type"), "slot")) append(val, sizeof(val), json_str(v, "file")[0] ? json_str(v, "file") : "empty");
    const J *rssi = json_get(v, "rssi");
    if (rssi && rssi->type == J_NUM) {
        snprintf(one, sizeof(one), "%d dBm", (int)rssi->num);
        append(val, sizeof(val), one);
    }
    for (int i = 0; i < 3; i++) {
        if (json_true(v, FLAGS[i])) append(val, sizeof(val), FLAGS[i]);
    }
    char name[200];
    tc_handle(list, id, json_str(v, "file"), first(v, TITLES, 2), name, sizeof(name));
    x->name = adup(t, r->mem, name);
    x->id = adup(t, r->mem, id);
    x->title = by_name ? "" : adup(t, r->mem, first(v, HEAD, 2));
    x->value = secret ? "" : adup(t, r->mem, val);
    const J *size = json_get(v, "size");
    if (size && size->type == J_NUM) x->size = size->num;
    x->flags = (uint8_t)((json_true(v, "dir") ? TC_DIR : 0) | (secret ? TC_SECRET : 0));
    int nc = 0;
    for (const J *c = json_first(v, "choices"); c; c = c->next) nc += c->type == J_STR;
    const char **ch = nc ? (const char **)amem(t, r->mem, (uint32_t)nc * sizeof(char *)) : 0;
    if (ch) {
        int k = 0;
        for (const J *c = json_first(v, "choices"); c; c = c->next) {
            if (c->type == J_STR) ch[k++] = adup(t, r->mem, c->str);
        }
        x->choices = ch;
        x->nchoices = nc;
    }
}

// The rows of a list as the board gives them, in the memory of `mem`. `of`: "path=/SD", "entry=e0-1", "" none. 0 ok, else the status.
static int rows_of(Term *t, const char *list, const char *of, Arena *mem, TcList *out)
{
    Rows r = { 0, 0, 0, list, mem, false, false };
    char path[700];
    char *end = path + sizeof(path);
    if (!strcmp(list, "files") && !strcmp(of, "path=/")) {
        r.media_dirs = true;
        copy(path, sizeof(path), "/v1/list/media");
    } else if (!strcmp(list, "lists")) {
        copy(path, sizeof(path), "/v1/list");
    } else if (!strcmp(list, "states")) {
        copy(path, sizeof(path), "/v1/state");
    } else {
        copy(path, sizeof(path), "/v1/list/");
        char *at = enc(path + 9, end, list);
        const char *eq = strchr(of, '=');
        if (eq && at + 2 + (eq - of) < end) {
            *at++ = '?';
            memcpy(at, of, (size_t)(eq - of) + 1);
            enc(at + (eq - of) + 1, end, eq + 1);
        }
    }
    const int rc = pages(t, path, !strcmp(list, "states") ? "state" : "items", add_row, &r);
    memset(out, 0, sizeof(*out));
    out->list = adup(t, mem, list);
    out->of = adup(t, mem, of);
    out->row = r.row;
    out->n = rc ? 0 : r.n;
    out->absent = rc != 0;
    t->cut = !rc && r.cut;
    return rc;
}

static void lists_reset(Term *t)
{
    t->nlists = 0;
    areset(t, &t->lists_mem);
    t->lists_at = now(t);
}

// A list the command code asks for. A board that has no such list, or does not give it, is "absent"; false: no answer at all.
static bool load_list(Term *t, const char *list, const char *of)
{
    TcList l;
    const int rc = rows_of(t, list, of, &t->lists_mem, &l);
    if (rc && rc != 400 && rc != 404 && rc != 405) return false;
    if (t->cut) {
        t->cut_seen = true;
        sayf(t, TA_HINT, "Only the first %d entries.", l.n);
    }
    int i = 0;
    while (i < t->nlists && (strcmp(t->list[i].list, l.list) || strcmp(t->list[i].of, l.of))) i++;
    if (i == LISTS_CAP) i = LISTS_CAP - 1;
    t->list[i] = l;
    if (i == t->nlists) t->nlists++;
    return true;
}

static TcBoard board_of(Term *t)
{
    TcBoard b = { t->op, t->nops, t->list, t->nlists, t->cwd, 0 };
    return b;
}

static void show_row(Term *t, const char *list, const TcRow *r)
{
    char s[360];
    tc_row_line(list, r, s, sizeof(s));
    say(t, TA_NORMAL, s);
}

static int show(Term *t, const char *list, const char *of)
{
    TcList l;
    if (rows_of(t, list, of, &t->lists_mem, &l)) {
        say(t, TA_ERR, t->err);
        return END_FAILED;
    }
    const bool cut = t->cut;
    if (!l.n && !cut) say(t, TA_NORMAL, !strcmp(list, "files") ? "The folder is empty." : "The list is empty.");
    for (int i = 0; i < l.n && !stopping(t); i++) show_row(t, list, &l.row[i]);
    if (cut) sayf(t, TA_HINT, "Only the first %d entries.", l.n);
    return END_OK;
}

// ---- operations ------------------------------------------------------------------------------------------------------------------------
static void add_op(Term *t, const J *v, void *)
{
    if (t->nops >= OPS_CAP || !json_str(v, "name")[0]) return;
    TcOp *o = &t->op[t->nops];
    memset(o, 0, sizeof(*o));
    o->name = adup(t, &t->fixed, json_str(v, "name"));
    o->title = adup(t, &t->fixed, json_str(v, "title"));
    o->help = adup(t, &t->fixed, json_str(v, "help"));
    o->word = adup(t, &t->fixed, json_str(v, "word"));
    o->flags = (uint8_t)((json_true(v, "asks") ? TC_ASKS : 0) | (json_true(v, "job") ? TC_JOB : 0) | (json_get(v, "title") ? 0 : TC_BARE));
    int n = 0;
    for (const J *a = json_first(v, "args"); a && n <= TC_ARGS; a = a->next) n++;
    TcArg *args = n ? (TcArg *)amem(t, &t->fixed, (uint32_t)n * sizeof(TcArg)) : 0;
    if (n && !args) return;
    int i = 0;
    for (const J *a = json_first(v, "args"); a && i < n; a = a->next, i++) {
        TcArg *x = &args[i];
        memset(x, 0, sizeof(*x));
        x->name = adup(t, &t->fixed, json_str(a, "name"));
        x->type = adup(t, &t->fixed, json_str(a, "type"));
        x->lo = (int32_t)json_num(a, "min");
        x->hi = (int32_t)json_num(a, "max");
        x->opt = json_true(a, "optional");
        int nl = 0;
        for (const J *l = json_first(a, "labels"); l; l = l->next) nl += l->type == J_STR;
        const char **lab = nl ? (const char **)amem(t, &t->fixed, (uint32_t)nl * sizeof(char *)) : 0;
        if (lab) {
            int k = 0;
            for (const J *l = json_first(a, "labels"); l; l = l->next) {
                if (l->type == J_STR) lab[k++] = adup(t, &t->fixed, l->str);
            }
            x->labels = lab;
            x->nlabels = nl;
        }
    }
    o->args = args;
    o->nargs = n;
    t->nops++;
}

// ---- panels ------------------------------------------------------------------------------------------------------------------------------
struct Panels { Panel p[NPANEL]; int n; };
static void add_panel(Term *, const J *v, void *user)
{
    Panels *s = (Panels *)user;
    if (s->n >= NPANEL) return;
    Panel *p = &s->p[s->n++];
    cells(json_str(v, "title"), p->title, sizeof(p->title));
    for (const J *r = json_first(v, "rows"); r && p->n < PROW; r = r->next) {
        cells(json_str(r, "label"), p->row[p->n].label, sizeof(p->row[0].label));
        const J *val = json_get(r, "value");
        char num[24];
        const char *s2 = "-";
        if (val && val->type == J_STR) s2 = val->str;
        else if (val && val->type == J_NUM) snprintf(num, sizeof(num), "%d", (int)val->num), s2 = num;
        cells(s2, p->row[p->n].value, sizeof(p->row[0].value));
        p->n++;
    }
}

static void panels(Term *t)
{
    Panels *s = (Panels *)take(t, sizeof(Panels));
    if (!s) return;
    memset(s, 0, sizeof(*s));
    if (!pages(t, "/v1/list/panels", "items", add_panel, s)) {
        lock(t);
        if (s->n != t->npanel || memcmp(s->p, t->panel, sizeof(s->p))) {
            memcpy(t->panel, s->p, sizeof(s->p));
            t->npanel = s->n;
            t->rev++;
        }
        unlock(t);
    }
    give(t, s);
}

// ---- the state: the open question and the jobs ----------------------------------------------------------------------------------------------
static bool over(const Job *j) { return !strcmp(j->phase, "done") || !strcmp(j->phase, "failed") || !strcmp(j->phase, "cancelled"); }
static int number(const char *id)
{
    int n = 0;
    for (; *id; id++) {
        if (*id >= '0' && *id <= '9') n = n * 10 + (*id - '0');
    }
    return n;
}

static bool snapshot(Term *t, Snap *s)
{
    memset(s, 0, sizeof(*s));
    Doc d;
    if (!get(t, "/v1/ui/state", &d)) return false;
    const J *q = json_get(d.root, "dialog");
    if (q && q->type == J_OBJ) {
        copy(s->qid, sizeof(s->qid), json_str(q, "q"));
        copy(s->qtext, sizeof(s->qtext), json_str(q, "text"));
        for (const J *c = json_first(q, "choices"); c && s->nchoice < 6; c = c->next, s->nchoice++) {
            copy(s->choice[s->nchoice].id, sizeof(s->choice[0].id), json_str(c, "id"));
            copy(s->choice[s->nchoice].label, sizeof(s->choice[0].label), json_str(c, "label"));
        }
    }
    for (const J *j = json_first(d.root, "jobs"); j; j = j->next) {
        if (s->njob == JOBS) {                                   // more than the board has slots; they are not listed in the order of their numbers
            memmove(s->job, s->job + 1, (JOBS - 1) * sizeof(Job));
            s->njob--;
        }
        Job *x = &s->job[s->njob++];
        copy(x->id, sizeof(x->id), json_str(j, "id"));
        copy(x->title, sizeof(x->title), json_str(j, "title"));
        copy(x->step, sizeof(x->step), json_str(j, "step"));
        copy(x->phase, sizeof(x->phase), json_str(j, "phase"));
        x->done = json_num(j, "done");
        x->total = json_num(j, "total");
        x->cancelable = json_true(j, "cancelable");
        const J *r = json_get(j, "result");
        x->ok = json_true(r, "ok");
        copy(x->text, sizeof(x->text), json_str(r, "text"));
    }
    const J *st = json_get(d.root, "status");
    copy(s->note, sizeof(s->note), json_str(st, "text"));
    s->bad = json_true(st, "bad");
    s->ok = true;
    done(t, &d);
    return true;
}

static void job_panel(Term *t, const Job *j)
{
    Job none;
    if (!j) {
        memset(&none, 0, sizeof(none));
        j = &none;
    }
    lock(t);
    if (memcmp(&t->show, j, sizeof(*j))) {
        t->show = *j;
        t->rev++;
    }
    unlock(t);
}

// ---- questions: the base's popup asks and takes the answer (T324 D10); the log says what was asked and how it ended --------------------------------
static void asked(Term *t, const char *qid, const char *text)
{
    if (!qid[0] || !strcmp(qid, t->qseen)) return;
    copy(t->qseen, sizeof(t->qseen), qid);
    t->qopen = t->asked = true;
    t->qchoice[0] = 0;
    t->nqlabel = 0;
    sayf(t, TA_HINT, "Asked: %s", text);
}
static void answered(Term *t, const char *choice)
{
    if (!t->qopen) return;
    t->qopen = false;
    copy(t->qchoice, sizeof(t->qchoice), choice);
    const char *label = choice;
    for (int i = 0; i < t->nqlabel; i++) {
        if (!strcmp(t->qlabel[i].id, choice)) label = t->qlabel[i].label;
    }
    if (choice[0]) sayf(t, TA_HINT, "Answer: %s", label);
    else say(t, TA_HINT, "The question is closed.");
}

// What the board says by itself (api->svc->event)
static void events(Term *t)
{
    char ev[640];
    for (int i = 0; i < 24; i++) {
        if (t->port.event(t->port.user, ev, sizeof(ev)) <= 0) return;
        J nodes[48];
        const J *v = json_parse(ev, nodes, 48);
        if (!v) continue;
        const char *kind = json_str(v, "t");
        if (!strcmp(kind, "ask")) {
            asked(t, json_str(v, "q"), json_str(v, "text"));
        } else if (!strcmp(kind, "closed")) {
            if (!strcmp(json_str(v, "q"), t->qseen)) answered(t, json_str(v, "choice"));
        } else if (!strcmp(kind, "toast")) {
            if (!t->busy && json_str(v, "text")[0]) tell(t, json_true(v, "bad") ? TA_ERR : TA_HINT, json_str(v, "text"));
        } else if (!strcmp(kind, "job")) {
            // a job somebody else started: how it ended is told once
            const char *p = json_str(v, "phase"), *id = json_str(v, "job");
            if (!t->busy && (!strcmp(p, "done") || !strcmp(p, "failed") || !strcmp(p, "cancelled")) && strcmp(id, t->own_job) && strcmp(id, t->told) && json_str(v, "text")[0]) {
                copy(t->told, sizeof(t->told), id);
                tell(t, json_true(v, "ok") ? TA_NORMAL : TA_ERR, json_str(v, "text"));
            }
        }
    }
}

// the question of a state: told when it is new, and its answers' names kept for the log
static void question(Term *t, const Snap *s)
{
    if (!s->qid[0]) return;
    asked(t, s->qid, s->qtext);
    if (!strcmp(s->qid, t->qseen)) {
        memcpy(t->qlabel, s->choice, sizeof(t->qlabel));
        t->nqlabel = s->nchoice;
    }
}

static bool take_cancel(Term *t)
{
    lock(t);
    const bool c = t->cancel;
    t->cancel = false;
    if (c) t->stopped = true;
    unlock(t);
    return c;
}

// POST /v1/ui/intent {"do":"cancel"}; the service refuses it while a question is open (the popup has the keys then)
static bool cancel_job(Term *t, const char *id)
{
    char body[64];
    snprintf(body, sizeof(body), "{\"do\":\"cancel\",\"job\":\"%s\"}", id);
    Doc d;
    if (!ask(t, "POST", "/v1/ui/intent", body, &d)) return false;
    const bool ok = !strcmp(json_str(d.root, "r"), "taken");
    if (!ok) words(t, d.root, d.status);
    done(t, &d);
    return ok;
}

// ---- a call (session.rs call and follow) ---------------------------------------------------------------------------------------------------
struct Called { int status; char msg[240], q[24], job[12]; uint8_t data[256]; int ndata; };

static void base64(const char *s, uint8_t *o, int cap, int *n)
{
    uint32_t acc = 0, bits = 0;
    *n = 0;
    for (; *s; s++) {
        const char c = *s;
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) continue;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (*n < cap) o[(*n)++] = (uint8_t)(acc >> bits);
        }
    }
}

static void hexdump(Term *t, const uint8_t *p, int n)
{
    for (int at = 0; at < n; at += 16) {
        char h[49] = "", a[17] = "";
        for (int i = 0; i < 16 && at + i < n; i++) {
            const uint8_t b = p[at + i];
            snprintf(h + strlen(h), sizeof(h) - strlen(h), "%s%02x", i ? " " : "", b);
            a[i] = b >= 32 && b < 127 ? (char)b : '.';
            a[i + 1] = 0;
        }
        sayf(t, TA_NORMAL, "%04x  %-47s  %s", at, h, a);
    }
}

// the highest job number of a state: the board uses its slots again, so the last of the list need not be the newest
static int newest(const Snap *s)
{
    int best = 0;
    for (int i = 0; i < s->njob; i++) {
        if (number(s->job[i].id) > best) best = number(s->job[i].id);
    }
    return best;
}

static int follow(Term *t, const TcOp *op, const Called *c)
{
    const int old = newest(&t->before);
    char job[12];
    copy(job, sizeof(job), c->job);
    const uint32_t settle = (op->flags & TC_JOB) ? 3000 : 1200;
    bool seen = false;
    int misses = 0;
    uint32_t quiet = now(t), drew = 0;
    t->asked = false;
    for (;;) {
        if (stopping(t)) return END_OK;
        events(t);
        if (!snapshot(t, &t->snap)) {
            if (++misses > 3) {
                say(t, TA_ERR, t->err);
                return END_FAILED;
            }
            t->port.sleep(t->port.user, 300);
            continue;
        }
        misses = 0;
        const Snap *s = &t->snap;
        question(t, s);
        if (s->qid[0]) {
            quiet = now(t);
        } else if (t->qopen) {
            events(t);                                           // how it was answered
            answered(t, "");
        }
        if (!job[0] && t->before.ok) {                       // without the state from before, an old job could pass for this one
            int best = old;
            for (int i = 0; i < s->njob; i++) {
                if (number(s->job[i].id) > best) {
                    best = number(s->job[i].id);
                    copy(job, sizeof(job), s->job[i].id);
                }
            }
        }
        const Job *j = 0;
        for (int i = 0; job[0] && i < s->njob; i++) {
            if (!strcmp(s->job[i].id, job)) j = &s->job[i];
        }
        const bool stop = take_cancel(t);
        if (j) {
            seen = true;
            quiet = now(t);
            copy(t->own_job, sizeof(t->own_job), j->id);
            job_panel(t, over(j) ? 0 : j);
            if (over(j)) {
                const int tone = !strcmp(j->phase, "cancelled") ? TA_HINT : j->ok ? TA_NORMAL : TA_ERR;      // what the person cancelled is no error
                if (j->text[0]) say(t, tone, j->text);
                else sayf(t, tone, "%s: %s", j->title, j->phase);
                return j->ok ? END_OK : END_FAILED;
            }
            if (stop && !cancel_job(t, j->id)) say(t, TA_ERR, t->err);
        } else if (seen) {
            say(t, TA_HINT, "The job is over; the board does not say how it ended.");
            return END_FAILED;
        } else if (!s->qid[0] && now(t) - quiet > settle) {
            const bool fresh = s->note[0] && strcmp(s->note, t->before.note);
            if (t->asked && !t->qchoice[0] && !fresh) {
                // how it was answered did not come through: nothing is claimed
            } else if (t->asked && (!strcmp(t->qchoice, "no") || !strcmp(t->qchoice, "cancel")) && !fresh) {
                say(t, TA_NORMAL, "Not done.");
            } else {
                say(t, fresh && s->bad ? TA_ERR : TA_NORMAL, fresh ? s->note : !t->asked && c->msg[0] ? c->msg : "Done.");
            }
            return fresh && s->bad ? END_FAILED : END_OK;
        } else if (stop) {
            say(t, TA_HINT, "Not waiting any longer.");
            return END_FAILED;
        }
        if (now(t) - drew > 1000) {
            drew = now(t);
            panels(t);
        }
        t->port.sleep(t->port.user, 300);
    }
}

static int call(Term *t, const TcOp *op, const char *args)
{
    const bool leaves = tc_leaves(op->name);
    memset(&t->before, 0, sizeof(t->before));
    events(t);
    if (!snapshot(t, &t->before) && ((op->flags & (TC_ASKS | TC_JOB)) || leaves)) {
        sayf(t, TA_ERR, "%s Nothing was sent to the board.", t->err);
        return END_FAILED;
    }
    if (strlen(args) > BODY_MAX) {
        say(t, TA_ERR, "This line is too long for the board.");
        return END_FAILED;
    }
    if (leaves) sayf(t, TA_HINT, "%s. Waiting for it ...", op->title[0] ? op->title : op->name);
    char path[160];
    copy(path, sizeof(path), "/v1/ops/");
    enc(path + 8, path + sizeof(path), op->name);
    Doc d;
    if (!ask(t, "POST", path, args, &d)) {
        say(t, TA_ERR, t->err);
        return END_FAILED;
    }
    if (d.status != 200 && d.status != 202) {
        words(t, d.root, d.status);
        done(t, &d);
        say(t, TA_ERR, t->err);
        return END_FAILED;
    }
    Called *c = (Called *)take(t, sizeof(Called));
    if (!c) {
        done(t, &d);
        say(t, TA_ERR, "Not enough memory.");
        return END_FAILED;
    }
    memset(c, 0, sizeof(*c));
    c->status = d.status;
    copy(c->msg, sizeof(c->msg), json_str(d.root, "msg")[0] ? json_str(d.root, "msg") : json_str(d.root, "why"));
    copy(c->q, sizeof(c->q), json_str(d.root, "q"));
    copy(c->job, sizeof(c->job), json_str(d.root, "job"));
    base64(json_str(d.root, "data"), c->data, sizeof(c->data), &c->ndata);
    done(t, &d);
    if (leaves) {                                                // the other program needs a moment; asked at once, this one would still answer
        for (int i = 0; i < 10 && !stopping(t); i++) t->port.sleep(t->port.user, 100);
    }
    int end = END_OK;
    if (!c->q[0] && c->status != 202 && !c->job[0] && !(op->flags & TC_JOB)) {
        if (c->msg[0] || !c->ndata) say(t, TA_NORMAL, c->msg[0] ? c->msg : "Done.");
        hexdump(t, c->data, c->ndata);
    } else {
        end = follow(t, op, c);
    }
    give(t, c);
    return end;
}

// ---- a line -------------------------------------------------------------------------------------------------------------------------------
static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

// * or ? in a name: one call for each file. Where the operation asks, the board asks for each.
static void several(Term *t, const TcCall *c)
{
    char pattern[256], dir[256], of[264];
    copy(pattern, sizeof(pattern), c->v[c->wild].text);
    copy(dir, sizeof(dir), pattern);
    char *slash = strrchr(dir, '/');
    if (slash) *(slash == dir ? slash + 1 : slash) = 0;
    snprintf(of, sizeof(of), "path=%s", dir);
    TcList l;
    if (rows_of(t, "files", of, &t->lists_mem, &l)) {
        say(t, TA_ERR, t->err);
        return;
    }
    if (t->cut) {
        sayf(t, TA_ERR, "Only the first %d entries. Nothing was done.", l.n);
        return;
    }
    int hits = 0, started = 0;
    for (int i = 0; i < l.n; i++) hits += !(l.row[i].flags & TC_DIR) && tc_match(base_name(pattern), l.row[i].name);
    if (!hits) {
        sayf(t, TA_ERR, "No file in %s matches %s.", dir, base_name(pattern));
        return;
    }
    if (hits > 1) sayf(t, TA_NORMAL, "%d files match.", hits);
    t->stopped = false;
    for (int i = 0; i < l.n && !stopping(t); i++) {
        if ((l.row[i].flags & TC_DIR) || !tc_match(base_name(pattern), l.row[i].name)) continue;
        char full[320], args[BODY_MAX + 8];
        snprintf(full, sizeof(full), "%s%s%s", dir, dir[1] ? "/" : "", l.row[i].name);
        if (tc_json(c, c->wild, full, args, sizeof(args)) < 0) {
            say(t, TA_ERR, "This line is too long for the board.");
            return;
        }
        if (take_cancel(t) || t->stopped) {
            sayf(t, TA_HINT, "Stopped. %d of %d files were not started.", hits - started, hits);
            return;
        }
        started++;
        call(t, c->op, args);
    }
}

static void set_prompt(Term *t)
{
    lock(t);
    snprintf(t->prompt, sizeof(t->prompt), "%s:%s> ", t->word, t->cwd);
    t->rev++;
    unlock(t);
}

static void help_line(void *u, const char *s)
{
    Term *t = (Term *)u;
    int hang = 0;
    while (s[hang] == ' ') hang++;
    if (hang == 4 && strlen(s) > 22) hang = 22;                   // the description's column
    lock(t);
    wrap_locked(t, TA_NORMAL, s, hang);
    unlock(t);
}

// Each part of the path as the listing spells it, where it matches without regard to case ("/Usb0" -> "/USB0"). A part the listing does not have stays as typed.
static void spell(Term *t, char *path, int cap)
{
    char out[256] = "/";
    for (const char *s = path; *s;) {
        while (*s == '/') s++;
        const int n = (int)strcspn(s, "/");
        if (!n) break;
        char part[128], of[264];
        snprintf(part, sizeof(part), "%.*s", n, s);
        s += n;
        snprintf(of, sizeof(of), "path=%s", out);
        TcList l;
        const char *name = 0;
        if (!rows_of(t, "files", of, &t->lists_mem, &l)) {
            for (int i = 0; i < l.n; i++) {
                const char *r = l.row[i].name;
                if (!(l.row[i].flags & TC_DIR)) continue;
                int k = 0;
                while (r[k] && part[k] && (r[k] | 32) == (part[k] | 32)) k++;
                if (r[k] || part[k]) continue;
                if (!name || !strcmp(r, part)) name = r;
            }
        }
        const size_t len = strlen(out);
        snprintf(out + len, sizeof(out) - len, "%s%s", len > 1 ? "/" : "", name ? name : part);
    }
    copy(path, cap, out);
}

// without the slash at the end that a folder may be typed with
static void folder(char *p)
{
    int n = (int)strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
}

static void own(Term *t, const TcCall *c)
{
    const char *w = c->own;
    const char *a = c->n > 0 ? c->v[0].text : 0, *b = c->n > 1 ? c->v[1].text : 0;
    if (!strcmp(w, "/exit")) {
        t->port.close(t->port.user);
    } else if (!strcmp(w, "/clear")) {
        lock(t);
        t->head = t->count = t->scroll = 0;
        t->rev++;
        unlock(t);
    } else if (!strcmp(w, "/help")) {
        const TcBoard bd = board_of(t);
        const uint32_t from = t->pushed;
        if (!tc_help(&bd, a ? a : "", help_line, t)) sayf(t, TA_ERR, "There is no command %s. /help lists them.", a ? a : "");
        lock(t);                                              // the log shows the text from its first line
        const int n = (int)(t->pushed - from), h = t->page + 1;
        if (n > h) t->scroll = (n < t->count ? n : t->count) - h;
        t->rev++;
        unlock(t);
    } else if (!strcmp(w, "!pwd")) {
        say(t, TA_NORMAL, t->cwd);
    } else if (!strcmp(w, "/media")) {
        show(t, "media", "");
    } else if (!strcmp(w, "/get")) {
        if (!a) {
            show(t, "settings", "");
            return;
        }
        TcList l;
        if (rows_of(t, "settings", "", &t->lists_mem, &l)) {
            say(t, TA_ERR, t->err);
            return;
        }
        int hit = 0;
        for (int i = 0; i < l.n; i++) {
            if (!strcmp(l.row[i].id, a)) show_row(t, "settings", &l.row[i]), hit++;
        }
        if (t->cut) sayf(t, TA_HINT, "Only the first %d entries.", l.n);
        if (!hit) sayf(t, TA_ERR, "There is no setting \"%s\". /get shows them.", a);
    } else if (!strcmp(w, "/list")) {
        const char *list = a ? a : "lists";
        char of[300] = "", path[256];
        if (!strcmp(list, "files")) {
            if (!tc_path(t->cwd, b ? b : ".", path, sizeof(path))) strcpy(path, "/");
            folder(path);
            snprintf(of, sizeof(of), "path=%s", path);
        } else if (b && strchr(b, '=')) {
            copy(of, sizeof(of), b);
        } else if (b) {
            const char *id = b;
            TcList m;
            if (!rows_of(t, "menu", "", &t->lists_mem, &m)) {
                for (int i = 0; i < m.n; i++) {
                    const char *x = m.row[i].name, *y = b;
                    while (*x && (*x | 32) == (*y | 32)) x++, y++;
                    if (!*x && !*y) {
                        id = m.row[i].id;
                        break;
                    }
                }
            }
            snprintf(of, sizeof(of), "entry=%s", id);
        }
        show(t, list, of);
    } else if (!strcmp(w, "/state")) {
        if (!a) {
            show(t, "states", "");
            return;
        }
        char path[200];
        copy(path, sizeof(path), "/v1/state/");
        enc(path + 10, path + sizeof(path), a);
        Doc d;
        if (!get(t, path, &d)) {
            say(t, TA_ERR, t->err);
            return;
        }
        Rows r = { 0, 0, 0, "states", &t->lists_mem, false, false };
        add_row(t, d.root, &r);
        done(t, &d);
        for (int i = 0; i < r.n; i++) show_row(t, "states", &r.row[i]);
    } else if (!strcmp(w, "/cancel")) {
        if (!snapshot(t, &t->snap)) {
            say(t, TA_ERR, t->err);
            return;
        }
        for (int i = t->snap.njob - 1; i >= 0; i--) {
            const Job *j = &t->snap.job[i];
            if (over(j)) continue;
            if (cancel_job(t, j->id)) sayf(t, TA_HINT, "Cancelled: %s", j->title);
            else say(t, TA_ERR, t->err);
            return;
        }
        say(t, TA_HINT, "No job is running.");
    } else if (!strcmp(w, "!cd")) {
        char to[256];
        copy(to, sizeof(to), a ? a : "/");
        folder(to);
        if (strcmp(to, "/")) {
            spell(t, to, sizeof(to));
            char of[264];
            snprintf(of, sizeof(of), "path=%s", to);
            TcList l;
            if (rows_of(t, "files", of, &t->lists_mem, &l)) {
                say(t, TA_ERR, t->err);
                return;
            }
        }
        copy(t->cwd, sizeof(t->cwd), to);
        set_prompt(t);
    } else if (!strcmp(w, "!ls")) {
        char p[256], of[264];
        copy(p, sizeof(p), a ? a : t->cwd);
        folder(p);
        snprintf(of, sizeof(of), "path=%s", p);
        show(t, "files", of);
    } else {
        sayf(t, TA_ERR, "This terminal does not know %s.", w);
    }
}

static void history_add(Term *t, const char *s)
{
    lock(t);
    const int last = t->hn ? (t->hfirst + t->hn - 1) % TERM_HISTORY : -1;
    if (last < 0 || strcmp(t->hist[last], s)) {
        if (t->hn < TERM_HISTORY) {
            copy(t->hist[(t->hfirst + t->hn++) % TERM_HISTORY], TC_LINE, s);
        } else {
            copy(t->hist[t->hfirst], TC_LINE, s);
            t->hfirst = (t->hfirst + 1) % TERM_HISTORY;
        }
    }
    t->hpos = t->hn;
    unlock(t);
}

static void run_line(Term *t, const char *line)
{
    lists_reset(t);
    t->cut_seen = false;
    TcCall *c = &t->call;
    bool failed = false;
    for (int i = 0; i < 8; i++) {
        const TcBoard bd = board_of(t);
        if (tc_parse(&bd, line, c) != TC_NEED) break;
        if (!load_list(t, c->need, c->of)) {
            failed = true;
            break;
        }
    }
    char masked[TC_LINE + 64];
    const TcBoard bd = board_of(t);
    tc_mask(&bd, line, masked, sizeof(masked));
    sayf(t, TA_ECHO, "> %s", masked);
    if (!tc_has_secret(&bd, line)) history_add(t, line);          // a line with a password goes into no history
    if (failed || c->kind == TC_NEED) {
        say(t, TA_ERR, t->err);
        return;
    }
    if (c->kind == TC_ERROR) {
        say(t, TA_ERR, c->msg);
    } else if (c->kind == TC_OWN) {
        own(t, c);
    } else if (c->kind == TC_CALL) {
        if (t->cut_seen && (c->op->flags & TC_ASKS)) {            // a name looked up in part of a list may not be the only one
            say(t, TA_ERR, "The list is not whole. Nothing was done.");
        } else if (c->wild >= 0) {
            several(t, c);
        } else {
            char args[BODY_MAX + 8];
            if (tc_json(c, -1, 0, args, sizeof(args)) < 0) say(t, TA_ERR, "This line is too long for the board.");
            else call(t, c->op, args);
        }
    }
    job_panel(t, 0);
}
static void exec(Term *t, const char *line)
{
    run_line(t, line);
    lists_reset(t);                                               // a long list is not kept while nothing is typed
}

// ---- Tab ---------------------------------------------------------------------------------------------------------------------------------
static void complete(Term *t, const char *line)
{
    if (now(t) - t->lists_at > 10000) lists_reset(t);
    TcComp *o = &t->comp;
    int kind = TC_NOTHING;
    for (int i = 0; i < 8; i++) {
        const TcBoard bd = board_of(t);
        kind = tc_complete(&bd, line, o);
        if (kind != TC_WANT) break;
        if (!load_list(t, o->need, o->of)) return;
    }
    if (kind != TC_DONE) return;
    lock(t);
    const bool same = (int)strlen(line) == t->cur && !strncmp(t->line, line, (size_t)t->cur);      // nothing typed meanwhile
    if (same) {
        char next[TC_LINE];
        const char *rest = t->line + t->cur;
        const int ol = (int)strlen(o->line);
        while (*rest == ' ' && ol && o->line[ol - 1] == ' ') rest++;          // the completion ends with a blank itself
        const int at = (int)strlen(o->line);
        snprintf(next, sizeof(next), "%s%s", o->line, rest);
        strcpy(t->line, next);
        t->len = (int)strlen(next);
        t->cur = at < t->len ? at : t->len;
        t->rev++;
    }
    unlock(t);
    if (!same) return;
    // two or more: they are listed in columns
    int col = 0;
    for (int i = 0; i < o->n; i++) {
        const int w = (int)strlen(o->cand[i]) + (o->dir[i] ? 1 : 0);
        if (w > col) col = w;
    }
    col += 2;
    const int per = LOG_W / col > 0 ? LOG_W / col : 1;
    char row[400] = "";
    for (int i = 0; i < o->n; i++) {
        char one[200];
        snprintf(one, sizeof(one), "%s%s", o->cand[i], o->dir[i] ? "/" : "");
        const int n = (int)strlen(row);
        snprintf(row + n, sizeof(row) - (size_t)n, "%-*s", col, one);
        if ((i + 1) % per == 0 || i + 1 == o->n) {
            say(t, TA_NORMAL, row);
            row[0] = 0;
        }
    }
    if (o->total > o->n) sayf(t, TA_NORMAL, "... and %d more", (int)(o->total - o->n));
}

// ---- the application's task ---------------------------------------------------------------------------------------------------------------
static bool connect(Term *t)
{
    Doc d;
    if (!get(t, "/v1/ui/hello", &d)) {
        tell(t, TA_ERR, t->err);
        return false;
    }
    const bool host = !strcmp(json_str(d.root, "app"), "host");
    const char *name = json_str(d.root, "name"), *ver = json_str(d.root, "version");
    snprintf(t->title, sizeof(t->title), "%s%s%s", host ? "Host" : name[0] ? name : "a core", ver[0] ? " " : "", ver);
    int n = 0;
    for (; !host && name[n] && name[n] != ' ' && n < (int)sizeof(t->word) - 1; n++) t->word[n] = (char)(name[n] >= 'A' && name[n] <= 'Z' ? name[n] + 32 : name[n]);
    t->word[n] = 0;
    if (!n) copy(t->word, sizeof(t->word), host ? "host" : "core");
    done(t, &d);
    t->nops = 0;                                                  // a try that failed left its operations behind
    memset(&t->settings_kept, 0, sizeof(t->settings_kept));
    areset(t, &t->fixed);
    const int rc = pages(t, "/v1/ops", "ops", add_op, 0);
    if (rc && rc != 404 && rc != 405) {
        say(t, TA_ERR, t->err);
        return false;
    }
    rows_of(t, "settings", "", &t->fixed, &t->settings_kept);
    events(t);                                                   // opens the service's client: what happens from now on is seen
    set_prompt(t);
    lock(t);
    t->ready = true;
    unlock(t);
    sayf(t, TA_NORMAL, "Connected: %s", t->title);
    say(t, TA_HINT, "/help lists the commands, CTRL or TAB completes, <- on an empty line leaves.");
    panels(t);
    return true;
}

void term_step(Term *t)
{
    char line[TC_LINE];
    if (!t->ready) {
        if (t->polled && now(t) - t->polled < 3000) return;
        t->polled = now(t) | 1;
        connect(t);
        return;
    }
    lock(t);
    const bool have = t->qn > 0, tab = !have && t->tabreq;
    if (have) {
        strcpy(line, t->queue[0]);
        memmove(t->queue[0], t->queue[1], (size_t)(--t->qn) * TC_LINE);
        t->busy = true;
        t->cancel = false;
        t->rev++;
    } else if (tab) {
        strcpy(line, t->tabline);
        t->busy = true;
    }
    unlock(t);
    if (have || tab) {
        if (have) {
            char *s = line;
            while (*s == ' ') s++;
            for (int n = (int)strlen(s); n && s[n - 1] == ' ';) s[--n] = 0;
            exec(t, s);
        } else {
            complete(t, line);
        }
        lock(t);
        t->busy = false;
        if (tab) t->tabreq = false;
        else t->cancel = false;
        t->rev++;
        unlock(t);
        t->polled = 0;
        return;
    }
    events(t);
    if (take_cancel(t)) {                                          // RUN/STOP with nothing typed here: the job that runs
        memset(&t->call, 0, sizeof(t->call));
        t->call.kind = TC_OWN;
        t->call.own = "/cancel";
        own(t, &t->call);
    }
    if (t->polled && now(t) - t->polled < 1000) return;
    t->polled = now(t) | 1;
    if (snapshot(t, &t->snap)) {
        question(t, &t->snap);
        if (!t->snap.qid[0]) {
            events(t);                                              // how it was answered, if the board said it by now
            answered(t, "");
        }
        const Job *j = 0;
        for (int i = 0; i < t->snap.njob; i++) {
            if (!over(&t->snap.job[i])) j = &t->snap.job[i];
        }
        job_panel(t, j);
    }
    panels(t);
}

// ---- keys (the menu's task) -------------------------------------------------------------------------------------------------------------
static int back1(const char *s, int i)
{
    if (i > 0) i--;
    while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    return i;
}
static int next1(const char *s, int i, int len)
{
    if (i < len) i++;
    while (i < len && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}
static void erase(Term *t, int from, int to)
{
    memmove(t->line + from, t->line + to, (size_t)(t->len - to + 1));
    t->len -= to - from;
    t->cur = from;
}
static void insert(Term *t, char c)
{
    if (t->len >= TC_LINE - 1) return;
    memmove(t->line + t->cur + 1, t->line + t->cur, (size_t)(t->len - t->cur + 1));
    t->line[t->cur++] = c;
    t->len++;
}
static void set_line(Term *t, const char *s)
{
    copy(t->line, TC_LINE, s);
    t->len = t->cur = (int)strlen(t->line);
}
static bool is_word(const char *s, const char *w)
{
    while (*s == ' ') s++;
    while (*w && (*s | 32) == (*w | 32)) s++, w++;
    while (*s == ' ') s++;
    return !*w && !*s;
}

void term_key(Term *t, int k)
{
    bool close = false;
    lock(t);
    if (k >= 0x20 && k < 0x7F && k != TK_LARROW) {
        insert(t, (char)k);
    } else if (k == TK_RETURN) {
        if (is_word(t->line, "/exit")) {
            close = true;
        } else if (t->busy && is_word(t->line, "/cancel")) {
            t->cancel = true;
        } else if (t->len && !is_word(t->line, "")) {
            if (t->qn < QUEUE) strcpy(t->queue[t->qn++], t->line);
            else wrap_locked(t, TA_ERR, "Too many lines wait.", 0);
        }
        set_line(t, "");
        t->hpos = t->hn;
    } else if (k == TK_TAB || k == TK_CTRL) {
        if (t->ready && !t->busy && !t->tabreq && !t->qn) {
            memcpy(t->tabline, t->line, (size_t)t->cur);
            t->tabline[t->cur] = 0;
            t->tabreq = true;
        }
    } else if (k == TK_STOP) {                                      // cancels, or empties the line; it never closes
        if (t->busy || t->show.id[0]) t->cancel = true;
        else set_line(t, "");
    } else if (k == TK_LARROW || k == TK_ESC) {
        if (!t->len) close = true;
        else if (k == TK_ESC) set_line(t, "");
    } else if (k == TK_DEL) {
        if (t->cur) erase(t, back1(t->line, t->cur), t->cur);
    } else if (k == TK_DELETE) {
        if (t->cur < t->len) erase(t, t->cur, next1(t->line, t->cur, t->len));
    } else if (k == TK_INSERT) {
        const int at = t->cur;
        insert(t, ' ');
        t->cur = at;
    } else if (k == TK_LEFT) {
        t->cur = back1(t->line, t->cur);
    } else if (k == TK_RIGHT) {
        t->cur = next1(t->line, t->cur, t->len);
    } else if (k == TK_HOME) {
        t->cur = 0;
    } else if (k == TK_END) {
        t->cur = t->len;
    } else if (k == TK_UP) {
        if (t->hpos > 0) {
            if (t->hpos == t->hn) strcpy(t->saved, t->line);
            set_line(t, t->hist[(t->hfirst + --t->hpos) % TERM_HISTORY]);
        }
    } else if (k == TK_DOWN) {
        if (t->hpos < t->hn) {
            ++t->hpos;
            set_line(t, t->hpos == t->hn ? t->saved : t->hist[(t->hfirst + t->hpos) % TERM_HISTORY]);
        }
    } else if (k == TK_CLEAR) {
        t->head = t->count = t->scroll = 0;
    } else if (k == TK_PGUP || k == TK_CTRL_U) {
        t->scroll += t->page;
    } else if (k == TK_PGDN || k == TK_CTRL_D) {
        t->scroll = t->scroll > t->page ? t->scroll - t->page : 0;
    }
    t->rev++;
    unlock(t);
    if (close) t->port.close(t->port.user);
}

// ---- drawing (the menu's task) ---------------------------------------------------------------------------------------------------------------
static void put(Term *t, int row, int col, const char *s, int width)
{
    for (int i = 0; i < width && s[i] && col + i < TERM_COLS; i++) t->grid[row][col + i] = s[i];
}

static void rule(Term *t, int row)
{
    memset(t->grid[row], '-', TERM_COLS);
    t->grid[row][0] = t->grid[row][TERM_COLS - 1] = '+';
    t->gattr[row] = TA_SEP;
}

static void job_rows(Term *t, int row, int col, int w, int lines)
{
    const Job *j = &t->show;
    char s[100];
    if (!j->id[0]) {
        put(t, row, col, t->ready ? "no job" : "connecting", w);
        return;
    }
    int r = 0;
    cells(j->title, s, sizeof(s));
    put(t, row, col, s, w);
    if (j->total > 0 && ++r < lines) {
        int64_t done = j->done < 0 ? 0 : j->done > j->total ? j->total : j->done;
        const int pc = (int)(done * 100 / j->total), n = w > 7 ? w - 7 : 1, full = n * pc / 100;
        char bar[TERM_COLS];
        bar[0] = '[';
        for (int i = 0; i < n; i++) bar[1 + i] = i < full ? '#' : '.';
        bar[n + 1] = ']';
        bar[n + 2] = 0;
        snprintf(s, sizeof(s), "%s%3d%%", bar, pc);
        put(t, row + r, col, s, w);
    }
    if (j->step[0] && ++r < lines) {
        cells(j->step, s, sizeof(s));
        put(t, row + r, col, s, w);
    }
    if (j->cancelable && ++r < lines) put(t, row + r, col, "RUN/STOP cancels", w);
}

// D1: up to four beside each other, JOB the last; a second row of them only where the window has 40 rows. The height of the log's top border is the answer.
static int draw_panels(Term *t)
{
    const bool tall = t->rows >= 40;
    const int shown_max = tall ? 8 : 4;
    int n = t->npanel + 1;
    if (n > shown_max) n = shown_max;
    int content = 3;
    if (tall && n <= 4) {
        for (int i = 0; i < n - 1; i++) {
            if (t->panel[i].n > content) content = t->panel[i].n;
        }
    }
    int row = 0;
    for (int first_ = 0; first_ < n; first_ += 4) {
        const int here = n - first_ > 4 ? 4 : n - first_, room = TERM_COLS - 1 - here;
        rule(t, row);
        for (int k = 1; k <= content; k++) t->gattr[row + k] = TA_NORMAL;
        int col = 0;
        for (int i = 0; i < here; i++) {
            const int w = room / here + (i < room % here ? 1 : 0), at = first_ + i;
            const bool job = at == n - 1;
            const Panel *p = job ? 0 : &t->panel[at];
            char s[100];
            snprintf(s, sizeof(s), " %s ", job ? "JOB" : p->title);
            t->grid[row][col] = '+';
            put(t, row, col + 1, s, w);
            for (int k = 0; k <= content; k++) {
                if (k) t->grid[row + k][col] = '|';
            }
            if (job) {
                job_rows(t, row + 1, col + 2, w - 2, content);
            } else {
                int lw = 0;
                for (int k = 0; k < p->n && k < content; k++) {
                    const int l = (int)strlen(p->row[k].label);
                    if (l > lw) lw = l;
                }
                if (lw > (w - 2) / 2) lw = (w - 2) / 2;
                for (int k = 0; k < p->n && k < content; k++) {
                    const int at = lw ? lw + 1 : 0;
                    if ((int)strlen(p->row[k].label) <= lw && (int)strlen(p->row[k].value) <= w - 2 - at) {
                        put(t, row + 1 + k, col + 2, p->row[k].label, lw);
                        put(t, row + 1 + k, col + 2 + at, p->row[k].value, w - 2 - at);
                        continue;
                    }
                    char v[sizeof(p->row[0].value)];               // the value alone over the full width; still too long: cut with "..."
                    copy(v, sizeof(v), p->row[k].value);
                    if ((int)strlen(v) > w - 2 && w > 5) strcpy(v + w - 5, "...");
                    put(t, row + 1 + k, col + 2, v, w - 2);
                }
            }
            col += w + 1;
        }
        for (int k = 1; k <= content; k++) t->grid[row + k][TERM_COLS - 1] = '|';
        row += content + 1;
    }
    rule(t, row);
    return row;
}

void term_render(Term *t)
{
    lock(t);
    const int H = t->rows;
    for (int r = 0; r < H; r++) {
        memset(t->grid[r], ' ', TERM_COLS);
        t->grid[r][TERM_COLS] = 0;
        t->gattr[r] = TA_NORMAL;
    }
    const int top = draw_panels(t) + 1, bottom = H - 3, h = bottom - top;
    t->page = h > 1 ? h - 1 : 1;
    if (t->scroll > t->count - h) t->scroll = t->count > h ? t->count - h : 0;
    const int shown = t->count - t->scroll < h ? t->count - t->scroll : h;
    for (int i = 0; i < h; i++) {
        t->grid[top + i][0] = t->grid[top + i][TERM_COLS - 1] = '|';
    }
    for (int i = 0; i < shown; i++) {
        const LogLine *l = &t->log[(t->head + t->count - t->scroll - shown + i) % TERM_LOG];
        put(t, top + i, 2, l->text, LOG_W);
        t->gattr[top + i] = l->attr;
    }
    rule(t, bottom);
    char s[64] = "";
    if (t->scroll) snprintf(s, sizeof(s), " %d lines below (CTRL+D) ", t->scroll);
    else if (t->qn) snprintf(s, sizeof(s), t->qn == 1 ? " 1 line waits " : " %d lines wait ", t->qn);
    else if (t->busy) snprintf(s, sizeof(s), " working ");
    put(t, bottom, 2, s, TERM_COLS - 4);
    rule(t, H - 1);
    // the command line: the prompt, and as much of the line as keeps the cursor in sight
    char prompt[40], full[sizeof(t->prompt)];
    const int pl = cells(t->prompt[0] ? t->prompt : "> ", full, sizeof(full));
    if (pl < (int)sizeof(prompt)) strcpy(prompt, full);
    else snprintf(prompt, sizeof(prompt), "%.6s...%s", full, full + pl - 28);          // the end of a long folder
    int cur = 0;                                              // in cells
    {
        const TcBoard bd = { t->op, t->ready ? t->nops : 0, &t->settings_kept, t->ready && t->settings_kept.list ? 1 : 0, "/", 0 };
        // before "Connected" it is not known which commands take a password: nothing behind a /command is shown
        const char *w = t->line;
        while (*w == ' ') w++;
        const char *blank = !t->ready && *w == '/' ? strchr(w, ' ') : 0;
        const char *word = blank;
        while (word && *word == ' ') word++;
        if (word && *word) {
            snprintf(t->in_text, sizeof(t->in_text), "%.*s ****", (int)(blank - t->line), t->line);
            cur = (int)strlen(t->in_text);
        } else if (t->len && tc_has_secret(&bd, t->line)) {      // a password is not shown as it is typed
            tc_mask(&bd, t->line, t->in_text, sizeof(t->in_text));
            cur = (int)strlen(t->in_text);
        } else {
            strcpy(t->in_text, t->line);
            for (int i = 0; i < t->cur; i++) cur += ((unsigned char)t->line[i] & 0xC0) != 0x80;
        }
    }
    char c[TC_LINE + 8];
    const int n = cells(t->in_text, c, sizeof(c));
    const int room = TERM_COLS - 4 - (int)strlen(prompt);
    const int from = cur >= room ? cur - room + 1 : 0;
    const int row = H - 2;
    t->grid[row][0] = t->grid[row][TERM_COLS - 1] = '|';
    put(t, row, 2, prompt, LOG_W);
    if (from < n) put(t, row, 2 + (int)strlen(prompt), c + from, room);
    t->gattr[row] = TA_PROMPT;
    t->cx = 2 + (int)strlen(prompt) + cur - from;
    t->cy = row;
    t->drawn = t->rev;
    unlock(t);
}

int term_rows(const Term *t) { return t->rows; }
const char *term_line(const Term *t, int r) { return r >= 0 && r < t->rows ? t->grid[r] : ""; }
int term_attr(const Term *t, int r) { return r >= 0 && r < t->rows ? t->gattr[r] : (int)TA_NORMAL; }
void term_cursor(const Term *t, int *x, int *y) { *x = t->cx; *y = t->cy; }
uint32_t term_sig(const Term *t) { return t->rev; }

int term_log_text(const Term *t, char *out, int cap)
{
    int p = 0;
    out[0] = 0;
    for (int i = 0; i < t->count && p < cap - 1; i++) p += snprintf(out + p, (size_t)(cap - p), "%s\n", t->log[(t->head + i) % TERM_LOG].text);
    return p < cap ? p : cap - 1;
}

Term *term_new(const TermPort *port, int rows)
{
    Term *t = (Term *)port->alloc(port->user, sizeof(Term));
    if (!t) return 0;
    memset(t, 0, sizeof(*t));
    t->port = *port;
    t->rows = rows < TERM_ROWS_MIN ? TERM_ROWS_MIN : rows > TERM_ROWS_MAX ? TERM_ROWS_MAX : rows;
    t->page = t->rows / 2;
    strcpy(t->cwd, "/");
    t->resp = (char *)take(t, RESP_MIN);
    t->respcap = RESP_MIN;
    t->op = (TcOp *)take(t, OPS_CAP * sizeof(TcOp));
    if (!t->resp || !t->op) {
        term_free(t);
        return 0;
    }
    return t;
}

void term_free(Term *t)
{
    areset(t, &t->fixed);
    areset(t, &t->lists_mem);
    give(t, t->op);
    give(t, t->resp);
    t->port.release(t->port.user, t);
}
