#include "termcmd.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- text -----------------------------------------------------------------------------------------------------------------------------
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c == '_' ? '-' : c; }      // the C64 keyboard has no underscore: a minus is as good
static int same(const char *a, const char *b)
{
    while (*a && low(*a) == low(*b)) a++, b++;
    return low(*a) == low(*b);
}
static int starts(const char *s, const char *pre)
{
    while (*pre && low(*s) == low(*pre)) s++, pre++;
    return !*pre;
}
static int has(const char *s) { return s && s[0]; }
static int family(const char *op, const char *f)
{
    const size_t n = strlen(f);
    return !strncmp(op, f, n) && op[n] == '.';
}

static char *keep(TcCall *c, const char *s, int n)
{
    if (c->used + n + 1 > (int)sizeof(c->buf)) return 0;
    char *p = c->buf + c->used;
    memcpy(p, s, (size_t)n);
    p[n] = 0;
    c->used += n + 1;
    return p;
}

static int fail(TcCall *c, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    vsnprintf(c->msg, sizeof(c->msg), f, ap);
    va_end(ap);
    return c->kind = TC_ERROR;
}

static int put(char *out, int cap, int *p, const char *s)
{
    const int n = (int)strlen(s);
    if (*p + n >= cap) return 0;
    memcpy(out + *p, s, (size_t)n + 1);
    *p += n;
    return 1;
}

// ---- the client's own words ------------------------------------------------------------------------------------------------------------
// kinds of an argument: p path of the board, l file of the computer, s setting, c command, n list, a what a list is asked with, t state, w word; a capital may be left out
typedef struct { const char *word, *args, *usage, *help; uint8_t computer; } Own;
static const Own OWN[] = {
    { "/help", "C", "[command]", "Lists the commands, or explains one", 0 },
    { "/clear", "", "", "Empties the log", 0 },
    { "/exit", "", "", "Ends the terminal", 0 },
    { "/connect", "W", "[address]", "Connects again, or to another board", 1 },
    { "/get", "S", "[setting]", "Shows a setting, or all of them", 0 },
    { "/media", "", "", "Shows the drives, and what is in the machine", 0 },
    { "/list", "NA", "[list] [of]", "Shows a list of the board: a folder, or what belongs to an entry", 0 },
    { "/state", "T", "[state]", "Shows a state of the board, or all of them", 0 },
    { "/cancel", "", "", "Cancels the running job", 0 },
    { "!cd", "P", "[folder]", "Changes the folder", 0 },
    { "!pwd", "", "", "Shows the folder", 0 },
    { "!ls", "P", "[folder]", "Lists a folder", 0 },
    { "!put", "lP", "<file> [folder]", "Sends a file of this computer to the board", 1 },
    { "!get", "pL", "<file> [folder]", "Fetches a file of the board to this computer", 1 },
};
#define NOWN ((int)(sizeof(OWN) / sizeof(OWN[0])))
#define OP_USAGE "<operation> [name=value ...]"
#define OP_HELP "Calls any operation of the board by its name"

static const Own *own_of(const TcBoard *b, const char *w)
{
    for (int i = 0; i < NOWN; i++) {
        if ((!OWN[i].computer || b->computer) && same(OWN[i].word, w)) return &OWN[i];
    }
    return 0;
}
static const TcOp *op_named(const TcBoard *b, const char *name)
{
    for (int i = 0; i < b->nops; i++) {
        if (same(b->op[i].name, name)) return &b->op[i];
    }
    return 0;
}
static const TcOp *op_word(const TcBoard *b, const char *w)
{
    for (int i = 0; i < b->nops; i++) {
        if (has(b->op[i].word) && same(b->op[i].word, w)) return &b->op[i];
    }
    return same(w, "/set") ? op_named(b, "settings.set") : 0;
}

// ---- where the words of an argument come from (D9) --------------------------------------------------------------------------------------
// By the names T389 gives the arguments. `strict`: a word that is not in the list is an error; else it is sent as it was typed.
typedef struct { const char *fam, *arg, *list; uint8_t strict; } Src;
static const Src SRC[] = {
    { 0, "entry", "menu", 1 },        { 0, "config", "configs", 0 },     { "config", "name", "configs", 0 }, { "cores", "id", "cores", 1 },
    { "settings", "name", "settings", 1 }, { "settings", "key", "settings", 1 }, { 0, "medium", "media", 0 }, { "wifi", "ssid", "wifi", 0 },
    { "app", "name", "apps", 0 },     { "registry", "name", "registry", 0 }, { "registry", "id", "registry", 0 }, { "netdrive", "name", "netdrives", 0 },
    { "netdrive", "id", "netdrives", 0 },
};
static const Src *src_of(const TcOp *op, const TcArg *a)
{
    static const Src slot = { 0, 0, "media", 0 };
    if (!strcmp(a->type, "slot")) return &slot;
    if (strcmp(a->type, "string")) return 0;
    for (int i = 0; i < (int)(sizeof(SRC) / sizeof(SRC[0])); i++) {
        if ((!SRC[i].fam || family(op->name, SRC[i].fam)) && same(SRC[i].arg, a->name)) return &SRC[i];
    }
    return 0;
}
static int is_value(const TcOp *op, const TcArg *a) { return family(op->name, "settings") && !strcmp(a->name, "value"); }
static int is_secret(const TcOp *op, const TcArg *a)
{
    static const char *const N[] = { "password", "pass", "psk", "pin", "secret", "fields" };
    for (int i = 0; i < 6; i++) {
        if (same(a->name, N[i])) return 1;
    }
    return !strcmp(a->name, "key") && !family(op->name, "settings");
}
// files.mkdir names a folder: in the terminal's folder, so it is sent with its whole path (T389 1.2, C23)
static int is_path(const TcOp *op, const TcArg *a)
{
    if (!strcmp(a->type, "path")) return 1;
    if (strcmp(a->name, "name") || !family(op->name, "files")) return 0;
    for (int i = 0; i < op->nargs; i++) {
        if (!strcmp(op->args[i].type, "path")) return 0;
    }
    return 1;
}

