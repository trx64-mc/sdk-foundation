// The settings overlay of a core (T360 D13, D). ONE state in the host, two displays: the board draws it in the manner of the config overlay (hostui.cc setov_draw), the page draws the same rows
// from the snapshot (host_core_model.cc overlay()). The record's rows in the record's order with a heading before each new group; the values are read from the core's file once when it opens and
// kept as the person changes them (each change is written to the file at once through `write`, so a row is "saved" when the file holds it). Keys: UP/DOWN the rows, LEFT/RIGHT/RETURN change a
// choice, RETURN on a text opens the board's text entry, ESC or RUN/STOP close it. A row the host cannot change shows its reason in the message line and refuses the key. Generic: the rows,
// the choices and the rules are the record's (host_core_webcset.h). No file, no board, no LVGL here: the loader is host_core_webcfg.cc.
#include "host_core_setov.h"
#include "host_core_webcset.h"
#include "host_core_flow.h"
#include "keyboard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ONE state in the host, two displays: the board draws it in the manner of the config overlay (hostui.cc), the page draws the same rows from the snapshot (host_core_model.cc overlay()).
// The record's rows, in the record's order with a heading before each new group; the values are read from the core's file once when it opens and kept as the person changes them (each change
// is written to the file at once, so a row is "saved" when the file holds it). Keys: UP/DOWN the rows, LEFT/RIGHT/RETURN change a choice, RETURN on a text opens the board's text entry,
// BACK closes. A row the host cannot change shows its reason in the message line and refuses the key.
namespace {
struct SetOv {
    HcSetWrite wr;
    bool open;
    char cor[200], title[96], config[CONFIG_NAME_MAX + 1];
    int entry;
    uint8_t *rec;
    DescRecord *d;
    WebCsetVal *val;
    int16_t *item;                                  // >= 0 a setting, < 0 the heading before setting (-item - 1)
    int nitem, cur, top;
    const char *ro;                                 // the whole list is read only for this reason
    char msg[200];
    int tone;
    uint32_t rev;
};
SetOv g_so;

void so_free()
{
    free(g_so.item);
    free(g_so.val);
    delete g_so.d;
    free(g_so.rec);
    g_so.item = 0;
    g_so.val = 0;
    g_so.d = 0;
    g_so.rec = 0;
}

void so_say(const char *m, int tone)
{
    snprintf(g_so.msg, sizeof(g_so.msg), "%s", m);
    g_so.tone = tone;
}


// the note of the row the cursor is on, unless something was just said
void so_note()
{
    const int i = g_so.item[g_so.cur];
    so_say(webcset_note(g_so.d->csettings[i], g_so.ro), webcset_why_ro(g_so.d->csettings[i])[0] || (g_so.ro && g_so.ro[0]) ? HCT_WARN : HCT_MUTED);
}

void so_move(int dir)
{
    int k = g_so.cur;
    do {
        k += dir;
    } while (k >= 0 && k < g_so.nitem && g_so.item[k] < 0);
    if (k < 0 || k >= g_so.nitem) {
        return;
    }
    g_so.cur = k;
    if (g_so.cur < g_so.top) {
        g_so.top = g_so.cur;
        if (g_so.top > 0 && g_so.item[g_so.top - 1] < 0) {
            g_so.top--;                            // the heading of the group stays with its first row
        }
    } else if (g_so.cur >= g_so.top + HC_SETOV_ROWS) {
        g_so.top = g_so.cur - HC_SETOV_ROWS + 1;
    }
    so_note();
}
}  // namespace

bool hc_setov_start(uint8_t *rec, DescRecord *d, const char *text, int len, const char *ro, const char *cor_path, const char *title, int entry, const char *config, HcSetWrite wr, const char **why)
{
    *why = "";
    if (g_so.open) {
        hc_setov_close();
    }
    const int ns = d->has_core && d->ncsettings > 0 ? d->ncsettings : 0;
    WebCsetVal *val = ns ? (WebCsetVal *)calloc((size_t)ns, sizeof(WebCsetVal)) : 0;
    int16_t *item = ns ? (int16_t *)malloc(sizeof(int16_t) * (size_t)(2 * ns)) : 0;
    if (!ns || !val || !item || webcset_values(*d, text, len, val) < 0) {
        free(val);
        free(item);
        delete d;
        free(rec);
        *why = ns ? "No memory for the settings." : "This core describes no settings.";
        return false;
    }
    g_so.item = item;
    g_so.nitem = 0;
    const char *grp = 0;
    for (int i = 0; i < ns; i++) {
        const char *g = d->csettings[i].group ? d->csettings[i].group : "";
        if (!i || strcmp(g, grp)) {
            item[g_so.nitem++] = (int16_t)(-i - 1);
            grp = g;
        }
        item[g_so.nitem++] = (int16_t)i;
    }
    g_so.open = true;
    g_so.rec = rec;
    g_so.d = d;
    g_so.val = val;
    g_so.wr = wr;
    g_so.ro = ro && ro[0] ? ro : 0;
    g_so.entry = entry;
    snprintf(g_so.cor, sizeof(g_so.cor), "%s", cor_path);
    snprintf(g_so.title, sizeof(g_so.title), "%s", title);
    snprintf(g_so.config, sizeof(g_so.config), "%s", config);
    g_so.cur = 1;
    g_so.top = 0;
    g_so.rev++;
    so_note();
    return true;
}

void hc_setov_close()
{
    if (!g_so.open) {
        return;
    }
    so_free();
    g_so.open = false;
    g_so.rev++;
}

bool hc_setov_is_open() { return g_so.open; }
uint32_t hc_setov_rev() { return g_so.rev; }

