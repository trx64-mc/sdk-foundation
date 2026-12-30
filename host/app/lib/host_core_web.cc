// T360: what the page reads from the host's own models on the UI task (hostdomain.cc's bridge): the ROM needs of a core file against what is on the medium. Generic: the rows
// are the core's own record (CmFs::core_roms, the core table), nothing here names a core (T192 D24).
#include "host_core_web.h"
#include "coretable.h"
#include "coremaint.h"
#include "svcjson.h"
#include "svc.h"
#include "host_core_rows.h"
#include "host_core_dl.h"
#include "host_core_nd.h"
#include "host_core_fh.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

static bool has_name(const CmEntry *e, int n, const char *name, int len)
{
    for (int i = 0; i < n; i++) {
        if (!e[i].dir && (int)strlen(e[i].name) == len && !strncasecmp(e[i].name, name, (size_t)len)) {
            return true;
        }
    }
    return false;
}

// A set of variants (flags bit 4) is present when any of its files is; a row with several names is present when one of them is.
// What a core needs and what lies in its roms/ folder: read once per answer
struct RomsRead {
    CmRows *rows;
    CmEntry *ent;
    int ne;
    bool known;
    char dir[220];
    RomsRead(const char *cor_path) : rows(new CmRows), ent(0), ne(0), known(false)
    {
        CmFs *fs = host_cores();
        known = rows && fs->core_roms(cor_path, rows);
        char core[200];
        snprintf(core, sizeof(core), "%s", cor_path);
        char *dot = strrchr(core, '.');
        if (dot) {
            *dot = 0;
        }
        snprintf(dir, sizeof(dir), "%s/roms", core);
        ent = (CmEntry *)malloc(sizeof(CmEntry) * 96);
        ne = ent ? fs->list(dir, ent, 96) : 0;
        if (ne < 0) {
            ne = 0;
        }
    }
    ~RomsRead()
    {
        free(ent);
        delete rows;
    }
    int n() const { return known ? rows->n : 0; }
    bool required(int i) const { return (rows->req[i].flags & 1) != 0; }
    bool put(int i, char *out, int cap, int *p, bool *present) const
    {
        *present = false;
        bool ok = json_put(out, cap, p, "{\"role\":") && json_put_string(out, cap, p, rows->role[i]) && json_put(out, cap, p, ",\"names\":["), first = true;
        for (const char *s = rows->names[i]; *s;) {
            const char *e = strchr(s, '|');
            const int len = e ? (int)(e - s) : (int)strlen(s);
            if (len > 0) {
                if (ent && has_name(ent, ne, s, len)) {
                    *present = true;
                }
                char one[64];
                const int cut = len < 63 ? len : 63;                   // the board's printf has no "%.*s"
                memcpy(one, s, cut);
                one[cut] = 0;
                ok = ok && json_put(out, cap, p, "%s", first ? "" : ",") && json_put_string(out, cap, p, one);
                first = false;
            }
            s = e ? e + 1 : s + len;
        }
        return ok && json_put(out, cap, p, "],\"required\":%s,\"present\":%s}", required(i) ? "true" : "false", *present ? "true" : "false");
    }
};

int hc_web_roms_json(const char *cor_path, char *out, int cap, int *status)
{
    *status = 200;
    RomsRead r(cor_path);
    if (!r.rows) {
        *status = 503;
        return snprintf(out, (size_t)cap, "{\"error\":503,\"why\":\"No memory.\"}");
    }
    int p = 0, need = 0, have = 0;
    bool ok = json_put(out, cap, &p, "{\"known\":%s,\"folder\":", r.known ? "true" : "false") && json_put_string(out, cap, &p, r.dir) && json_put(out, cap, &p, ",\"rows\":[");
    for (int i = 0; ok && i < r.n(); i++) {
        bool present;
        ok = json_put(out, cap, &p, "%s", i ? "," : "") && r.put(i, out, cap, &p, &present);
        need += r.required(i);
        have += r.required(i) && present;
    }
    ok = ok && json_put(out, cap, &p, "],\"need\":%d,\"have\":%d}", need, have);
    if (!ok) {
        *status = 507;
        return -1;
    }
    return p;
}

