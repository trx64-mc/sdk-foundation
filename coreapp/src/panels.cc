#include "panels.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A path's file name; a number in hex when the row says so.
static const char *shown(const PanelRow &r, const char *v, char *buf, int n)
{
    if (!v || !v[0]) {
        return 0;
    }
    if (r.hex) {
        char *end = 0;
        const unsigned long x = strtoul(v, &end, 0);
        if (end != v && !*end) {
            char d[17];                                                   // by hand: the board's printf takes no width from an argument
            int k = 0;
            for (unsigned long y = x; k < 16 && (y || k < r.hex || !k); y >>= 4) {
                d[k++] = "0123456789ABCDEF"[y & 15];
            }
            int o = 0;
            while (k && o < n - 1) {
                buf[o++] = d[--k];
            }
            buf[o] = 0;
            return buf;
        }
    }
    if (v[0] == '/' && v[1]) {
        const char *s = strrchr(v, '/');
        if (s[1]) {
            return s + 1;
        }
    }
    return v;
}

int panels_list(const PanelDef *p, int np, PanelValueFn value, void *user, int from, char *out, int cap, int *status)
{
    ListW w(out, cap, "panels");
    for (int i = from; i < np; i++) {
        bool ok = w.item() && json_put(w.out, w.cap, &w.p, "{\"title\":") && json_put_string(w.out, w.cap, &w.p, p[i].title) && json_put(w.out, w.cap, &w.p, ",\"rows\":[");
        for (int k = 0, n = 0; ok && k < p[i].nrows; k++) {
            const PanelRow &r = p[i].row[k];
            char vb[256], sb[40];
            const char *v = shown(r, value(user, r, vb, sizeof(vb)), sb, sizeof(sb));
            if (!r.setting && !strcmp(r.name, "media.sd") && (!v || !strcmp(v, "none"))) {
                continue;                                                 // T415 D2: no card, no row (the state counts, not the label)
            }
            ok = json_put(w.out, w.cap, &w.p, "%s{\"label\":", n++ ? "," : "") && json_put_string(w.out, w.cap, &w.p, r.label) && json_put(w.out, w.cap, &w.p, ",\"value\":") &&
                 (v ? json_put_string(w.out, w.cap, &w.p, v) : json_put(w.out, w.cap, &w.p, "null")) && json_put(w.out, w.cap, &w.p, "}");
        }
        if (!ok || !json_put(w.out, w.cap, &w.p, "]}")) {
            w.full(i);
            break;
        }
    }
    *status = 200;
    return w.end();
}

// The next field of a line (tabs part them), null after the last.
static char *field(char **s)
{
    if (!*s) {
        return 0;
    }
    char *f = *s, *t = strchr(f, '\t');
    if (t) {
        *t = 0;
        *s = t + 1;
    } else {
        *s = 0;
    }
    return f;
}

int uix_parse(char *text, UiExtra *out, char *why, int whylen)
{
    memset(out, 0, sizeof(*out));
    int line = 0;
    for (char *s = text; s && *s;) {
        char *nl = strchr(s, '\n');
        if (nl) {
            *nl = 0;
        }
        char *rest = s;
        s = nl ? nl + 1 : 0;
        line++;
        if (line == 1) {
            if (strcmp(rest, "trxui 1")) {
                snprintf(why, whylen, "it is not a text of panels and commands this application reads");
                return -1;
            }
            continue;
        }
        const char *kind = field(&rest);
        if (!kind || !*kind) {
            continue;
        }
        char *a = field(&rest), *b = field(&rest), *c = field(&rest), *d = field(&rest);
        if (!strcmp(kind, "panel") && a && out->npanels < PANELS_MAX) {
            out->panel[out->npanels++].title = a;
        } else if (!strcmp(kind, "row") && a && b && c && d && out->npanels && out->panel[out->npanels - 1].nrows < PANEL_ROWS_MAX && (!strcmp(b, "s") || !strcmp(b, "k"))) {
            PanelDef &p = out->panel[out->npanels - 1];
            PanelRow &r = p.row[p.nrows++];
            r.label = a;
            r.name = c;
            r.setting = b[0] == 'k';
            r.hex = (uint8_t)atoi(d);
        } else if (!strcmp(kind, "command") && a && b && c && d && out->ncommands < UIX_COMMANDS_MAX) {
            OpDesc &o = out->command[out->ncommands++];
            o.op = a;
            o.title = b;
            o.help = c;
            o.word = *d ? d : 0;
        } else {
            snprintf(why, whylen, "line %d of the panels and commands is not one this application reads", line);
            return -1;
        }
    }
    return 0;
}

static UiExtra *s_ui;
static char *s_text;

int uix_load(const void *bytes, int n, char *why, int whylen)
{
    if (n <= 0 || n > UIX_MAX_SIZE) {
        snprintf(why, whylen, "the panels and commands are %d bytes; at most %d are read", n, UIX_MAX_SIZE);
        return -1;
    }
    char *text = (char *)malloc(n + 1);
    UiExtra *u = (UiExtra *)malloc(sizeof(UiExtra));
    if (!text || !u) {
        free(text);
        free(u);
        snprintf(why, whylen, "no memory for the panels and commands");
        return -1;
    }
    memcpy(text, bytes, n);
    text[n] = 0;
    if (uix_parse(text, u, why, whylen)) {
        free(text);
        free(u);
        return -1;
    }
    // the table's address is what the service holds: it stays one and the same, its contents are replaced
    static OpDesc commands[UIX_COMMANDS_MAX];
    memcpy(commands, u->command, sizeof(commands));
    svc_describe(commands, u->ncommands);
    free(s_text);
    free(s_ui);
    s_text = text;
    s_ui = u;
    return 0;
}

const UiExtra *uix_loaded() { return s_ui; }