static const TcList *list_of(const TcBoard *b, const char *list, const char *of)
{
    for (int i = 0; i < b->nlists; i++) {
        if (!strcmp(b->list[i].list, list) && !strcmp(b->list[i].of, of)) return &b->list[i];
    }
    return 0;
}

// The row a word means: its id, its name, its title. *many: more than one, and it is not decided
static const TcRow *row_of(const TcList *l, const char *w, int *many)
{
    const TcRow *hit = 0;
    *many = 0;
    for (int i = 0; i < l->n; i++) {
        if (!strcmp(l->row[i].id, w)) return &l->row[i];
    }
    for (int k = 0; k < 2 && !hit; k++) {
        for (int i = 0; i < l->n; i++) {
            const char *s = k ? l->row[i].title : l->row[i].name;
            if (has(s) && same(s, w)) {
                if (hit) *many = 1;
                hit = &l->row[i];
            }
        }
    }
    return *many ? 0 : hit;
}

// ---- words of a line --------------------------------------------------------------------------------------------------------------------
typedef struct { int at, end; char *text; int eq; } Tok;      // eq: the length of `name` in name=value, 0 none
static int split(const char *line, Tok *t, int max, char *buf, int cap, int *open)
{
    int n = 0, o = 0;
    const char *s = line;
    *open = 0;
    while (n < max) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        t[n].at = (int)(s - line);
        t[n].text = buf + o;
        t[n].eq = 0;
        int q = 0, any = 0;
        for (; *s && (q || (*s != ' ' && *s != '\t')); s++) {
            if (*s == '"') {
                q = !q;
                any = 1;
                continue;
            }
            if (*s == '=' && !any && !t[n].eq) t[n].eq = (int)(buf + o - t[n].text);
            if (o < cap - 1) buf[o++] = *s;
        }
        if (o < cap) buf[o++] = 0;
        *open = q;
        t[n++].end = (int)(s - line);
    }
    return n;
}

static int arg_index(const TcOp *op, const Tok *t)
{
    char name[32];
    if (!t->eq || t->eq >= (int)sizeof(name)) return -1;
    memcpy(name, t->text, (size_t)t->eq);
    name[t->eq] = 0;
    for (int i = 0; i < op->nargs; i++) {
        if (same(op->args[i].name, name)) return i;
    }
    return -1;
}

// Which argument each word is: by name=, else the next one nobody took. -1: one too many
static void assign(const TcOp *op, const Tok *t, int n, int *arg)
{
    uint8_t taken[TC_ARGS] = { 0 };
    for (int i = 0; i < n; i++) {
        arg[i] = arg_index(op, &t[i]);
        if (arg[i] >= 0 && arg[i] < TC_ARGS) taken[arg[i]] = 1;
    }
    for (int i = 0, k = 0; i < n; i++) {
        if (arg[i] >= 0) continue;
        while (k < op->nargs && k < TC_ARGS && taken[k]) k++;
        arg[i] = k < op->nargs && k < TC_ARGS ? k++ : -1;
    }
}

static void usage(const char *cmd, const TcOp *op, char *out, int cap)
{
    int p = 0;
    out[0] = 0;
    put(out, cap, &p, cmd);
    for (int i = 0; i < op->nargs; i++) {
        const uint8_t opt = op->args[i].opt;
        if (!put(out, cap, &p, opt ? " [" : " <") || !put(out, cap, &p, op->args[i].name) || !put(out, cap, &p, opt ? "]" : ">")) break;
    }
}
static void command_of(const TcBoard *b, const TcOp *op, char *out, int cap)     // the word that reaches it
{
    if (has(op->word) && op->word[0] != '*' && op_word(b, op->word) == op && !own_of(b, op->word)) snprintf(out, (size_t)cap, "%s", op->word);
    else snprintf(out, (size_t)cap, "/op %s", op->name);
}

// ---- paths -----------------------------------------------------------------------------------------------------------------------------
int tc_path(const char *cwd, const char *in, char *out, int cap)
{
    int p = 0;
    out[0] = 0;
    for (int k = in[0] == '/' ? 1 : 0; k < 2; k++) {
        const char *s = k ? in : cwd;
        while (*s) {
            while (*s == '/') s++;
            const int n = (int)strcspn(s, "/");
            if (n == 2 && s[0] == '.' && s[1] == '.') {
                while (p > 0 && out[--p] != '/') { }
                out[p] = 0;
            } else if (n && !(n == 1 && s[0] == '.')) {
                if (p + n + 2 > cap) return 0;
                out[p++] = '/';
                memcpy(out + p, s, (size_t)n);
                out[p += n] = 0;
            }
            s += n;
        }
    }
    const size_t l = strlen(in);
    if (!p || (l && in[l - 1] == '/')) {               // a slash at the end says: this is a folder
        if (p + 2 > cap) return 0;
        out[p++] = '/';
        out[p] = 0;
    }
    return 1;
}