// The new value of row i is written to the file (the page's rules: webcset_set) and then kept; a refusal stays in the message line and the row keeps its value.
static bool so_apply(int i, const char *value)
{
    const char *why = "";
    const int st = g_so.wr(g_so.cor, g_so.entry, g_so.d->csettings[i].key, value, g_so.config, &why);
    if (st) {
        so_say(why[0] ? why : "That value was not saved.", HCT_BAD);
        return false;
    }
    return true;
}

int hc_setov_key(int k)
{
    if (!g_so.open) {
        return HC_SETOV_NO;
    }
    g_so.rev++;
    if (k == KEY_ESCAPE || k == KEY_BREAK) {
        hc_setov_close();
        return HC_SETOV_CLOSED;
    }
    if (k == KEY_UP || k == KEY_DOWN) {
        so_move(k == KEY_UP ? -1 : 1);
        return HC_SETOV_TAKEN;
    }
    if (k == '+' || k == '-' || k == KEY_PAGEUP || k == KEY_PAGEDOWN) {
        for (int n = 0; n < HC_SETOV_ROWS; n++) {
            so_move(k == '-' || k == KEY_PAGEUP ? -1 : 1);
        }
        return HC_SETOV_TAKEN;
    }
    const int i = g_so.item[g_so.cur];
    const Setting &s = g_so.d->csettings[i];
    WebCsetVal &v = g_so.val[i];
    const char *why = g_so.ro && g_so.ro[0] ? g_so.ro : webcset_why_ro(s);
    if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_RETURN) {
        if (why[0]) {
            so_say(why, HCT_WARN);
            return HC_SETOV_TAKEN;
        }
        if (s.kind == 0 && s.nvalues > 0) {
            const int dir = k == KEY_LEFT ? -1 : 1;
            const int to = v.cur < 0 ? (dir > 0 ? 0 : s.nvalues - 1) : (v.cur + dir + s.nvalues) % s.nvalues;
            if (so_apply(i, s.values[to])) {
                v.cur = (int16_t)to;
                v.saved = true;
                if (s.when == WHEN_RESET) {
                    so_say("Saved. It takes effect at the next reset of the core.", HCT_OK);
                } else {
                    so_say("Saved.", HCT_OK);
                }
            }
            return HC_SETOV_TAKEN;
        }
        if (s.kind == 1 && k == KEY_RETURN) {
            return HC_SETOV_TEXT;
        }
        so_say("LEFT and RIGHT change a choice; RETURN edits a text.", HCT_MUTED);
        return HC_SETOV_TAKEN;
    }
    return HC_SETOV_TAKEN;                           // the overlay owns every key
}

const char *hc_setov_text(int *max)
{
    const int i = g_so.open ? g_so.item[g_so.cur] : -1;
    if (i < 0) {
        *max = 0;
        return "";
    }
    const Setting &s = g_so.d->csettings[i];
    *max = s.base > 0 && s.base < 100 ? (int)s.base : 100;
    return g_so.val[i].text;
}

int hc_setov_text_commit(const char *text, const char **why)
{
    *why = "";
    if (!g_so.open) {
        return 404;
    }
    const int i = g_so.item[g_so.cur];
    const char *w = "";
    const int st = g_so.wr(g_so.cor, g_so.entry, g_so.d->csettings[i].key, text, g_so.config, &w);
    *why = w;
    g_so.rev++;
    if (st) {
        so_say(w[0] ? w : "That value was not saved.", HCT_BAD);
        return st;
    }
    snprintf(g_so.val[i].text, sizeof(g_so.val[i].text), "%s", text);
    g_so.val[i].saved = true;
    so_say("Saved.", HCT_OK);
    return 0;
}

void hc_setov_view(HcSetView *v)
{
    memset(v, 0, sizeof(*v));
    if (!g_so.open) {
        return;
    }
    snprintf(v->title, sizeof(v->title), "%s - settings", g_so.title);
    snprintf(v->sub, sizeof(v->sub), "%s", g_so.config[0] ? g_so.config : "Saved settings of the core");
    snprintf(v->msg, sizeof(v->msg), "%s", g_so.msg);
    v->tone = g_so.tone;
    v->total = g_so.nitem;
    v->first = g_so.top;
    v->sel = g_so.cur - g_so.top;
    for (int k = g_so.top; k < g_so.nitem && v->n < HC_SETOV_ROWS; k++) {
        HcSetRow &r = v->row[v->n++];
        const int it = g_so.item[k];
        if (it < 0) {
            const Setting &s = g_so.d->csettings[-it - 1];
            r.kind = HC_SETROW_HEAD;
            snprintf(r.name, sizeof(r.name), "%s", s.group && s.group[0] ? s.group : "Settings");
            if (r.name[0] >= 'a' && r.name[0] <= 'z') {
                r.name[0] -= 'a' - 'A';                                    // a heading: some cores write their groups small
            }
            continue;
        }
        const Setting &s = g_so.d->csettings[it];
        webcset_show(s, g_so.val[it], r.value, sizeof(r.value));
        snprintf(r.name, sizeof(r.name), "%s", s.label ? s.label : s.key ? s.key : "");
        r.kind = (g_so.ro && g_so.ro[0]) || webcset_why_ro(s)[0] ? HC_SETROW_LOCKED : g_so.val[it].saved ? HC_SETROW_SAVED : HC_SETROW_DEFAULT;
        r.act = r.kind == HC_SETROW_LOCKED ? 0 : s.kind == 0 && s.nvalues > 0 ? 1 : s.kind == 1 ? 2 : 0;       // the same tests as hc_setov_key
    }
    snprintf(v->legend, sizeof(v->legend), "UP/DOWN select    %sLEFT/RIGHT change    RETURN change or edit    <- back", g_so.nitem > HC_SETOV_ROWS ? "+/- page    " : "");
}

