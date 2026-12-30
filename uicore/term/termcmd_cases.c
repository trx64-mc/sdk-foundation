// Runs the table of cases (cases.txt, functions.txt) against termcmd.c. The same file runs here and in the terminal for the computer, so both clients read a line alike (T386 S1-S4).
//   cc -std=c99 -DTC_CASES_MAIN termcmd.c termcmd_cases.c -o /tmp/tc && /tmp/tc cases.txt functions.txt
#include "termcmd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXN 400
static TcOp ops[MAXN];
static TcArg args[MAXN][TC_ARGS];
static TcList lists[32];
static TcRow rows[MAXN];
static char *mem[8000];
static int nmem, nrows;
static TcBoard bd;

static char *dup_(const char *s)
{
    char *p = (char *)malloc(strlen(s) + 1);
    strcpy(p, s);
    return mem[nmem++] = p;
}
static void drop(void)
{
    while (nmem) free(mem[--nmem]);
    memset(&bd, 0, sizeof(bd));
    memset(rows, 0, sizeof(rows));
    memset(args, 0, sizeof(args));
    memset(ops, 0, sizeof(ops));
    nrows = 0;
    bd.op = ops;
    bd.list = lists;
    bd.cwd = "/";
}
static int fields(char *l, char **f, int max)
{
    int n = 0;
    for (char *p = l; n < max; p++) {
        f[n++] = p;
        p = strchr(p, '|');
        if (!p) break;
        *p = 0;
    }
    for (int i = n; i < max; i++) f[i] = l + strlen(l);
    return n;
}
static const char *const *words(char *s, int32_t *n)        // a,b,c
{
    static const char *pool[2000];
    static int used;
    if (used > 1900) used = 0;
    const char **at = pool + used;
    *n = 0;
    for (char *p = strtok(s, ","); p; p = strtok(0, ",")) pool[used++] = p, (*n)++;
    return at;
}
static void add_op(char **f)
{
    const int i = bd.nops++;
    TcOp *o = &ops[i];
    o->name = dup_(f[1]);
    o->word = dup_(f[2]);
    o->title = dup_(f[3]);
    o->flags = (uint8_t)((strstr(f[4], "asks") ? TC_ASKS : 0) | (strstr(f[4], "job") ? TC_JOB : 0) | (strstr(f[4], "bare") ? TC_BARE : 0));
    o->args = args[i];
    char *s = dup_(f[5]), *e;
    for (; *s; s = e) {                                  // name:type?:more
        e = s + strcspn(s, " ");
        if (*e) *e++ = 0;
        TcArg *a = &args[i][o->nargs++];
        a->name = s;
        char *t = strchr(s, ':');
        *t++ = 0;
        a->type = t;
        char *m = strchr(t, ':');
        if (m) *m++ = 0;
        char *q = strchr(t, '?');
        if (q) *q = 0, a->opt = 1;
        if (m && !strcmp(t, "enum")) a->labels = words(m, &a->nlabels);
        if (m && !strcmp(t, "int")) sscanf(m, "%d..%d", &a->lo, &a->hi);
    }
}
static void add_row(char **f)
{
    TcRow *r = &rows[nrows++];
    r->name = dup_(f[1]);
    r->id = dup_(f[2][0] ? f[2] : f[1]);
    r->title = dup_(f[3]);
    r->value = dup_(f[4]);
    r->flags = (uint8_t)((strstr(f[5], "dir") ? TC_DIR : 0) | (strstr(f[5], "secret") ? TC_SECRET : 0));
    r->choices = words(dup_(f[6]), &r->nchoices);
    r->size = f[7][0] ? atoll(f[7]) : -1;
    lists[bd.nlists - 1].n++;
}

typedef struct { char *t; int n, cap; } Text;
static void collect(void *u, const char *l)
{
    Text *t = (Text *)u;
    t->n += snprintf(t->t + t->n, (size_t)(t->cap - t->n), "%s%s", t->n ? "/" : "", l);
    if (t->n >= t->cap) t->n = t->cap - 1;
}