int tc_match(const char *p, const char *s)
{
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            for (;; s++) {
                if (tc_match(p + 1, s)) return 1;
                if (!*s) return 0;
            }
        }
        if (!*s || (*p != '?' && low(*p) != low(*s)) || ((*p == '_') != (*s == '_') && *p != '?')) return 0;
    }
    return !*s;
}

static int path_arg(const TcBoard *b, TcCall *c, int i, const char *w, int several)
{
    char full[256];
    if (!tc_path(b->cwd, w, full, 221)) return fail(c, "This path is too long for the board: %.60s...", w);
    const char *last = strrchr(full, '/');
    const char *wild = strpbrk(full, "*?");
    if (wild) {
        if (wild < last) return fail(c, "* and ? are for the last name of a path, not for a folder in it.");
        if (!several) return fail(c, "This takes one file. * and ? are for copy, move, delete, !put and !get.");
        if (c->wild >= 0) return fail(c, "* and ? can stand in one of the paths only.");
        c->wild = i;
    }
    c->v[i].text = keep(c, full, (int)strlen(full));
    return c->v[i].text ? TC_CALL : fail(c, "The line is too long.");
}

// ---- parse ------------------------------------------------------------------------------------------------------------------------------
static int need(TcCall *c, const char *list, const char *of)
{
    snprintf(c->need, sizeof(c->need), "%s", list);
    snprintf(c->of, sizeof(c->of), "%s", of);
    return c->kind = TC_NEED;
}

static int one_of(TcCall *c, const char *name, const char *w, const char *const *l, int n)
{
    char t[200];
    int p = 0;
    t[0] = 0;
    for (int i = 0; i < n; i++) {
        if (!put(t, sizeof(t), &p, i ? ", " : "") || !put(t, sizeof(t), &p, l[i])) break;
    }
    return fail(c, "%s is one of: %s. Not \"%.40s\".", name, t, w);
}

static int from_list(const TcBoard *b, TcCall *c, int i, const Src *src, const char *w)
{
    char of[80] = "";
    if (!strcmp(src->list, "configs")) {
        for (int k = 0; k < i; k++) {
            if (!strcmp(c->op->args[k].name, "entry") && c->v[k].text) snprintf(of, sizeof(of), "entry=%s", c->v[k].text);
        }
    }
    const TcList *l = list_of(b, src->list, of);
    if (!l) return need(c, src->list, of);
    int many = 0;
    const TcRow *r = l->absent ? 0 : row_of(l, w, &many);
    if (many) return fail(c, "More than one entry is called %.40s. Use the id; /list %s shows it.", w, src->list);
    if (!r && !l->absent && src->strict) return fail(c, "The list %s has no \"%.60s\". /list %s shows what there is.", src->list, w, src->list);
    c->v[i].text = r ? keep(c, r->id, (int)strlen(r->id)) : keep(c, w, (int)strlen(w));
    return c->v[i].text ? TC_CALL : fail(c, "The line is too long.");
}

static int setting_value(const TcBoard *b, TcCall *c, int i, const char *w)
{
    const TcList *l = list_of(b, "settings", "");
    int many;
    const TcRow *r = l && i > 0 && c->v[i - 1].text ? row_of(l, c->v[i - 1].text, &many) : 0;
    if (r && (r->flags & TC_SECRET)) c->v[i].secret = 1;
    if (r && r->nchoices) {
        int k = 0;
        while (k < r->nchoices && !same(r->choices[k], w)) k++;
        if (k == r->nchoices) return one_of(c, r->name, w, r->choices, r->nchoices);
        w = r->choices[k];
    }
    c->v[i].text = keep(c, w, (int)strlen(w));
    return c->v[i].text ? TC_CALL : fail(c, "The line is too long.");
}

static int value(const TcBoard *b, TcCall *c, int i, const char *w)
{
    const TcOp *op = c->op;
    const TcArg *a = &op->args[i];
    c->v[i].secret = (uint8_t)is_secret(op, a);
    if (is_path(op, a)) return path_arg(b, c, i, w, family(op->name, "files") && (!strcmp(a->name, "path") || !strcmp(a->name, "from")));
    if (!strcmp(a->type, "blob")) return fail(c, "%s takes bytes; they cannot be typed.", a->name);
    if (!strcmp(a->type, "int")) {
        char *e;
        const long v = strtol(w, &e, 10);
        if (!w[0] || *e) return fail(c, "%s is a number from %d to %d, not \"%.40s\".", a->name, (int)a->lo, (int)a->hi, w);
        if (a->lo < a->hi && (v < a->lo || v > a->hi)) return fail(c, "%s is a number from %d to %d.", a->name, (int)a->lo, (int)a->hi);
        c->v[i].num = 1;
    } else if (!strcmp(a->type, "bool")) {
        static const char *const N[] = { "off", "on", "no", "yes", "false", "true", "0", "1" };
        int k = 0;
        while (k < 8 && !same(N[k], w)) k++;
        if (k == 8) return one_of(c, a->name, w, N, 2);
        w = k & 1 ? "1" : "0";
        c->v[i].num = 1;
    } else if (!strcmp(a->type, "enum")) {
        int k = 0;
        while (k < a->nlabels && !same(a->labels[k], w)) k++;
        if (k == a->nlabels) return one_of(c, a->name, w, a->labels, a->nlabels);
        w = a->labels[k];
    } else if (is_value(op, a)) {
        return setting_value(b, c, i, w);
    } else {
        const Src *s = src_of(op, a);
        if (s && w[0]) return from_list(b, c, i, s, w);
    }
    c->v[i].text = keep(c, w, (int)strlen(w));
    return c->v[i].text ? TC_CALL : fail(c, "The line is too long.");
}

