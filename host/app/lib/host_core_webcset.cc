#include "host_core_webcset.h"
#include "cfgfile.h"
#include "hostshare.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace {
const char *store_of(const DescRecord &d) { return d.has_core && d.sec && d.sec->ident.store && d.sec->ident.store[0] ? d.sec->ident.store : 0; }

struct Pool {
    const DescRecord *d;
    const char *store;
    uint16_t *at;                                   // setting i: offset + 1 into `buf` of its saved value, 0 = the file has none
    char *buf;
    int used, cap;
};

void take(void *user, const char *store, const char *key, const char *value)
{
    Pool *p = (Pool *)user;
    if (strcasecmp(store, p->store)) {
        return;
    }
    const int vl = (int)strlen(value);
    for (int i = 0; i < p->d->ncsettings; i++) {
        if (p->d->csettings[i].key && !strcasecmp(p->d->csettings[i].key, key)) {
            if (p->used + vl + 1 <= p->cap) {
                memcpy(p->buf + p->used, value, (size_t)vl + 1);
                p->at[i] = (uint16_t)(p->used + 1);
                p->used += vl + 1;
            }
            return;
        }
    }
}

int match(const Setting &s, const char *v)
{
    for (int i = 0; i < s.nvalues; i++) {
        if (s.values[i] && !strcmp(s.values[i], v)) {
            return i;
        }
    }
    for (int i = 0; i < s.nvalues; i++) {
        if (s.values[i] && cfgfile_label_equal(s.values[i], v)) {
            return i;
        }
    }
    for (int i = 0; i < s.nvalues; i++) {
        if (s.values[i] && cfgfile_label_head_equal(s.values[i], v)) {
            return i;
        }
    }
    return -1;
}

}

const char *webcset_why_ro(const Setting &s)
{
    if (s.pick) {
        return "The choices come from the running core.";
    }
    if (s.show_state) {
        return "The core shows this setting only while its state allows it, and this page cannot see that state.";
    }
    if (s.lock_state) {
        return "A running core can override this value. Change it in the core's own menu.";
    }
    if (s.kind == 3) {
        return "A file is picked on the board.";
    }
    if (s.kind == 4) {
        return "A folder is picked on the board.";
    }
    if (s.kind == 2) {
        return "A secret is entered on the board.";
    }
    return "";
}

int webcset_values(const DescRecord &d, const char *text, int len, WebCsetVal *out)
{
    const char *store = store_of(d);
    const int n = store ? d.ncsettings : 0;
    Pool pl = { &d, store, 0, 0, 0, 24 * 1024 };
    if (store && text && n) {
        pl.at = (uint16_t *)calloc((size_t)n, sizeof(uint16_t));
        pl.buf = (char *)malloc((size_t)pl.cap);
        if (!pl.at || !pl.buf) {
            free(pl.at);
            free(pl.buf);
            return -1;
        }
        cfgfile_parse(text, len, take, &pl);
    }
    for (int i = 0; i < n; i++) {
        const Setting &s = d.csettings[i];
        const char *saved = pl.at && pl.at[i] ? pl.buf + pl.at[i] - 1 : 0;
        WebCsetVal &v = out[i];
        v.saved = saved != 0;
        v.cur = s.def;
        v.text[0] = 0;
        if (s.kind == 0) {
            if (saved) {
                v.cur = match(s, saved);
            }
            if (v.cur < 0) {                                  // a value the record does not list: shown as it stands, never replaced by a choice
                snprintf(v.text, sizeof(v.text), "%s", saved ? saved : "");
            }
        } else if (s.kind != 2) {
            snprintf(v.text, sizeof(v.text), "%s", saved ? saved : (s.nvalues && s.values && s.values[0] ? s.values[0] : ""));
        }
    }
    free(pl.at);
    free(pl.buf);
    return n;
}

void webcset_show(const Setting &s, const WebCsetVal &v, char *out, int cap)
{
    const char *t = s.kind == 2 ? (v.saved ? "Set" : "Not set") : s.kind == 0 && v.cur >= 0 && v.cur < s.nvalues && s.values[v.cur] ? s.values[v.cur] : v.text;
    snprintf(out, (size_t)cap, "%s", t[0] ? t : "-");
}

const char *webcset_note(const Setting &s, const char *ro)
{
    static char b[200];
    int p = 0;
    b[0] = 0;
    const char *why = ro && ro[0] ? ro : webcset_why_ro(s);
    if (why[0]) {
        return why;
    }
    if (s.when == WHEN_RESET) {
        p += snprintf(b + p, sizeof(b) - (size_t)p, "Takes effect at the next reset of the core. ");
    }
    int hn;
    const HostShare *t = hostshare_table(&hn);
    for (int k = 0; k < hn; k++) {
        if (s.key && !strcmp(s.key, t[k].key)) {
            snprintf(b + p, sizeof(b) - (size_t)p, "While nothing is saved, the host's %s setting applies.", t[k].item);
        }
    }
    return b;
}

bool webcset_value(const DescRecord &d, const char *text, int len, const char *key, char *out, int cap)
{
    out[0] = 0;
    const char *store = store_of(d);
    if (!store || !text) {
        return false;
    }
    struct U { const char *store, *key; char *out; int cap; bool found; } u = { store, key, out, cap, false };
    struct F {
        static void item(void *user, const char *st, const char *k, const char *v)
        {
            U *x = (U *)user;
            if (!strcasecmp(st, x->store) && !strcasecmp(k, x->key)) {
                snprintf(x->out, (size_t)x->cap, "%s", v);
                x->found = true;
            }
        }
    };
    cfgfile_parse(text, len, F::item, &u);
    return u.found;
}

int webcset_set(const DescRecord &d, char *text, int *len, int max, const char *key, const char *value, const char **why)
{
    *why = "";
    const char *store = store_of(d);
    const Setting *s = 0;
    for (int i = 0; store && i < d.ncsettings; i++) {
        if (d.csettings[i].key && !strcmp(d.csettings[i].key, key)) {
            s = &d.csettings[i];
        }
    }
    if (!s) {
        *why = "This core has no such setting.";
        return 404;
    }
    *why = webcset_why_ro(*s);
    if ((*why)[0]) {
        return 403;
    }
    char v[128];
    if (s->kind == 0) {
        const int i = match(*s, value);
        if (i < 0) {
            *why = "That is not one of the choices.";
            return 400;
        }
        snprintf(v, sizeof(v), "%s", s->values[i]);
    } else {                                           // a text: as long as the setting allows, nothing a line cannot hold
        const int lim = s->base > 0 && s->base < 100 ? (int)s->base : 100;
        const char *a = value;
        while (*a == ' ') {
            a++;
        }
        int l = (int)strlen(a);
        while (l > 0 && a[l - 1] == ' ') {
            l--;
        }
        if (l > lim) {
            *why = "The text is too long for this setting.";
            return 400;
        }
        for (int i = 0; i < l; i++) {
            if ((unsigned char)a[i] < 0x20 || a[i] == 0x7F) {
                *why = "The text holds a character a setting cannot keep.";
                return 400;
            }
        }
        memcpy(v, a, (size_t)l);
        v[l] = 0;
    }
    if (!cfgfile_set(text, len, max, store, s->key, v)) {
        *why = "The file has no room for it.";
        return 413;
    }
    return 0;
}