static void run(char **f, char *got, int cap)
{
    if (!strcmp(f[0], "parse")) {
        TcCall c;
        char js[900];
        const int k = tc_parse(&bd, f[1], &c);
        if (k == TC_CALL) {
            tc_json(&c, -1, 0, js, sizeof(js));
            snprintf(got, (size_t)cap, "call %s %s", c.op->name, js);
        } else if (k == TC_OWN) {
            int p = snprintf(got, (size_t)cap, "own %s", c.own);
            for (int i = 0; i < c.n; i++) p += snprintf(got + p, (size_t)(cap - p), " [%s]", c.v[i].text ? c.v[i].text : "");
        } else {
            snprintf(got, (size_t)cap, k == TC_NEED ? "need %s %s" : k == TC_ERROR ? "error %s%s" : "empty%s%s", k == TC_NEED ? c.need : k == TC_ERROR ? c.msg : "", k == TC_NEED ? c.of : "");
        }
        if (c.wild >= 0 && k != TC_ERROR) {
            const int n = (int)strlen(got);
            snprintf(got + n, (size_t)(cap - n), " wild %d", c.wild);
        }
    } else if (!strcmp(f[0], "tab")) {
        static TcComp o;
        tc_complete(&bd, f[1], &o);
        if (o.kind != TC_DONE) {
            snprintf(got, (size_t)cap, o.kind == TC_WANT ? "want %s %s" : o.kind == TC_LOCAL ? "local%s%s" : "nothing%s%s", o.need, o.of);
            return;
        }
        int p = snprintf(got, (size_t)cap, "%s", o.line);
        for (int i = 0; i < o.n; i++) p += snprintf(got + p, (size_t)(cap - p), "%s%s%s", i ? " " : "|", o.cand[i], o.dir[i] ? "/" : "");
    } else if (!strcmp(f[0], "mask")) {
        tc_mask(&bd, f[1], got, cap);
    } else if (!strcmp(f[0], "help")) {
        Text t = { got, 0, cap };
        if (!tc_help(&bd, f[1], collect, &t)) snprintf(got, (size_t)cap, "none");
    } else if (!strcmp(f[0], "show")) {
        got[0] = 0;
        for (int l = 0; l < bd.nlists; l++) {
            for (int i = 0; !strcmp(lists[l].list, f[1]) && i < lists[l].n; i++) {
                if (!strcmp(lists[l].row[i].name, f[2])) tc_row_line(f[1], &lists[l].row[i], got, cap);
            }
        }
    } else if (!strcmp(f[0], "match")) {
        snprintf(got, (size_t)cap, "%s", tc_match(f[1], f[2]) ? "yes" : "no");
    } else {
        snprintf(got, (size_t)cap, "what is \"%s\"?", f[0]);
    }
}

int tc_cases_run(const char *path, int *count)
{
    FILE *fp = fopen(path, "r");
    char line[1200], got[4000];
    int bad = 0, no = 0;
    if (!fp) {
        printf("%s cannot be read\n", path);
        return 1;
    }
    drop();
    while (fgets(line, sizeof(line), fp)) {
        no++;
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char copy[1200], *f[9];
        strcpy(copy, line);
        fields(copy, f, 9);
        if (!strcmp(f[0], "board")) {
            drop();
            bd.computer = !strcmp(f[1], "computer");
            bd.cwd = dup_(f[2]);
        } else if (!strcmp(f[0], "op")) {
            add_op(f);
        } else if (!strcmp(f[0], "list")) {
            TcList *l = &lists[bd.nlists++];
            memset(l, 0, sizeof(*l));
            l->list = dup_(f[1]);
            l->of = dup_(f[2]);
            l->absent = !strcmp(f[3], "absent");
            l->row = &rows[nrows];
        } else if (!strcmp(f[0], "row")) {
            add_row(f);
        } else {
            const int two = !strcmp(f[0], "show") || !strcmp(f[0], "match");
            const char *want = strchr(strchr(line, '|') + 1, '|');
            if (want && two) want = strchr(want + 1, '|');
            got[0] = 0;
            run(f, got, sizeof(got));
            (*count)++;
            if (!want || strcmp(got, want + 1)) {
                printf("%s:%d %s\n   got  %s\n   want %s\n", path, no, line, got, want ? want + 1 : "?");
                bad++;
            }
        }
    }
    fclose(fp);
    drop();
    return bad;
}

#ifdef TC_CASES_MAIN
int main(int argc, char **argv)
{
    int bad = 0, n = 0;
    for (int i = 1; i < argc; i++) bad += tc_cases_run(argv[i], &n);
    printf("%d cases, %d bad\n", n, bad);
    return bad || !n;
}
#endif