static int unknown(const TcBoard *b, TcCall *c, const char *w)
{
    char t[200];
    int p = 0, n = 0;
    t[0] = 0;
    for (int i = -1; i < NOWN + b->nops; i++) {
        const char *k = i < 0 ? "/op" : i < NOWN ? (OWN[i].computer && !b->computer ? 0 : OWN[i].word) : b->op[i - NOWN].word;
        if (!has(k) || k[0] == '*' || !w[1] || !starts(k, w) || (i >= NOWN && own_of(b, k))) continue;
        if (!put(t, sizeof(t), &p, n ? ", " : "") || !put(t, sizeof(t), &p, k)) break;
        n++;
    }
    if (n == 1) return fail(c, "There is no command %.40s. Is %s meant?", w, t);
    if (n) return fail(c, "%.40s can be more than one command: %s.", w, t);
    return fail(c, "There is no command %.40s. /help lists them.", w);
}

// With a password among the arguments, no sentence repeats a typed word: an unquoted one with a blank would stand in it.
static int secret_op(const TcOp *op)
{
    for (int i = 0; i < op->nargs && i < TC_ARGS; i++) {
        if (is_secret(op, &op->args[i])) return 1;
    }
    return 0;
}
static int unfit(TcCall *c, const char *us) { return fail(c, "The words do not fit. It is: %s. A name or a password with blanks needs quotes.", us); }

static int own_line(const TcBoard *b, TcCall *c, const Own *o, const Tok *t, int n)
{
    const int max = (int)strlen(o->args);
    c->own = o->word;
    c->kind = TC_OWN;
    if (n > max) return fail(c, max ? "One word too many. It is: %s %s. A name with blanks needs quotes." : "%s takes no more words.", o->word, o->usage);
    for (int i = 0; i < max; i++) {
        const char k = o->args[i];
        c->v[i].name = "";
        if (i >= n) {
            if (k >= 'a') return fail(c, "It is: %s %s", o->word, o->usage);
            continue;
        }
        if ((k | 32) == 'p' && path_arg(b, c, i, t[i].text, k == 'p') == TC_ERROR) return TC_ERROR;
        if ((k | 32) == 's') {
            const TcList *l = list_of(b, "settings", "");
            int many = 0;
            if (!l) return need(c, "settings", "");
            const TcRow *r = l->absent ? 0 : row_of(l, t[i].text, &many);
            if (!r && !l->absent) return fail(c, many ? "More than one setting is called %.60s. Use its id." : "There is no setting \"%.60s\". /get shows them.", t[i].text);
            c->v[i].text = keep(c, r ? r->id : t[i].text, (int)strlen(r ? r->id : t[i].text));
        }
        if (!c->v[i].text) c->v[i].text = keep(c, t[i].text, (int)strlen(t[i].text));
        if (!c->v[i].text) return fail(c, "The line is too long.");
        if (k == 'l' && strpbrk(t[i].text, "*?")) c->wild = i;
        c->n = i + 1;
    }
    return c->kind;
}

int tc_parse(const TcBoard *b, const char *line, TcCall *c)
{
    char buf[TC_LINE + 32];
    Tok t[TC_ARGS + 4];
    int open, arg[TC_ARGS + 4], base = 1;
    memset(c, 0, sizeof(*c));
    c->wild = -1;
    if (strlen(line) >= TC_LINE) return fail(c, "The line is too long.");
    const int n = split(line, t, TC_ARGS + 4, buf, sizeof(buf), &open);
    if (!n) return c->kind = TC_EMPTY;
    const char *w = t[0].text;
    if (w[0] != '/' && w[0] != '!') {
        for (int i = 0; i < b->nops; i++) {
            if (has(b->op[i].word) && b->op[i].word[0] == '*' && b->op[i].nargs > 0) {
                c->op = &b->op[i];
                c->n = 1;
                c->v[0].name = c->op->args[0].name;
                c->v[0].text = keep(c, line, (int)strlen(line));
                return c->kind = TC_CALL;
            }
        }
        return fail(c, "Commands begin with / or !  /help lists them.");
    }
    if (open) return fail(c, "A quote is open: the second \" is missing.");
    const Own *o = own_of(b, w);
    if (o) return own_line(b, c, o, t + 1, n - 1);
    if (same(w, "/op")) {
        if (n < 2) return fail(c, "It is: /op " OP_USAGE);
        c->op = op_named(b, t[1].text);
        if (!c->op) return fail(c, "The board has no operation %.60s. Tab lists them.", t[1].text);
        base = 2;
    } else {
        c->op = op_word(b, w);
    }
    if (!c->op) return unknown(b, c, w);
    char cmd[60], us[200];
    const TcOp *op = c->op;
    command_of(b, op, cmd, sizeof(cmd));
    usage(cmd, op, us, sizeof(us));
    if (op->nargs > TC_ARGS) return fail(c, "%s takes more arguments than a line can give.", op->name);
    assign(op, t + base, n - base, arg);
    c->n = op->nargs;
    for (int i = 0; i < c->n; i++) c->v[i].name = op->args[i].name;
    const Tok *of[TC_ARGS] = { 0 };
    for (int i = 0; i < n - base; i++) {
        if (arg[i] < 0 && secret_op(op)) return unfit(c, us);
        if (arg[i] < 0) return fail(c, "\"%.40s\" is one word too many. It is: %s. A name with blanks needs quotes.", t[base + i].text, us);
        if (of[arg[i]]) return fail(c, "%s is there twice.", op->args[arg[i]].name);
        of[arg[i]] = &t[base + i];
    }
    c->kind = TC_CALL;
    for (int i = 0; i < c->n; i++) {                   // in the order of the operation: a config is looked up for the entry before it
        if (!of[i]) {
            if (!op->args[i].opt && !(op->flags & TC_BARE)) return fail(c, "%s is missing. It is: %s", op->args[i].name, us);
            continue;
        }
        const int named = arg_index(op, of[i]) >= 0;
        const int r = value(b, c, i, of[i]->text + (named ? of[i]->eq + 1 : 0));
        if (r == TC_ERROR && secret_op(op)) return unfit(c, us);
        if (r != TC_CALL) return r;
    }
    return c->kind;
}

