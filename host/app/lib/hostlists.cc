#include "appops.h"
#include "hostops.h"
#include "hostlists.h"
#include "hostdomain.h"
#include "webapi.h"
#include "webfile.h"
#include "webui.h"
#include "host_core.h"
#include "host_core_cfgov.h"
#include "host_core_dl.h"
#include "host_core_nd.h"
#include "host_core_nav.h"
#include "host_core_rows.h"
#include "host_core_web.h"
#include "host_core_webcfg.h"
#include "host_core_txp.h"
#include "host_core_fh.h"
#include "svc.h"
#include "panels.h"
#include "cfw.h"
#include "netalloc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// The host's own panels (host/app/panels.toml, linked by tools/app_build.py in the form a core's record 12 has): T389 D11.
extern "C" const char app_panels[];

// ---- on the task that asks -----------------------------------------------------------------------------------------------------------------------------------
static int l_menu(CoreCtx *, const char *, int from, char *out, int cap, int *status)
{
    const WebSnapshot *s = web_request_snap;
    if (!s) {
        return svc_list_fail(out, cap, status, 503, "The boot menu is not read yet.");
    }
    ListW w(out, cap, "menu");
    for (int i = from; i < s->n; i++) {
        if (!w.item() || !webapi_put_entry(s, i, w.out, w.cap, &w.p)) {
            w.full(i);
            break;
        }
    }
    char id[16] = "", more[80];
    if (s->def >= 0 && s->def < s->n) {
        webapi_make_id(s->def, s->path[s->def], id);
    }
    snprintf(more, sizeof(more), ",\"rev\":%u,\"auto\":\"%s\",\"boot\":\"%s\"", webapi_snap_rev(s), id, s->boot == BOOT_LAST ? "last" : s->boot == BOOT_MENU ? "menu" : "auto");
    return w.end(more);
}

static const UiExtra *g_panels;

static const char *panel_value(void *user, const PanelRow &r, char *, int)
{
    CoreCtx *c = (CoreCtx *)user;
    return c->ops->state(c, r.name, 0);
}

