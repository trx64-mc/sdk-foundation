// T389 3.2: the lists of a core. Each runs on the task of the request: it reads the settings, the states and the medium itself and takes nothing the menu's task keeps for its pages.
#include "opdesc.h"
#include "appindex.h"
#include "configlist.h"
#include "contrib.h"
#include "listgrow.h"
#include "mediarec.h"
#include "ops_glue.h"
#include "panels.h"
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool core_lists_cart_port = true;

static bool put_text(ListW &w, const char *key, const char *s)
{
    return json_put(w.out, w.cap, &w.p, ",\"%s\":", key) && (s ? json_put_string(w.out, w.cap, &w.p, s) : json_put(w.out, w.cap, &w.p, "null"));
}

static bool put_bool(ListW &w, const char *key, bool on)
{
    return json_put(w.out, w.cap, &w.p, ",\"%s\":%s", key, on ? "true" : "false");
}

static bool put_name(ListW &w, const char *key, const char *s)
{
    return json_put(w.out, w.cap, &w.p, "{\"%s\":", key) && json_put_string(w.out, w.cap, &w.p, s);
}

static bool put_u64(ListW &w, const char *key, uint64_t v)         // the board's printf has no %llu
{
    char t[21];
    int i = sizeof(t) - 1;
    t[i] = 0;
    do {
        t[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    return json_put(w.out, w.cap, &w.p, ",\"%s\":%s", key, t + i);
}

static bool put_size(ListW &w, uint64_t v)
{
    return fs_size_known(v) ? put_u64(w, "size", v) : json_put(w.out, w.cap, &w.p, ",\"size\":null");
}

// ---- settings
static const char *state_text(void *c, const char *name) { return ops_state((CoreCtx *)c, name); }

static bool put_setting(CoreCtx *c, ListW &w, int i)
{
    static const char *const kinds[] = { "choice", "text", "secret", "file", "folder" };
    const Setting &s = c->desc->settings[i];
    const char *lock = s.lock_state ? ops_state(c, s.lock_state) : 0;
    const bool locked = lock && lock[0];
    bool ok = w.item() && put_name(w, "key", s.key) && put_text(w, "title", s.label ? s.label : s.key) && put_text(w, "kind", s.kind < 5 ? kinds[s.kind] : "text");
    if (s.kind == 2) {
        ok = ok && put_bool(w, "set", c->settings->text(i)[0] != 0);
    } else if (s.kind) {
        ok = ok && put_text(w, "value", c->settings->text(i));
    } else {
        const int v = c->settings->value(i);
        ok = ok && put_text(w, "value", v >= 0 && v < s.nvalues ? s.values[v] : 0) && json_put(w.out, w.cap, &w.p, ",\"choices\":[");
        for (int k = 0; ok && k < s.nvalues; k++) {
            ok = (!k || json_put(w.out, w.cap, &w.p, ",")) && json_put_string(w.out, w.cap, &w.p, s.values[k]);
        }
        ok = ok && json_put(w.out, w.cap, &w.p, "]");
    }
    return ok && put_bool(w, "enabled", !locked) && put_bool(w, "visible", !s.show_state || cond_holds(s.show_state, state_text, c)) && json_put(w.out, w.cap, &w.p, "}");
}

static int list_settings(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
{
    if (!c->settings) {
        return svc_list_fail(out, cap, status, 503, "The settings are not loaded yet");
    }
    ListW w(out, cap, "settings");
    for (int i = from; i < c->desc->nsettings && i < c->settings->count(); i++) {
        if (!put_setting(c, w, i)) {
            w.full(i);
            break;
        }
    }
    return w.end();
}

// ---- configs: read from the folders, without the repair of an interrupted save that the menu's reading does (configstart.cc)
static int list_configs(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
{
    char folder[260], dir[300];
    ConfigList *l = (ConfigList *)malloc(sizeof(ConfigList));
    FsEntryShort *e = (FsEntryShort *)malloc(sizeof(FsEntryShort) * CONFIG_DIR_ENTRIES);
    if (!l || !e) {
        free(l);
        free(e);
        return svc_list_fail(out, cap, status, 503, "Not enough memory for the list");
    }
    configlist_clear(l);
    const bool have = config_core_folder(c, folder, sizeof(folder));
    for (int legacy = 0; have && legacy < 2; legacy++) {
        const int n = config_dir_path(folder, legacy != 0, dir, sizeof(dir)) ? c->fs->list_short(dir, e, CONFIG_DIR_ENTRIES) : 0;
        for (int i = 0; i < n; i++) {
            if (!e[i].cut) {
                configlist_add(l, e[i].name, e[i].dir, legacy != 0);
            }
        }
    }
    configlist_sort(l);
    ListW w(out, cap, "configs");
    for (int i = from; i < l->n; i++) {
        if (!w.item() || !put_name(w, "name", l->name[i]) || !put_bool(w, "running", !strcasecmp(l->name[i], c->config)) || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    const bool cut = l->more != 0;
    free(l);
    free(e);
    return w.end(cut ? ",\"cut\":true" : 0);
}

// ---- media: the slots of the machine, then the drives of the board
static int list_media(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
{
    FsEntry *e = 0;
    int ecap = 0;
    bool cut = false;
    const int nd = ListGrow::read(c->fs, "/", &e, &ecap, 0, &cut), ns = c->desc->nmedia;
    if (nd < 0) {
        free(e);
        return svc_list_fail(out, cap, status, 503, "The drives cannot be read now");
    }
    ListW w(out, cap, "media");
    for (int i = from; i < ns + nd; i++) {
        bool ok = w.item();
        if (i < ns) {
            const MediaSlot &m = c->desc->media[i];
            char name[40];
            snprintf(name, sizeof(name), "%s", m.name);
            const size_t l = strlen(name);
            if (l && name[l - 1] == ':') {
                name[l - 1] = 0;
            }
            const char *in = ops_state(c, m.state);
            ok = ok && put_name(w, "type", "slot") && put_text(w, "name", name) && put_text(w, "file", in && in[0] ? in : 0);
        } else {
            char path[FS_NAME_MAX + 2];
            snprintf(path, sizeof(path), "/%s", e[i - ns].name);
            ok = ok && put_name(w, "type", "drive") && put_text(w, "name", e[i - ns].name) && put_text(w, "path", path) && put_bool(w, "writable", c->fs->writable(path));
            MediumInfo mi;
            uint64_t free_b = 0;
            if (ok && c->fs->medium_info(e[i - ns].name, &mi) && mi.ready) {
                ok = put_text(w, "size", mi.size) && put_text(w, "contents", mi.contents);
            }
            if (ok && c->fs->free_bytes(path, &free_b)) {
                ok = put_u64(w, "free", free_b);
            }
        }
        if (!ok || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    free(e);
    return w.end();
}

// ---- applications: the headers of the files, by the rules of AppIndex::scan (the first of a name counts, at most APPS_MAX) and AppIndex::offered
struct AppRow {
    char name[U2A3_NAME_MAX];
    uint32_t version;
    char path[APP_PATH_MAX];
    bool apps_page;                       // T324 D15
};

static bool app_head(CoreCtx *c, AppRow *a)
{
    CoreFile *f = c->fs->open(a->path, false);
    if (!f) {
        return false;
    }
    U2a3Header h;
    bool ok = f->read(0, &h, sizeof(h)) && h.magic == U2A3_MAGIC && h.header_size == U2A3_HEADER_SIZE && h.format_version == U2A3_FORMAT_VERSION && h.kind == U2A3_KIND_APP && h.name[0];
    for (int k = 0; ok && k < h.needs_count && k < U2A3_NEEDS_MAX; k++) {
        U2a3Need nd;
        if (f->read(h.needs_offset + k * U2A3_NEED_SIZE, &nd, sizeof(nd))) {
            nd.name[U2A3_NAME_MAX - 1] = 0;
            ok = !(!strcmp(nd.name, PRG_APP_NEED) && (!c->board || c->board->can_return_host)) && !(!strcmp(nd.name, CART_APP_NEED) && !core_lists_cart_port);
        }
    }
    if (ok) {
        a->apps_page = app_wants_apps_page(f, h);
    }
    c->fs->close(f);
    if (ok) {
        h.name[U2A3_NAME_MAX - 1] = 0;
        strcpy(a->name, h.name);
        a->version = h.version;
    }
    return ok;
}

static int list_apps(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
{
    char (*dir)[APP_PATH_MAX] = (char (*)[APP_PATH_MAX])malloc(APP_FOLDERS_MAX * APP_PATH_MAX);
    FsEntry *e = (FsEntry *)malloc(sizeof(FsEntry) * LIB_LIST_MAX);
    AppRow *a = (AppRow *)malloc(sizeof(AppRow) * APPS_MAX);
    if (!dir || !e || !a) {
        free(dir);
        free(e);
        free(a);
        return svc_list_fail(out, cap, status, 503, "Not enough memory for the list");
    }
    int na = 0;
    const int nf = AppIndex::folders(c, dir, APP_FOLDERS_MAX);
    for (int f = 0; f < nf; f++) {
        const int n = c->fs->list(dir[f], e, LIB_LIST_MAX);
        for (int i = 0; i < n && na < APPS_MAX; i++) {
            const char *dot = strrchr(e[i].name, '.');
            if (e[i].dir || !dot || strcasecmp(dot, LIB_EXT) || snprintf(a[na].path, APP_PATH_MAX, "%s/%s", dir[f], e[i].name) >= APP_PATH_MAX || !app_head(c, &a[na])) {
                continue;
            }
            bool twice = false;
            for (int k = 0; k < na; k++) {
                twice |= !strcasecmp(a[k].name, a[na].name);
            }
            na += !twice;
        }
    }
    ListW w(out, cap, "apps");
    for (int i = from; i < na; i++) {
        if (!w.item() || !put_name(w, "name", a[i].name) || !json_put(w.out, w.cap, &w.p, ",\"version\":\"%u.%u\"", (unsigned)(a[i].version >> 16), (unsigned)(a[i].version & 0xFFFF)) ||
            !put_text(w, "path", a[i].path) || !json_put(w.out, w.cap, &w.p, ",\"apps_page\":%s}", a[i].apps_page ? "true" : "false")) {
            w.full(i);
            break;
        }
    }
    free(dir);
    free(e);
    free(a);
    return w.end();
}

// ---- files
static int list_files(CoreCtx *c, const char *query, int from, char *out, int cap, int *status)
{
    char path[FS_PATH_MAX];
    if (!svc_qfield(query, "path", path, sizeof(path)) || !path[0]) {
        strcpy(path, "/");
    }
    FsEntry *e = 0;
    int ecap = 0;
    bool cut = false;
    const int n = ListGrow::read(c->fs, path, &e, &ecap, 0, &cut);
    if (n < 0) {
        free(e);
        if (c->fs->loading()) {
            return svc_list_fail(out, cap, status, 503, "The folder is still being fetched. Ask again in a moment.");
        }
        const char *why = c->fs->why();
        return svc_list_fail(out, cap, status, 404, why[0] ? why : "This folder cannot be read");
    }
    ListW w(out, cap, "files");
    for (int i = from; i < n; i++) {
        if (!w.item() || !put_name(w, "name", e[i].name) || !put_bool(w, "dir", e[i].dir) || !put_size(w, e[i].size) || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    free(e);
    return w.end(cut ? ",\"cut\":true" : 0);
}

// ---- panels (D10, D11): the core's own (record 12 of its .cor), else MACHINE and MEDIA of what every core knows. A row's name with a leading '=' is its value.
static const char *panel_value(void *user, const PanelRow &r, char *buf, int n)
{
    CoreCtx *c = (CoreCtx *)user;
    if (!r.setting) {
        return r.name[0] == '=' ? r.name + 1 : ops_state(c, r.name);
    }
    for (int i = 0; c->settings && i < c->desc->nsettings; i++) {
        const char *a = c->desc->settings[i].key, *b = r.name;
        while (*a && *b && (*a == *b || (*a == ' ' && *b == '_'))) {
            a++;
            b++;
        }
        if (!*a && !*b && c->desc->settings[i].kind == 2) {
            return c->settings->text(i)[0] ? "set" : 0;          // a secret is never shown
        }
    }
    snprintf(buf, n, "set.%s", r.name);
    return ops_state(c, buf);
}

static int default_panels(CoreCtx *c, PanelDef (*p)[2], char *core, int ncore, char (*label)[PANEL_ROWS_MAX][24])
{
    memset(p, 0, sizeof(*p));
    PanelDef &m = (*p)[0], &d = (*p)[1];
    auto add = [](PanelDef &to, const char *l, const char *name) {
        if (to.nrows < PANEL_ROWS_MAX) {
            PanelRow &r = to.row[to.nrows++];
            r.label = l;
            r.name = name;
        }
    };
    m.title = "MACHINE";
    snprintf(core, ncore, "=%s %s", c->desc->cor_name ? c->desc->cor_name : "", c->core_version);
    add(m, "Core", core);
    add(m, "Picture", "video.line");
    add(m, "Up", "machine.uptime");
    d.title = "MEDIA";
    for (int i = 0; i < c->desc->nmedia && i < PANEL_ROWS_MAX - 2; i++) {
        char *l = (*label)[i];
        snprintf(l, sizeof((*label)[0]), "%s", c->desc->media[i].name);
        const size_t n = strlen(l);
        if (n && l[n - 1] == ':') {
            l[n - 1] = 0;
        }
        add(d, l, c->desc->media[i].state);
    }
    add(d, "SD", "media.sd");
    add(d, "USB0", "media.usb0");
    return 2;
}

static int list_panels(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
{
    const UiExtra *u = uix_loaded();
    if (u && u->npanels) {
        return panels_list(u->panel, u->npanels, panel_value, c, from, out, cap, status);
    }
    struct Def {
        PanelDef p[2];
        char core[64];
        char label[PANEL_ROWS_MAX][24];
    };
    Def *d = (Def *)malloc(sizeof(Def));                       // on the heap: the request's task has a small stack
    if (!d) {
        return svc_list_fail(out, cap, status, 503, "Not enough memory for the list");
    }
    const int np = default_panels(c, &d->p, d->core, sizeof(d->core), &d->label);
    const int n = panels_list(d->p, np, panel_value, c, from, out, cap, status);
    free(d);
    return n;
}

const SvcList core_lists[] = {
    { "settings", list_settings }, { "configs", list_configs }, { "media", list_media }, { "apps", list_apps }, { "files", list_files }, { "panels", list_panels },
};
const int core_nlists = sizeof(core_lists) / sizeof(core_lists[0]);