static int json_text(char *out, int cap, int *p, const char *s)
{
    if (!put(out, cap, p, "\"")) return 0;
    for (; *s; s++) {
        char e[8];
        const unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') snprintf(e, sizeof(e), "\\%c", ch);
        else if (ch < 0x20) snprintf(e, sizeof(e), "\\u%04x", ch);
        else snprintf(e, sizeof(e), "%c", ch);
        if (!put(out, cap, p, e)) return 0;
    }
    return put(out, cap, p, "\"");
}

int tc_json(const TcCall *c, int at, const char *text, char *out, int cap)
{
    int p = 0, first = 1;
    if (!put(out, cap, &p, "{")) return -1;
    for (int i = 0; i < c->n; i++) {
        const char *v = i == at ? text : c->v[i].text;
        if (!v) continue;
        if (!put(out, cap, &p, first ? "" : ",") || !json_text(out, cap, &p, c->v[i].name) || !put(out, cap, &p, ":") ||
            !(c->v[i].num ? put(out, cap, &p, v) : json_text(out, cap, &p, v))) return -1;
        first = 0;
    }
    return put(out, cap, &p, "}") ? p : -1;
}

// ---- passwords -------------------------------------------------------------------------------------------------------------------------
// Judged by the words alone, so a line with an error in it is covered too. A value of a setting the list does not have (unknown, or hidden) counts as one.
static int mask(const TcBoard *b, const char *line, char *out, int cap)
{
    char buf[TC_LINE + 32];
    Tok t[TC_ARGS + 4];
    int open, arg[TC_ARGS + 4], hit = 0, p = 0, from = 0;
    if (cap > 0) out[0] = 0;
    if (strlen(line) >= TC_LINE) return 0;
    const int n = split(line, t, TC_ARGS + 4, buf, sizeof(buf), &open);
    const int base = n && same(t[0].text, "/op") ? 2 : 1;
    const TcOp *op = n < base || (t[0].text[0] != '/' && t[0].text[0] != '!') || own_of(b, t[0].text) ? 0 : base == 2 ? op_named(b, t[1].text) : op_word(b, t[0].text);
    if (op) assign(op, t + base, n - base, arg);
    int past = 0;
    for (int i = base; op && i < n; i++) {
        const int a = arg[i - base];
        int s = a < 0 ? past : is_secret(op, &op->args[a]);        // a word too many behind a password may be the rest of it
        if (a >= 0 && is_value(op, &op->args[a])) {
            const TcList *l = list_of(b, "settings", "");
            int many;
            const TcRow *r = 0;
            for (int k = base; l && k < n; k++) {
                if (a > 0 && arg[k - base] == a - 1) r = row_of(l, t[k].text + (arg_index(op, &t[k]) >= 0 ? t[k].eq + 1 : 0), &many);
            }
            s = r ? (r->flags & TC_SECRET) != 0 : 1;
        }
        past |= s;
        if (!s) continue;
        hit = 1;
        const int at = t[i].at + (arg_index(op, &t[i]) >= 0 ? t[i].eq + 1 : 0);
        if (p + at - from + 5 < cap) {
            memcpy(out + p, line + from, (size_t)(at - from));
            p += at - from;
            memcpy(out + p, "****", 5);
            p += 4;
        }
        from = t[i].end;
    }
    snprintf(out + p, (size_t)(cap - p), "%s", line + from);
    return hit;
}
void tc_mask(const TcBoard *b, const char *line, char *out, int cap) { mask(b, line, out, cap); }
int tc_has_secret(const TcBoard *b, const char *line)
{
    char t[TC_LINE + 64];
    return mask(b, line, t, sizeof(t));
}

// ---- Tab ------------------------------------------------------------------------------------------------------------------------------
static void cand(TcComp *o, const char *pre, const char *s, int dir)
{
    if (!has(s) || !starts(s, pre)) return;
    for (int i = 0; i < o->n; i++) {
        if (!strcmp(o->cand[i], s)) return;
    }
    if (o->n < TC_CANDS) {
        o->cand[o->n] = s;
        o->dir[o->n++] = (uint8_t)dir;
    }
    o->total++;
}