static int l_panels(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
{
    return panels_list(g_panels ? g_panels->panel : 0, g_panels ? g_panels->npanels : 0, panel_value, c, from, out, cap, status);
}

static void panels_init(void)
{
    UiExtra *u = (UiExtra *)malloc(sizeof(UiExtra));
    char *text = strdup(app_panels);                          // cut up in place and kept
    char why[120] = "";
    if (u && text && !uix_parse(text, u, why, sizeof(why))) {
        g_panels = u;
    } else {
        printf("[host] panels: %s\n", why[0] ? why : "no memory");
    }
}

static int l_media(CoreCtx *, const char *, int from, char *out, int cap, int *status)
{
    const WebFs *fs = webapi_fs();
    HostDirEntry *e = fs ? (HostDirEntry *)NET_ALLOC(32 * sizeof(HostDirEntry)) : 0;
    if (!e) {
        return svc_list_fail(out, cap, status, 503, fs ? "No memory." : "No files on this host.");
    }
    const int n = fs->media(e, 32);
    ListW w(out, cap, "media");
    for (int i = from; i < n; i++) {
        if (!w.item() || !webapi_put_volume(e[i].name, w.out, w.cap, &w.p)) {
            w.full(i);
            break;
        }
    }
    free(e);
    return w.end();
}

#define FILES_PAGE 100

static int l_files(CoreCtx *, const char *query, int from, char *out, int cap, int *status)
{
    char raw[220], path[220], after[260] = "";
    const WebFs *fs = webapi_fs();
    if (!svc_qfield(query, "path", raw, sizeof(raw)) || !webapi_path_ok(raw, path, sizeof(path))) {
        return svc_list_fail(out, cap, status, 400, "path= is a folder of a drive, as /USB0/cores; the list media has the drives.");
    }
    HostPageEntry *e = fs ? (HostPageEntry *)NET_ALLOC(FILES_PAGE * sizeof(HostPageEntry)) : 0;
    if (!e) {
        return svc_list_fail(out, cap, status, 503, fs ? "No memory." : "No files on this host.");
    }
    bool adir = false, cut = false;
    int total = 0, got = 0;
    for (int at = 0; at <= from; at += got) {              // a folder is read behind a name: the pages before `from` are read over
        got = 0;
        const int want = from - at > 0 && from - at < FILES_PAGE ? from - at : FILES_PAGE;
        got = webapi_read_folder(path, after, adir, e, want, &total, &cut);
        if (got <= 0 || at == from) {
            break;
        }
        snprintf(after, sizeof(after), "%s", e[got - 1].name);
        adir = e[got - 1].dir;
    }
    if (got < 0) {
        char why[160];
        fs->why(path, why, sizeof(why));
        free(e);
        return svc_list_fail(out, cap, status, 404, why);
    }
    ListW w(out, cap, "files");
    if (from + got < total && got > 0 && !cut) {
        w.next = from + got;
    }
    for (int i = 0; i < got; i++) {
        if (!w.item() || !webapi_put_file(e[i], w.out, w.cap, &w.p)) {
            w.full(from + i);
            break;
        }
    }
    free(e);
    char more[40];
    snprintf(more, sizeof(more), ",\"total\":%d%s", total, cut ? ",\"cut\":true" : "");
    return w.end(more);
}

// ---- on the UI task ------------------------------------------------------------------------------------------------------------------------------------------
static int u_cores(const char *, int from, char *out, int cap, int *)
{
    int rows;
    const char *why;
    const char *st = hc_dl_web_state(&rows, &why);
    ListW w(out, cap, "cores");
    for (int i = from; i < rows; i++) {
        if (!w.item() || !hc_dl_web_put(i, w.out, w.cap, &w.p)) {
            w.full(i);
            break;
        }
    }
    static char more[3072];                             // the UI task alone
    return hc_dl_web_more(more, sizeof(more)) < 0 ? -1 : w.end(more);
}

// The registries and the network drives: the members of their rows of F8
static int u_members(const char *name, int n, bool (*put)(int, char *, int, int *), int from, char *out, int cap)
{
    ListW w(out, cap, name);
    for (int i = from; i < n; i++) {
        if (!w.item() || !json_put(w.out, w.cap, &w.p, "{") || !put(i, w.out, w.cap, &w.p) || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    return w.end();
}
static int u_registry(const char *, int from, char *out, int cap, int *)
{
    if (!hc_reg_count()) {
        hc_reg_read();                                     // F8's tab reads them when it opens; nobody opened it yet
    }
    return u_members("registry", hc_reg_count(), hc_web_put_source, from, out, cap);
}
// T393 D8: the marked names of the File Browser's folder
static bool put_mark(int i, char *out, int cap, int *p) { return json_put(out, cap, p, "\"name\":") && json_put_string(out, cap, p, hc_marks().at(i)); }
static int u_marks(const char *, int from, char *out, int cap, int *) { return u_members("marks", hc_marks().count(), put_mark, from, out, cap); }
static int u_netdrives(const char *, int from, char *out, int cap, int *) { return u_members("netdrives", hc_nd_count(), hc_web_put_drive, from, out, cap); }

// entry=<id of the list menu>; -1: the answer is made
static int entry_of(const char *query, char *out, int cap, int *status, int *len)
{
    char id[16];
    const int i = svc_qfield(query, "entry", id, sizeof(id)) ? webapi_find(&hc_cfg(), id) : -1;
    if (i < 0) {
        *len = svc_list_fail(out, cap, status, 404, "entry= is the id of an entry in the list menu; that one is not there.");
    }
    return i;
}

static int u_roms(const char *query, int from, char *out, int cap, int *status)
{
    int len;
    const int i = entry_of(query, out, cap, status, &len);
    return i < 0 ? len : hc_web_roms_list(hc_cfg().e[i].path, from, out, cap);
}

// configs and config also take entry=<path of a file>, as the operations config.* do. False: the answer is made
static bool file_of(const char *query, char *path, int pcap, int *entry, char *out, int cap, int *status, int *len)
{
    char e[240];
    const char *why = "";
    if (!svc_qfield(query, "entry", e, sizeof(e)) || e[0] != '/') {
        *entry = entry_of(query, out, cap, status, len);
        if (*entry >= 0) {
            snprintf(path, (size_t)pcap, "%s", hc_cfg().e[*entry].path);
        }
        return *entry >= 0;
    }
    if (webfile_check(e, path, pcap, &why)) {
        *len = svc_list_fail(out, cap, status, 404, why[0] ? why : "That is not a file of a drive.");
        return false;
    }
    *entry = hc_in_menu(path);
    return true;
}

static int u_configs(const char *query, int from, char *out, int cap, int *status)
{
    int len, i;
    char path[240];
    if (!file_of(query, path, sizeof(path), &i, out, cap, status, &len)) {
        return len;
    }
    const char *def = i >= 0 ? hc_cfg().e[i].defcfg : "";
    static char more[1500];                               // the UI task alone: which starts the entry has beside its configs, and whose settings a stock firmware can take
    int m = 0;
    const bool stock = hc_cfgov_stock(path);
    json_put(more, sizeof(more), &m, ",\"safe\":%s,\"stock\":%s,\"from\":[", cfw_is_name(path) ? "false" : "true", stock ? "true" : "false");
    for (int k = 0, n = 0; stock && k < hc_cfg().n && m < (int)sizeof(more) - 200; k++) {
        if (strcasecmp(hc_cfg().e[k].path, path) && hc_cfgov_take_has(hc_cfg().e[k].path)) {
            char id[16];
            webapi_make_id(k, hc_cfg().e[k].path, id);
            json_put(more, sizeof(more), &m, "%s{\"entry\":\"%s\",\"name\":", n++ ? "," : "", id);
            json_put_string(more, sizeof(more), &m, hc_cfg().e[k].name);
            json_put(more, sizeof(more), &m, "}");
        }
    }
    json_put(more, sizeof(more), &m, "]");
    if (hc_txp_changed()) {
        hc_cfgov_forget();                                 // T392: a patch file came or went unseen, as the overlay asks when it opens
    }
    static ConfigList l;
    char dir[200];
    hc_cfgov_names(path, &l, dir, sizeof(dir));
    ListW w(out, cap, "configs");
    for (int k = from; k < l.n; k++) {
        if (!w.item() || !json_put(w.out, w.cap, &w.p, "{\"name\":") || !json_put_string(w.out, w.cap, &w.p, l.name[k]) ||
            !json_put(w.out, w.cap, &w.p, ",\"auto\":%s}", strcmp(l.name[k], def) ? "false" : "true")) {
            w.full(k);
            return w.end(more);
        }
    }
    HcPatchRow pr[HC_TXP_ROWS];
    const int np = hc_entry_patches(i, pr, HC_TXP_ROWS);
    for (int k = from > l.n ? from - l.n : 0; k < np; k++) {
        const HcTxp &t = hc_txp(pr[k].reg);
        char name[sizeof(t.file) + 1];
        snprintf(name, sizeof(name), "@%s", t.file);          // as config.default and menu.start take it
        if (!w.item() || !json_put(w.out, w.cap, &w.p, "{\"name\":") || !json_put_string(w.out, w.cap, &w.p, name) || !json_put(w.out, w.cap, &w.p, ",\"patch\":true,\"title\":") ||
            !json_put_string(w.out, w.cap, &w.p, t.ti.name) || !json_put(w.out, w.cap, &w.p, ",\"auto\":%s,\"fits\":%s,\"why\":", hc_txp_defcfg(def) && !strcasecmp(hc_txp_defcfg_file(def), t.file) ? "true" : "false", pr[k].grey ? "false" : "true") ||
            !json_put_string(w.out, w.cap, &w.p, pr[k].why) || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(l.n + k);
            break;
        }
    }
    return w.end(more);
}

// The settings of a core that is not running: entry=, config= (without one its saved settings)
static int u_config(const char *query, int from, char *out, int cap, int *status)
{
    int len, i;
    char path[240];
    if (!file_of(query, path, sizeof(path), &i, out, cap, status, &len)) {
        return len;
    }
    char c[CONFIG_NAME_MAX + 1] = "";
    svc_qfield(query, "config", c, sizeof(c));
    HcCfgRows r;
    const char *why;
    if (const int st = hc_web_cfg_rows(path, c, &r, &why)) {
        return svc_list_fail(out, cap, status, st, why);
    }
    ListW w(out, cap, "config");
    for (int k = from; k < r.n; k++) {
        if (!w.item() || !hc_web_cfg_put(r, k, w.out, w.cap, &w.p)) {
            w.full(k);
            break;
        }
    }
    hc_web_cfg_rows_end(&r);
    return w.end();
}

// H93: the four lines of F8 > Flash; the drive is read when nobody has read it yet
static int u_flash(const char *, int from, char *out, int cap, int *)
{
    static HcFhView v;
    hc_fh_view(&v, HC_FH_CELLS);
    ListW w(out, cap, "flash");
    for (int i = from; i < HC_FH_LINES; i++) {
        if (!w.item() || !json_put(w.out, w.cap, &w.p, "{\"name\":") || !json_put_string(w.out, w.cap, &w.p, v.lab[i]) || !json_put(w.out, w.cap, &w.p, ",\"value\":") ||
            !json_put_string(w.out, w.cap, &w.p, v.val[i]) || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    return w.end();
}

static int u_wifi(const char *, int from, char *out, int cap, int *)
{
    static WifiNetAp ap[32];
    const int n = wifi_net_aps(ap, 32);
    ListW w(out, cap, "wifi");
    for (int i = from; i < n; i++) {
        if (!w.item() || !json_put(w.out, w.cap, &w.p, "{\"name\":") || !json_put_string(w.out, w.cap, &w.p, ap[i].name) ||
            !json_put(w.out, w.cap, &w.p, ",\"rssi\":%d,\"auth\":\"%s\"}", ap[i].rssi, ap[i].auth < WIFI_AUTH_N ? wifi_auth_names[ap[i].auth] : "")) {
            w.full(i);
            break;
        }
    }
    char more[80];
    int p = 0;
    json_put(more, sizeof(more), &p, ",\"state\":");
    json_put_string(more, sizeof(more), &p, wifi_state_word(hc_status().wifi));
    return w.end(more);
}

static int u_settings(const char *, int from, char *out, int cap, int *)
{
    ListW w(out, cap, "settings");
    for (int i = from; i < hostapi_setting_count(); i++) {
        if (!w.item() || !hostapi_put_setting(i, w.out, w.cap, &w.p)) {
            w.full(i);
            break;
        }
    }
    return w.end();
}

static const struct { const char *name; int (*page)(const char *query, int from, char *out, int cap, int *status); } UI[] = {
    { "cores", u_cores }, { "registry", u_registry }, { "netdrives", u_netdrives }, { "roms", u_roms }, { "configs", u_configs }, { "wifi", u_wifi }, { "settings", u_settings }, { "config", u_config }, { "flash", u_flash }, { "f8", 0 }, { "marks", u_marks },      // f8: hostdomain.cc, from the declaration
};

int hostlists_now(const char *q, char *out, int cap, int *status)
{
    for (const auto &l : UI) {
        const size_t n = strlen(l.name);
        if (!strncmp(q, l.name, n) && q[n] == '|') {
            const char *query = strchr(q + n + 1, '|');
            return l.page(query ? query + 1 : "", atoi(q + n + 1), out, cap, status);
        }
    }
    return svc_list_fail(out, cap, status, 404, "There is no list of that name.");
}

template <int K> static int l_ui(CoreCtx *, const char *query, int from, char *out, int cap, int *status)
{
    char q[300];
    int n = 0;
    snprintf(q, sizeof(q), "%s|%d|%s", UI[K].name, from, query ? query : "");
    if (!hostapi_web_read(q, out, cap, status, &n)) {
        return svc_list_fail(out, cap, status, 503, "The board is busy; try again in a moment.");
    }
    return n;
}

// T324 D4: the list `apps` is the base's (appops.cc), on the host's context.
static int l_apps(CoreCtx *c, const char *query, int from, char *out, int cap, int *status)
{
    CoreCtx *h = hostops_ctx();
    return h->fs ? svc_list_apps(h, query, from, out, cap, status) : svc_list_fail(out, cap, status, 503, "The applications are not ready");
}

void hostlists_init(void)
{
    static const SvcList L[] = {
        { "menu", l_menu }, { "media", l_media }, { "files", l_files }, { "cores", l_ui<0> }, { "registry", l_ui<1> }, { "netdrives", l_ui<2> }, { "roms", l_ui<3> },
        { "configs", l_ui<4> }, { "apps", l_apps }, { "wifi", l_ui<5> }, { "settings", l_ui<6> }, { "config", l_ui<7> }, { "flash", l_ui<8> }, { "f8", l_ui<9> }, { "marks", l_ui<10> }, { "panels", l_panels },
    };
    panels_init();
    svc_lists(L, (int)(sizeof(L) / sizeof(L[0])));
}
