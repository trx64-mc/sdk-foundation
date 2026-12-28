// T192.4: the search overlay's logic for both applications (opened by C= SPACE): the index of what the UI description names, the matcher, the window and the keys of the overlay.
// Pure and header-only, the way listwin.h is shared: the host application and the core application include it, each builds the index from its own description and runs the activation
// (menuctl.cc find_*, host_core_ui.cc). No I/O, no LVGL, no file: the index is made when the overlay opens and freed when it closes (D8: no files; D3: only what the UI TOML describes).
#ifndef COREAPP_FIND_H
#define COREAPP_FIND_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "keyboard.h"
#include "listwin.h"

enum { FK_SET = 0, FK_PG, FK_ACT };         // what RETURN does: a setting's row, a page, an action's row
#define FIND_ROWS 8                         // the window of the result list (every list pages: listwin.h)
#define FIND_QMAX 31
#define FIND_RECENT 5                       // D4: the recents of this session, RAM only

struct FindEntry {
    const char *label;
    const char *path;                       // "F5 Machine > Video"
    const char *value;                      // a setting's value at open, "" otherwise
    const char *why;                        // visible but not usable now: the reason the page shows; null: usable
    uint8_t kind;                           // FK_*
    int16_t a, b, c;                        // the app's target (core: area, tab, row; host: page, item, action)
};

struct FindRecent {                         // owned by the app (survives the overlay, not the core or a restart). By the row's own label and path, not its position: the tree is made again
    uint8_t kind;                           // while the app runs (a show_state flips, a library loads) and a position names another row after that
    char label[40];
    char path[48];
};

struct FindState {
    bool open;
    char q[FIND_QMAX + 1];
    int qn;
    FindEntry *e;
    int n, cap;
    char *pool;
    int pool_n, pool_cap;
    uint16_t *hit;                          // indexes into e, in the order shown
    int nhit;
    int sel, first;
    bool full;                              // a row or a text did not fit the index: it is not complete
    int here_a, here_b;                     // the page the chord was pressed on: its entries come first among equals (here_b < 0: a alone names the page)
    FindRecent *rec;                        // the app's list of recents (FIND_RECENT long) and how many it holds
    int *nrec;
};

enum FindAct { FA_NONE = 0, FA_REDRAW, FA_CLOSE, FA_GO };

static inline char find_lc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static inline bool find_alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

// The rank of one token in one text: 0 starts the text, 1 starts a word, 2 is inside; -1 not in it.
static inline int find_rank_in(const char *text, const char *tok, int tn)
{
    int best = -1;
    for (int i = 0; text[i]; i++) {
        int k = 0;
        while (k < tn && text[i + k] && find_lc(text[i + k]) == tok[k]) {
            k++;
        }
        if (k == tn) {
            const int r = i == 0 ? 0 : (!find_alnum(text[i - 1]) ? 1 : 2);
            if (best < 0 || r < best) {
                best = r;
            }
            if (best == 0) {
                break;
            }
        } else if (!text[i + k]) {
            break;
        }
    }
    return best;
}

// The rank of an entry for the query (all tokens must be in it, AND): 0 label prefix, 1 word prefix, 2 substring of the label, 3 only in the path; -1 no match. The worst token counts.
static inline int find_rank(const FindEntry &e, const char *q, int qn)
{
    int worst = 0, any = 0, i = 0;
    while (i < qn) {
        while (i < qn && q[i] == ' ') {
            i++;
        }
        const int s = i;
        while (i < qn && q[i] != ' ') {
            i++;
        }
        if (i == s) {
            break;
        }
        char tok[FIND_QMAX + 1];
        for (int k = 0; k < i - s; k++) {
            tok[k] = find_lc(q[s + k]);
        }
        any = 1;
        int r = find_rank_in(e.label ? e.label : "", tok, i - s);
        if (r < 0) {
            r = find_rank_in(e.path ? e.path : "", tok, i - s);
            r = r < 0 ? -1 : 3;
        }
        if (r < 0) {
            return -1;
        }
        worst = r > worst ? r : worst;
    }
    return any ? worst : -1;
}