// The line with what all candidates share: `head` as it was typed, `keepdir` the folder part of a path. One hit is ended with a blank, a folder with a slash.
static int fill(TcComp *o, const char *head, int nhead, int quoted, const char *dir, int ndir, const char *stem, int word)
{
    int len = o->n ? (int)strlen(o->cand[0]) : 0;
    for (int i = 1; i < o->n; i++) {
        int k = 0;
        while (k < len && low(o->cand[i][k]) == low(o->cand[0][k])) k++;
        len = k;
    }
    while (len > 0 && ((unsigned char)o->cand[0][len] & 0xC0) == 0x80) len--;          // not in the middle of a character
    if (!o->n) return o->kind = TC_NOTHING;
    char body[300];
    snprintf(body, sizeof(body), "%.*s%.*s", ndir, dir, len >= (int)strlen(stem) ? len : (int)strlen(stem), len >= (int)strlen(stem) ? o->cand[0] : stem);
    const int q = !word && (quoted || strpbrk(body, " \t") != 0);
    const char *end = o->total > 1 ? "" : o->dir[0] ? "/" : q ? "\" " : " ";
    if (snprintf(o->line, sizeof(o->line), "%.*s%s%s%s", nhead, head, q ? "\"" : "", body, end) >= (int)sizeof(o->line)) return o->kind = TC_NOTHING;
    if (o->total == 1) o->n = o->total = 0;
    return o->kind = TC_DONE;
}

static int want(TcComp *o, const char *list, const char *of)
{
    snprintf(o->need, sizeof(o->need), "%s", list);
    snprintf(o->of, sizeof(o->of), "%s", of);
    return o->kind = TC_WANT;
}

static int comp_path(const TcBoard *b, TcComp *o, const char *line, int nhead, int quoted, const char *partial)
{
    const char *sl = strrchr(partial, '/');
    const int nd = sl ? (int)(sl - partial) + 1 : 0;
    char dir[256], full[221], of[256];
    snprintf(dir, sizeof(dir), "%.*s", nd, partial);
    if (!tc_path(b->cwd, nd ? dir : ".", full, sizeof(full))) return TC_NOTHING;
    if (full[1] && full[strlen(full) - 1] == '/') full[strlen(full) - 1] = 0;
    snprintf(of, sizeof(of), "path=%s", full);
    const TcList *l = list_of(b, "files", of);
    if (!l) return want(o, "files", of);
    for (int i = 0; i < l->n; i++) cand(o, partial + nd, l->row[i].name, l->row[i].flags & TC_DIR);
    return fill(o, line, nhead, quoted, partial, nd, partial + nd, 0);
}

static int comp_list(const TcBoard *b, TcComp *o, const char *list, const char *of, const char *partial)
{
    const TcList *l = list_of(b, list, of);
    if (!l) {
        want(o, list, of);
        return 0;
    }
    for (int i = 0; i < l->n; i++) cand(o, partial, l->row[i].name, 0);
    return 1;
}