int hc_web_roms_list(const char *cor_path, int from, char *out, int cap)
{
    RomsRead r(cor_path);
    ListW w(out, cap, "roms");
    for (int i = from; r.rows && i < r.n(); i++) {
        bool present;
        if (!w.item() || !r.put(i, w.out, w.cap, &w.p, &present)) {
            w.full(i);
            break;
        }
    }
    char more[320];
    int m = 0;
    json_put(more, sizeof(more), &m, ",\"known\":%s,\"folder\":", r.known ? "true" : "false");
    return json_put_string(more, sizeof(more), &m, r.dir) ? w.end(more) : -1;
}

// The members of a registry (from `name` on) and of a network drive, without the braces: F8's rows and the lists `registry` and `netdrives`
bool hc_web_put_source(int r, char *out, int cap, int *p)
{
    return json_put(out, cap, p, "\"name\":") && json_put_string(out, cap, p, hc_reg_name(r)) && json_put(out, cap, p, ",\"url\":") && json_put_string(out, cap, p, hc_reg_url(r)) &&
           json_put(out, cap, p, ",\"official\":%s,\"read\":%s,\"why\":", hc_reg_official(r) ? "true" : "false", hc_reg_read_ok(r) ? "true" : "false") &&
           json_put_string(out, cap, p, hc_reg_read_why(r));
}

bool hc_web_put_drive(int i, char *out, int cap, int *p)
{
    const HcNdRow *d = hc_nd_row(i);
    char v[96];
    v[0] = 0;
    if (d) {
        hc_nd_value(*d, v, sizeof(v));
        for (char *c = v; *c; c++) {
            if (*c == '\t') {
                *c = '/';
            }
        }
    }
    return json_put(out, cap, p, "\"name\":") && json_put_string(out, cap, p, d ? d->name : "") && json_put(out, cap, p, ",\"value\":") && json_put_string(out, cap, p, v);
}

// F8's tab of a settings field, as the board lists it (hc_set_kinds_of_tab): the page groups the rows by the board's five tabs. A row that is on no tab in this build (Protect without
// the flash lock) is not offered; the registry and drive rows of a field that stands for several (SK_SRC0 + i, SK_ND0 + i) are on their tab whatever their count.
bool hc_web_set_tab(const char *field, int *tab)
{
    const int k = hc_set_kind_of(field);
    if (k < 0) {
        return false;
    }
    int t = hc_set_tab_of(k);
    if (t < 0 && k >= SK_SRC0 && k < SK_SRCEND) {
        t = 3;
    } else if (t < 0 && k >= SK_ND0) {
        t = 4;
    }
    *tab = t;
    return t >= 0;
}

const char *hc_web_tab_title(int tab) { return hc_set_tab_title(tab); }

// The rows of F8 as the board lists them, tab by tab, in its order (hc_set_kinds_of_tab) with the place of its divider (hc_set_divider): `"order":[{"div":n,"rows":[...]}, ...]`. A row is
// its id (the key of its field; a field that stands for several carries its place, "settings.source#1"); a registry row carries the source's own words, a drive row its columns. The
// page keeps no list of its own: it draws these ids in this order and takes each row's value and actions from the declaration's item of the same id.
int hc_web_set_order(char *out, int cap)
{
    int p = 0;
    bool ok = json_put(out, cap, &p, "\"order\":[");
    for (int t = 0; ok && t < HC_SET_TABS; t++) {
        int k[HC_SET_KINDS_CAP];
        const int n = hc_set_kinds_of_tab(t, k);
        ok = json_put(out, cap, &p, "%s{\"div\":%d,\"rows\":[", t ? "," : "", hc_set_divider(t));
        for (int i = 0; ok && i < n; i++) {
            char key[48];
            hc_set_key_at(k[i], key, sizeof(key));
            ok = json_put(out, cap, &p, "%s{\"id\":", i ? "," : "") && json_put_string(out, cap, &p, key);
            if (ok && hc_set_letter(k[i])) {
                ok = json_put(out, cap, &p, ",\"k\":\"%c\"", hc_set_letter(k[i]));                   // the key cap the board draws at the row
            }
            if (ok && k[i] >= SK_SRC0 && k[i] < SK_SRCEND) {
                ok = json_put(out, cap, &p, ",") && hc_web_put_source(k[i] - SK_SRC0, out, cap, &p);
            } else if (ok && k[i] >= SK_ND0 && k[i] < SK_COUNT) {
                ok = json_put(out, cap, &p, ",") && hc_web_put_drive(k[i] - SK_ND0, out, cap, &p);
            }
            ok = ok && json_put(out, cap, &p, "}");
        }
        ok = ok && json_put(out, cap, &p, "]}");
    }
    ok = ok && json_put(out, cap, &p, "]");
    return ok ? p : -1;
}