static inline bool find_begin(FindState *s, int cap, int pool_cap, FindRecent *rec, int *nrec)
{
    memset(s, 0, sizeof(*s));
    s->e = (FindEntry *)malloc(sizeof(FindEntry) * (size_t)cap);
    s->hit = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)cap);
    s->pool = (char *)malloc((size_t)pool_cap);
    if (!s->e || !s->hit || !s->pool) {
        free(s->e);
        free(s->hit);
        free(s->pool);
        memset(s, 0, sizeof(*s));
        return false;
    }
    s->cap = cap;
    s->pool_cap = pool_cap;
    s->rec = rec;
    s->nrec = nrec;
    return true;
}

static inline bool find_rec_is(const FindRecent &r, const FindEntry &e)
{
    return r.kind == e.kind && !strncmp(r.label, e.label, sizeof(r.label) - 1) && !strncmp(r.path, e.path, sizeof(r.path) - 1);
}

// The index made again (same allocation, same query and recents): the app builds it from its tree once more.
static inline void find_reset(FindState *s)
{
    s->n = 0;
    s->pool_n = 0;
    s->nhit = 0;
    s->sel = s->first = 0;
    s->full = false;
}

static inline void find_end(FindState *s)
{
    free(s->e);
    free(s->hit);
    free(s->pool);
    memset(s, 0, sizeof(*s));
}

// A copy of `t` (at most `max` characters) in the index's pool; "" when the pool is full.
static inline const char *find_keep(FindState *s, const char *t, int max = 80)
{
    int n = (int)strlen(t);
    n = n > max ? max : n;
    if (s->pool_n + n + 1 > s->pool_cap) {
        s->full = true;
        return "";
    }
    char *d = s->pool + s->pool_n;
    memcpy(d, t, (size_t)n);
    d[n] = 0;
    s->pool_n += n + 1;
    return d;
}

static inline bool find_add(FindState *s, const char *label, const char *path, const char *value, const char *why, int kind, int a, int b, int c)
{
    if (s->n >= s->cap) {
        s->full = true;
        return false;
    }
    if (!label || !label[0]) {
        return false;
    }
    FindEntry &e = s->e[s->n++];
    e.label = label;
    e.path = path ? path : "";
    e.value = value ? value : "";
    e.why = why;
    e.kind = (uint8_t)kind;
    e.a = (int16_t)a;
    e.b = (int16_t)b;
    e.c = (int16_t)c;
    return true;
}

// The hits of the query, best first. Four ranks times "on the page the chord was pressed on" are eight buckets, filled in order: no sort, one pass per bucket. An empty query lists the recents.
static inline void find_run(FindState *s)
{
    s->nhit = 0;
    if (s->qn == 0) {
        for (int r = 0; s->nrec && r < *s->nrec; r++) {
            for (int i = 0; i < s->n; i++) {
                const FindEntry &e = s->e[i];
                if (find_rec_is(s->rec[r], e)) {
                    s->hit[s->nhit++] = (uint16_t)i;
                    break;
                }
            }
        }
    } else {
        int8_t *rk = (int8_t *)malloc((size_t)s->n);
        if (rk) {
            for (int i = 0; i < s->n; i++) {
                rk[i] = (int8_t)find_rank(s->e[i], s->q, s->qn);
            }
            for (int bucket = 0; bucket < 8; bucket++) {
                for (int i = 0; i < s->n; i++) {
                    const bool here = s->e[i].a == s->here_a && (s->here_b < 0 || s->e[i].b == s->here_b);
                    if (rk[i] >= 0 && rk[i] * 2 + (here ? 0 : 1) == bucket) {
                        s->hit[s->nhit++] = (uint16_t)i;
                    }
                }
            }
            free(rk);
        }
    }
    s->sel = 0;
    s->first = 0;
}

// The whole query at once (T377: the web page's search field), as if its letters had been typed.
static inline void find_set(FindState *s, const char *q)
{
    s->qn = 0;
    for (; *q && s->qn < FIND_QMAX; q++) {
        if (*q >= 0x20 && *q < 0x7F) {
            s->q[s->qn++] = *q;
        }
    }
    s->q[s->qn] = 0;
    find_run(s);
}

static inline const FindEntry *find_selected(const FindState *s)
{
    return s->sel >= 0 && s->sel < s->nhit ? &s->e[s->hit[s->sel]] : 0;
}