int tc_complete(const TcBoard *b, const char *line, TcComp *o)
{
    char buf[TC_LINE + 32], part[TC_LINE];
    Tok t[TC_ARGS + 4];
    int open, arg[TC_ARGS + 4];
    memset(o, 0, sizeof(*o));
    const int len = (int)strlen(line);
    if (len >= TC_LINE - 8 || (line[0] != '/' && line[0] != '!')) return TC_NOTHING;
    // the word at the end: behind the quote that is open, else behind the last blank
    int quotes = 0, at = 0;
    for (int i = 0; i < len; i++) {
        if (line[i] == '"') quotes++, at = i;
        else if (!(quotes & 1) && line[i] == ' ') at = i + 1;
    }
    const int quoted = quotes & 1, from = quoted ? at + 1 : at;
    snprintf(part, sizeof(part), "%s", line + from);
    char head[TC_LINE];
    snprintf(head, sizeof(head), "%.*s", at, line);
    int nhead = at;
    const int n = split(head, t, TC_ARGS + 4, buf, sizeof(buf), &open);
    if (!n) {
        for (int i = 0; i < NOWN; i++) {
            if (!OWN[i].computer || b->computer) cand(o, part, OWN[i].word, 0);
        }
        cand(o, part, "/op", 0);
        for (int i = 0; i < b->nops; i++) {
            if (has(b->op[i].word) && b->op[i].word[0] != '*') cand(o, part, b->op[i].word, 0);
        }
        return fill(o, line, 0, 0, "", 0, part, 1);
    }
    const Own *w = own_of(b, t[0].text);
    if (w) {
        const char k = n - 1 < (int)strlen(w->args) ? (char)(w->args[n - 1] | 32) : 0;
        if (k == 'p') return comp_path(b, o, line, nhead, quoted, part);
        if (k == 'l') return o->kind = TC_LOCAL;
        if (k == 'a' && same(t[1].text, "files")) return comp_path(b, o, line, nhead, quoted, part);
        if (k == 's' && !comp_list(b, o, "settings", "", part)) return o->kind;
        if (k == 'n' && !comp_list(b, o, "lists", "", part)) return o->kind;
        if (k == 't' && !comp_list(b, o, "states", "", part)) return o->kind;
        if (k == 'a' && !comp_list(b, o, "menu", "", part)) return o->kind;
        if (k == 'c') {
            for (int i = 0; i < NOWN; i++) {
                if (!OWN[i].computer || b->computer) cand(o, part, OWN[i].word + (part[0] != '/' && part[0] != '!'), 0);
            }
            for (int i = 0; i < b->nops; i++) {
                if (has(b->op[i].word) && b->op[i].word[0] != '*') cand(o, part, b->op[i].word + (part[0] != '/' && part[0] != '!'), 0);
            }
        }
        return fill(o, line, nhead, quoted, "", 0, part, 0);
    }
    const int is_op = same(t[0].text, "/op");
    if (is_op && n == 1) {
        for (int i = 0; i < b->nops; i++) cand(o, part, b->op[i].name, 0);
        return fill(o, line, nhead, quoted, "", 0, part, 0);
    }
    TcCall c;
    memset(&c, 0, sizeof(c));
    c.wild = -1;
    const TcOp *op = c.op = is_op ? op_named(b, t[1].text) : op_word(b, t[0].text);
    if (!op || op->nargs > TC_ARGS) return TC_NOTHING;
    const int base = is_op ? 2 : 1;
    // the word at the end takes part in the count: name=... may be begun
    Tok all[TC_ARGS + 5];
    memcpy(all, t + base, sizeof(Tok) * (size_t)(n - base));
    Tok last = { at, len, part, 0 };
    const char *eq = quoted ? 0 : strchr(part, '=');
    if (eq) last.eq = (int)(eq - part);
    all[n - base] = last;
    assign(op, all, n - base + 1, arg);
    const int i = arg[n - base];
    if (i < 0) return TC_NOTHING;
    if (arg_index(op, &last) >= 0) {                                     // name= stays as it was typed
        nhead += last.eq + 1;
        memmove(part, part + last.eq + 1, strlen(part + last.eq + 1) + 1);
    }
    c.n = op->nargs;
    for (int k = 0; k < c.n; k++) c.v[k].name = op->args[k].name;
    for (int k = 0; k < n - base; k++) {                                 // the entry or the setting before it says which list
        if (arg[k] < 0 || arg[k] == i) continue;
        const TcArg *a = &op->args[arg[k]];
        const Src *s = src_of(op, a);
        if (!s || is_value(op, a)) continue;
        const int r = from_list(b, &c, arg[k], s, all[k].text + (arg_index(op, &all[k]) >= 0 ? all[k].eq + 1 : 0));
        if (r == TC_NEED) return want(o, c.need, c.of);
    }
    const TcArg *a = &op->args[i];
    if (is_secret(op, a)) return TC_NOTHING;
    if (is_path(op, a)) return comp_path(b, o, line, nhead, quoted, part);
    if (!strcmp(a->type, "enum")) {
        for (int k = 0; k < a->nlabels; k++) cand(o, part, a->labels[k], 0);
    } else if (!strcmp(a->type, "bool")) {
        cand(o, part, "on", 0);
        cand(o, part, "off", 0);
    } else if (is_value(op, a)) {
        const TcList *l = list_of(b, "settings", "");
        int many;
        if (!l) return want(o, "settings", "");
        const TcRow *r = i > 0 && c.v[i - 1].text ? row_of(l, c.v[i - 1].text, &many) : 0;
        for (int k = 0; r && k < r->nchoices; k++) cand(o, part, r->choices[k], 0);
    } else {
        const Src *s = src_of(op, a);
        char of[80] = "";
        if (!s) return TC_NOTHING;
        for (int k = 0; !strcmp(s->list, "configs") && k < i; k++) {
            if (strcmp(op->args[k].name, "entry")) continue;
            if (!c.v[k].text) return TC_NOTHING;                         // which entry is not known yet
            snprintf(of, sizeof(of), "entry=%s", c.v[k].text);
        }
        if (!comp_list(b, o, s->list, of, part)) return o->kind;
    }
    return fill(o, line, nhead, quoted, "", 0, part, 0);
}

// ---- help -----------------------------------------------------------------------------------------------------------------------------
static void say(tc_emit emit, void *u, const char *f, ...)
{
    char t[400];
    va_list ap;
    va_start(ap, f);
    vsnprintf(t, sizeof(t), f, ap);
    va_end(ap);
    emit(u, t);
}