// The data boxes above the rows of F8's tab (hc_set_tab_has_data: 0 the board, 1 the network, 2 the drive), made by the functions that fill the board's own boxes (hc_board_texts,
// hc_net_texts, hc_fh_view): `"data":{"boxes":[[[label,value,tone],...],...],"map":"<one digit per cell: 0 free, 1 slots, 2 files, 3 lost>","leg":[the four words]}`; only for the tab the
// board has up (the tab 3 read of the drive and the WiFi poll are the board's own). 0: none.
int hc_web_set_data(int tab, char *out, int cap)
{
    if (!hc_set_tab_has_data(tab)) {
        return 0;
    }
    int p = 0;
    bool ok = json_put(out, cap, &p, ",\"data\":{\"tab\":%d,\"boxes\":[", tab);
    auto box = [&](const char *const *lab, const HcCell *const *c, int n, bool first) {
        ok = ok && json_put(out, cap, &p, "%s[", first ? "" : ",");
        for (int i = 0; ok && i < n; i++) {
            ok = json_put(out, cap, &p, "%s[", i ? "," : "") && json_put_string(out, cap, &p, lab[i]) && json_put(out, cap, &p, ",") && json_put_string(out, cap, &p, c[i]->text) &&
                 json_put(out, cap, &p, ",%d]", c[i]->tone);
        }
        ok = ok && json_put(out, cap, &p, "]");
    };
    static union {
        HcBoardTexts b;
        HcNetTexts n;
    } u;
    if (tab == 0) {
        hc_board_texts(&u.b);
        const char *const lab[4] = { "FPGA", "FPGA ID", "Flash", "Flash ID" };
        const HcCell *const c[4] = { &u.b.fpga, &u.b.fpga_id, &u.b.flash, &u.b.flash_id };
        box(lab, c, 4, true);
    } else if (tab == 1) {
        hc_net_texts(&u.n);
        const char *const l1[3] = { hc_item_title("net", "ethernet"), hc_item_title("net", "ftp"), "REST" };
        const HcCell *const c1[3] = { &u.n.eth, &u.n.ftp, &u.n.rest };
        const char *const l2[4] = { hc_item_title("net", "wifi_state"), hc_item_title("net", "wifi_net"), hc_item_title("net", "wifi_addr"), hc_item_title("net", "wifi_mac") };
        const HcCell *const c2[4] = { &u.n.wst, &u.n.wnet, &u.n.wip, &u.n.wmac };
        box(l1, c1, 3, true);
        box(l2, c2, 4, false);
    }
    ok = ok && json_put(out, cap, &p, "]");
    if (ok && tab == 2) {
        static HcFhView v;
        hc_fh_view(&v, 80);
        static HcCell c[HC_FH_LINES];
        const HcCell *cp[HC_FH_LINES];
        const char *lab[HC_FH_LINES];
        for (int i = 0; i < HC_FH_LINES; i++) {
            memset(&c[i], 0, sizeof(c[i]));
            snprintf(c[i].text, sizeof(c[i].text), "%s", v.val[i]);
            c[i].tone = v.tone[i];
            cp[i] = &c[i];
            lab[i] = v.lab[i];
        }
        p -= 1;                                                        // reopen the boxes list: the drive's four lines are its one box
        box(lab, cp, HC_FH_LINES, true);
        ok = json_put(out, cap, &p, "],\"map\":\"");
        for (int k = 0; ok && k < v.ncell; k++) {
            ok = json_put(out, cap, &p, "%d", v.cell[k] < HFC_N ? v.cell[k] : 0);
        }
        ok = ok && json_put(out, cap, &p, "\",\"leg\":[");
        for (int k = 0; ok && k < HFC_N; k++) {
            ok = json_put(out, cap, &p, "%s", k ? "," : "") && json_put_string(out, cap, &p, hc_fh_legend(k));
        }
        ok = ok && json_put(out, cap, &p, "]");
    }
    ok = ok && json_put(out, cap, &p, "}");
    return ok ? p : -1;
}