// The activation took this entry: it is the newest recent.
static inline void find_note_recent(FindState *s, const FindEntry &e)
{
    if (!s->rec || !s->nrec) {
        return;
    }
    int at = *s->nrec;
    for (int r = 0; r < *s->nrec; r++) {
        if (find_rec_is(s->rec[r], e)) {
            at = r;
            break;
        }
    }
    if (at == *s->nrec) {
        if (*s->nrec < FIND_RECENT) {
            (*s->nrec)++;
        } else {
            at = FIND_RECENT - 1;
        }
    }
    for (int r = at; r > 0; r--) {
        s->rec[r] = s->rec[r - 1];
    }
    s->rec[0].kind = e.kind;
    snprintf(s->rec[0].label, sizeof(s->rec[0].label), "%s", e.label);
    snprintf(s->rec[0].path, sizeof(s->rec[0].path), "%s", e.path);
}

// The overlay owns EVERY key while it is open (D3): a key it does not know is taken and does nothing. Typing goes into the query; + and - and Page Up / Down page the list; RETURN says FA_GO
// (the app runs the activation with its own gates); RUN/STOP, ESC, the C64's left arrow and the chord itself close (D7: CRSR LEFT does nothing).
static inline FindAct find_key(FindState *s, int k, int rows = FIND_ROWS)
{
    if (k == KEY_ESCAPE || k == KEY_BREAK || k == 0x60 || k == KEY_CBM_SPACE) {
        return FA_CLOSE;
    }
    if (k == KEY_RETURN) {
        const FindEntry *e = find_selected(s);
        return e && !e->why ? FA_GO : FA_NONE;           // a row that cannot run now shows its reason in the row and does nothing
    }
    if (k == KEY_UP || k == KEY_DOWN) {
        const int d = k == KEY_DOWN ? 1 : -1;
        if (s->sel + d < 0 || s->sel + d >= s->nhit) {
            return FA_NONE;
        }
        s->sel += d;
        listwin_fix(s->sel, s->nhit, rows, &s->first);
        return FA_REDRAW;
    }
    const int pg = k == KEY_PAGEDOWN ? 1 : k == KEY_PAGEUP ? -1 : listwin_key(k);
    if (pg) {
        return listwin_page(&s->sel, &s->first, s->nhit, rows, pg) ? FA_REDRAW : FA_NONE;
    }
    if (k == KEY_HOME || k == KEY_END) {
        if (!s->nhit) {
            return FA_NONE;
        }
        s->sel = k == KEY_HOME ? 0 : s->nhit - 1;
        listwin_fix(s->sel, s->nhit, rows, &s->first);
        return FA_REDRAW;
    }
    if (k == KEY_BACK || k == KEY_DELETE) {
        if (!s->qn) {
            return FA_NONE;
        }
        s->q[--s->qn] = 0;
        find_run(s);
        return FA_REDRAW;
    }
    if (k >= 0x20 && k <= 0x7E && s->qn < FIND_QMAX && !(k == ' ' && (s->qn == 0 || s->q[s->qn - 1] == ' '))) {
        s->q[s->qn++] = (char)k;
        s->q[s->qn] = 0;
        find_run(s);
        return FA_REDRAW;
    }
    return FA_NONE;
}

// What the view draws (filled into the view layer's struct: V is TrxFindView of trxview.h; a template keeps this header free of LVGL).
template <class V>
static inline void find_fill(const FindState *s, V *v, int rows = FIND_ROWS)
{
    memset(v, 0, sizeof(*v));
    v->query = s->q;
    v->empty = s->qn == 0;
    v->total = s->nhit;
    v->selected = s->sel;
    v->first = s->first;
    for (int i = 0; i < rows && i < FIND_ROWS && s->first + i < s->nhit; i++) {
        const FindEntry &e = s->e[s->hit[s->first + i]];
        v->row[i].tag = e.kind == FK_SET ? "SET" : e.kind == FK_PG ? "PAGE" : "ACT";
        v->row[i].label = e.label;
        v->row[i].path = e.path;
        v->row[i].value = e.value;
        v->row[i].dim = e.why != 0;
        v->nrow = i + 1;
    }
    const FindEntry *sel = find_selected(s);
    v->reason = sel ? sel->why : 0;                       // the reason is said once, in the foot, for the selected row: not on every row
}

#endif