static int help_one(const TcBoard *b, const char *topic, tc_emit emit, void *u)
{
    char w[80], us[200];
    for (int k = 0; k < 3; k++) {                                        // as typed, then with each sign in front
        snprintf(w, sizeof(w), "%s%.70s", k == 1 ? "/" : k == 2 ? "!" : "", topic);
        const Own *o = own_of(b, w);
        if (o || same(w, "/op")) {
            say(emit, u, "%s %s", o ? o->word : "/op", o ? o->usage : OP_USAGE);
            say(emit, u, "  %s.", o ? o->help : OP_HELP);
            return 1;
        }
        const TcOp *op = op_word(b, w);
        if (!op && !k) op = op_named(b, w);
        if (!op) continue;
        char cmd[60];
        command_of(b, op, cmd, sizeof(cmd));
        usage(cmd, op, us, sizeof(us));
        say(emit, u, "%s", us);
        if (has(op->help) || has(op->title)) say(emit, u, "  %s", has(op->help) ? op->help : op->title);
        for (int i = 0; i < op->nargs; i++) {
            const TcArg *a = &op->args[i];
            char v[240] = "";
            int p = 0;
            if (!strcmp(a->type, "int")) snprintf(v, sizeof(v), "a number from %d to %d", (int)a->lo, (int)a->hi);
            else if (!strcmp(a->type, "bool")) snprintf(v, sizeof(v), "on or off");
            else if (!strcmp(a->type, "enum")) {
                for (int j = 0; j < a->nlabels; j++) {
                    if (!put(v, sizeof(v), &p, j ? ", " : "") || !put(v, sizeof(v), &p, a->labels[j])) break;
                }
            } else {
                const Src *s = src_of(op, a);
                snprintf(v, sizeof(v), is_path(op, a) ? "a file or folder of the board" : s ? "from the list %s" : "a text", s ? s->list : "");
            }
            say(emit, u, "    %-16s  %s%s", a->name, v, a->opt ? "; may be left out" : "");
        }
        if (op->flags & TC_ASKS) say(emit, u, "  Asks before it does anything.");
        if (op->flags & TC_JOB) say(emit, u, "  Shows its progress and can be cancelled.");
        say(emit, u, "  Operation: %s", op->name);
        return 1;
    }
    return 0;
}

// What the list of commands shows: not an operation the terminal has a word of its own for, and - where the board gives titles at all - not one without (still there with /op).
static int listed(const TcBoard *b, const TcOp *op, int titles)
{
    return !(has(op->word) && own_of(b, op->word)) && (!titles || has(op->title));
}

int tc_help(const TcBoard *b, const char *topic, tc_emit emit, void *u)
{
    if (has(topic)) return help_one(b, topic, emit, u);
    say(emit, u, "Commands. %s completes; /help <command> explains one.", b->computer ? "Tab" : "CTRL or TAB");
    say(emit, u, "  TERMINAL");
    for (int i = 0; i < NOWN; i++) {
        if (!OWN[i].computer || b->computer) say(emit, u, "    %-16s  %s", OWN[i].word, OWN[i].help);
    }
    say(emit, u, "    %-16s  %s", "/op", OP_HELP);
    int titles = 0;
    for (int i = 0; i < b->nops; i++) titles |= has(b->op[i].title);
    for (int i = 0; i < b->nops; i++) {                                  // a group for each part of the names, in the order of the board
        const int nf = (int)strcspn(b->op[i].name, ".");
        int seen = 0;
        for (int k = 0; k < i; k++) seen |= !strncmp(b->op[k].name, b->op[i].name, (size_t)nf + 1);
        if (seen) continue;
        int head = 0;
        for (int k = i; k < b->nops; k++) {
            const TcOp *op = &b->op[k];
            char cmd[60];
            if (strncmp(op->name, b->op[i].name, (size_t)nf + 1) || !listed(b, op, titles)) continue;
            if (!head) {                                                 // the heading only when a row follows
                char f[32];
                snprintf(f, sizeof(f), "%.*s", nf < 30 ? nf : 30, b->op[i].name);
                for (char *c = f; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
                say(emit, u, "  %s", f);
                head = 1;
            }
            command_of(b, op, cmd, sizeof(cmd));
            say(emit, u, "    %-16s  %s", has(op->word) && op->word[0] == '*' ? "(no sign)" : cmd, has(op->title) ? op->title : op->name);
        }
    }
    return 1;
}

void tc_size(int64_t v, char *out, int cap)
{
    static const char *const U[] = { "bytes", "KB", "MB", "GB", "TB" };
    int k = 0;
    if (v < 0) {
        snprintf(out, (size_t)cap, "%s", "");
        return;
    }
    while (v >= 1024 && k < 4) v = (v + 512) / 1024, k++;
    snprintf(out, (size_t)cap, "%d %s", (int)v, U[k]);
}

void tc_row_line(const char *list, const TcRow *r, char *out, int cap)
{
    if (!strcmp(list, "files")) {
        char s[24];
        tc_size(r->size, s, sizeof(s));
        snprintf(out, (size_t)cap, "%-14s %s", r->flags & TC_DIR ? "<dir>" : s, r->name);
        return;
    }
    const char *title = has(r->title) && !same(r->title, r->name) ? r->title : "";
    const char *v = r->flags & TC_SECRET ? "****" : has(r->value) ? r->value : "";
    snprintf(out, (size_t)cap, title[0] ? "%-20s %-28s %s" : "%-20s %s%s", r->name, title, v);
    for (size_t n = strlen(out); n && out[n - 1] == ' ';) out[--n] = 0;
}

void tc_handle(const char *list, const char *id, const char *file, const char *name, char *out, int cap)
{
    if (!strcmp(list, "menu") && has(file)) {                            // the file's name without its end
        const char *dot = strrchr(file, '.');
        snprintf(out, (size_t)cap, "%.*s", dot && dot > file ? (int)(dot - file) : (int)strlen(file), file);
    } else if (!strcmp(list, "cores") && has(id)) {                      // id@registry
        snprintf(out, (size_t)cap, "%.*s", (int)strcspn(id, "@"), id);
    } else {
        snprintf(out, (size_t)cap, "%s", has(id) ? id : has(name) ? name : "");
    }
}

int tc_leaves(const char *op)
{
    static const char *const N[] = { "menu.start", "files.start", "machine.to_host", "board.power_cycle" };
    for (int i = 0; i < 4; i++) {
        if (!strcmp(op, N[i])) return 1;
    }
    return 0;
}
