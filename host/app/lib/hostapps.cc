#include "hostapps.h"
#include "appops.h"
#include "hostops.h"
#include "host_core_flow_fileops.h"
#include "setloc.h"
#include "setloc_corefs.h"
#include "host_core_rows.h"
#include "ops_glue.h"
#include "keyboard.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>

namespace {

#define ACTS_MAX 12
struct Act {
    int host;                            // HAPP_*, 0: an application's
    char label[40], app[U2A3_NAME_MAX], action[32];
};

struct LogTo : LibLog {
    void (*fn)(const char *);
    void line(const char *t) { if (fn) { fn(t); } }
};

// What a menu of the base asks its host (menuctl.h): the information lines of a core's System page and the way back to the host, neither of which these menus have.
struct HostMenu : MenuHost {
    void info(int, char *out, int n) { if (n) { out[0] = 0; } }
    bool return_to_host(char *msg, int n) { snprintf(msg, n, "This is the host."); return false; }
};
HostMenu g_mh;

struct Rig {
    HostAppsEnv env;
    LibLoader *ld;
    AppIndex idx;
    CoreLock lock;
    AppHost *app;
    LogTo log;
    char file[FS_PATH_MAX];              // what the application that is open was opened with
    bool was_busy;
    uint32_t page_gen;                   // the index's scan the host has drawn the page Apps from
    // what was picked on the page Apps says there that it closed
    bool from_page, page_screens;        // page_screens: its screens have been up
    char page_keep[U2A3_NAME_MAX];       // the application in the page's cursor
    char page_ran[U2A3_NAME_MAX];       // the application whose screens were up
    // the question which action
    Act act[ACTS_MAX];
    int nact, sel;
    char act_path[FS_PATH_MAX];
    explicit Rig(const HostAppsEnv &e) : env(e), ld(0), lock(e.os), app(0), was_busy(false), page_gen(0), from_page(false), page_screens(false), nact(0), sel(0)
    {
        page_keep[0] = 0;
        page_ran[0] = 0;
        file[0] = act_path[0] = 0;
        log.fn = e.log;
    }
};
Rig *g;

CoreDesc g_none;                         // the host's descriptor: no settings, tasks or media; menu_first keeps the group io null for applications (D3)

void rescan() { g->app->rescan_if_changed(&g->log); }

bool ends_in(const char *path, const char *ext)
{
    const size_t n = strlen(path), e = strlen(ext);
    return n > e && !strcasecmp(path + n - e, ext);
}

// ---- D16: app.add --------------------------------------------------------------------------------------------------------------------
bool field_name(const char *f)                    // the packer's rule: 1 to 15 of [a-z0-9_] and a NUL inside the field
{
    int n = 0;
    while (n < U2A3_NAME_MAX && f[n]) {
        const char c = f[n++];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return n > 0 && n < U2A3_NAME_MAX;
}

bool head_of(const char *path, U2a3Header *h)
{
    CoreFile *f = g->env.fs->open(path, false);
    if (!f) {
        return false;
    }
    const bool ok = f->read(0, h, sizeof(*h)) && h->magic == U2A3_MAGIC && h->header_size == U2A3_HEADER_SIZE && h->format_version == U2A3_FORMAT_VERSION;
    g->env.fs->close(f);
    return ok;
}

// The file of the application `name` in the folder `dir` (the first of the listing, as the scan counts it).
bool file_of_app(const char *dir, const char *name, char *file, int n, uint32_t *ver)
{
    FsEntry *e = (FsEntry *)malloc(sizeof(FsEntry) * LIB_LIST_MAX);
    if (!e) {
        return false;
    }
    bool hit = false;
    const int ne = g->env.fs->list(dir, e, LIB_LIST_MAX);
    for (int i = 0; i < ne && !hit; i++) {
        char p[APP_PATH_MAX];
        U2a3Header h;
        if (e[i].dir || !ends_in(e[i].name, LIB_EXT) || snprintf(p, sizeof(p), "%s/%s", dir, e[i].name) >= (int)sizeof(p) || !head_of(p, &h) || h.kind != U2A3_KIND_APP) {
            continue;
        }
        h.name[U2A3_NAME_MAX - 1] = 0;
        if (!strcasecmp(h.name, name)) {
            hit = snprintf(file, (size_t)n, "%s", e[i].name) < n;
            *ver = h.version;
        }
    }
    free(e);
    return hit;
}

// Where app.add copies to: the apps folder of the MultiCore folder (the pointer), else the one beside the cores folder the host reads (the card, then the sticks, either
// layout: the folders the page Apps lists, appindex.cc). False: there is no cores folder on any medium.
bool apps_dir(char *out, int n)
{
    if (setloc_app_dir(0, out, n)) {
        return true;
    }
    SetIoCoreFs io(g->env.fs);
    char roots[SETLOC_VOLS_MAX][SETLOC_ROOT_MAX];
    const int nr = setloc_roots(roots, SETLOC_VOLS_MAX, true);
    for (int r = 0; r < nr; r++) {
        char dirs[2][SETLOC_PATH_MAX];
        const int nd = setloc_cores_dirs(io, roots[r], dirs);
        for (int d = 0; d < nd; d++) {
            if (io.exists(dirs[d])) {
                return snprintf(out, (size_t)n, "%s/%s", dirs[d], APP_SHARED_FOLDER) < n;
            }
        }
    }
    return false;
}

int file_kind(const char *path)
{
    U2a3Header h;
    return g && head_of(path, &h) ? (int)h.kind : -1;
}

bool add_plan(const char *path, HcAppPlan *p, char *why, int n)
{
    memset(p, 0, sizeof(*p));
    rescan();
    U2a3Header h;
    const char *invalid = "Not added: this is not a valid application file.";
    if (!head_of(path, &h) || (h.kind != U2A3_KIND_APP && h.kind != U2A3_KIND_LIB)) {
        snprintf(why, n, "%s", invalid);
        return false;
    }
    if (h.kind == U2A3_KIND_LIB) {
        snprintf(why, n, "Not added: this is a library, not an application.");
        return false;
    }
    if (!field_name(h.name)) {
        snprintf(why, n, "Not added: the name in the file is not 1 to 15 of a-z, 0-9 and _.");
        return false;
    }
    if (!strcmp(h.name, "registry") || !strcmp(h.name, "netdrives")) {
        snprintf(why, n, "Not added: %s is a part of the host.", h.name);
        return false;
    }
    AppEntry *e = (AppEntry *)malloc(sizeof(AppEntry));
    if (!e || !AppIndex::read_file(g->env.fs, path, *e, &g->log)) {
        free(e);
        snprintf(why, n, "%s", invalid);                 // the menu record
        return false;
    }
    const uint32_t need = e->base_need;
    const bool abi = e->abi_ok;
    AppIndex::drop_entry(*e);
    free(e);
    const uint32_t have = U2A3_VERSION(U2A_ABI_MAJOR, U2A_BASE_MINOR);
    if (need > have) {
        snprintf(why, n, "Not added: %s needs base %u.%u, this host has %u.%u.", h.name, (unsigned)(need >> 16), (unsigned)(need & 0xFFFF), (unsigned)(have >> 16),
                 (unsigned)(have & 0xFFFF));
        return false;
    }
    if (!abi) {
        snprintf(why, n, "Not added: %s was built for another base.", h.name);
        return false;
    }
    if (!apps_dir(p->dir, sizeof(p->dir))) {
        snprintf(why, n, "Not added: there is no MultiCore folder.");
        return false;
    }
    memcpy(p->name, h.name, sizeof(p->name));
    p->ver = h.version;
    if (file_of_app(p->dir, h.name, p->as, sizeof(p->as), &p->old_ver)) {
        return true;                                      // the same application: its file is the one replaced
    }
    snprintf(p->as, sizeof(p->as), "%s" LIB_EXT, h.name);
    char dst[APP_PATH_MAX];
    uint64_t size = 0;
    bool dir = false;
    if (snprintf(dst, sizeof(dst), "%s/%s", p->dir, p->as) < (int)sizeof(dst) && g->env.fs->stat(dst, &size, &dir)) {
        snprintf(why, n, "Not added: %s in the apps folder is another file.", p->as);     // applications with different names never overwrite each other
        return false;
    }
    bool there = false;
    for (int i = 0; i < g->idx.count(); i++) {
        there |= !strcasecmp(g->idx.at(i)->name, p->name);
    }
    if (!there && g->idx.count() >= APPS_MAX) {
        snprintf(why, n, "Not added: %d applications are there already.", APPS_MAX);
        return false;
    }
    return true;
}

void add_done(const HcAppPlan &p, const char *dst, char *note, int n)
{
    g->idx.forget();                                      // a file of the same size is not noticed otherwise
    rescan();
    char ver[16];
    snprintf(ver, sizeof(ver), "%u.%u", (unsigned)(p.ver >> 16), (unsigned)(p.ver & 0xFFFF));
    const AppEntry *first = g->idx.find(p.name);
    AppEntry *e = (AppEntry *)malloc(sizeof(AppEntry));
    if (!e || !AppIndex::read_file(g->env.fs, dst, *e, &g->log)) {
        snprintf(note, n, "%s %s is in the apps folder.", p.name, ver);
    } else {
        if (first && strcasecmp(first->path, dst)) {
            snprintf(note, n, "%s %s is copied. The file used is %s.", p.name, ver, first->path);
        } else if (e->standalone_only) {
            snprintf(note, n, "%s %s is in the apps folder. It does not run under the MultiCore host.", p.name, ver);
        } else if (!g->idx.offered(*e) || !AppIndex::available(*e, g->ld)) {
            snprintf(note, n, "%s %s is in the apps folder. It runs in cores only.", p.name, ver);
        } else if (g->idx.on_page(*e)) {
            snprintf(note, n, "%s %s is in the apps folder. Start it with F6.", p.name, ver);
        } else {
            snprintf(note, n, "%s %s is in the apps folder. It starts with its files, not from F6.", p.name, ver);
        }
        AppIndex::drop_entry(*e);
    }
    free(e);
}
const HcAppAdd g_add = { add_plan, add_done, file_kind };

// ---- D17: the rows of the page Apps (hc_apps_list) --------------------------------------------------------------------------------------
const AppEntry *page_entry(int i)
{
    for (int k = 0; g && k < g->idx.count(); k++) {
        const AppEntry *e = g->idx.at(k);
        if (g->idx.on_page(*e) && !i--) {
            return e;
        }
    }
    return 0;
}

int page_count() { return g ? g->idx.page_count() : 0; }

bool page_row(int i, char *name, int nn, char *ver, int vn)
{
    const AppEntry *e = i >= 0 ? page_entry(i) : 0;
    if (!e) {
        return false;
    }
    snprintf(name, nn, "%s", e->name);
    snprintf(ver, vn, "%u.%u", (unsigned)(e->version >> 16), (unsigned)(e->version & 0xFFFF));
    return true;
}

int page_sel()
{
    for (int i = 0; const AppEntry *e = page_entry(i); i++) {
        if (!strcmp(e->name, g->page_keep)) {
            return i;
        }
    }
    return 0;                                                    // its application went: the first
}

void page_select(int i)
{
    if (const AppEntry *e = i >= 0 ? page_entry(i) : 0) {
        snprintf(g->page_keep, sizeof(g->page_keep), "%s", e->name);
    }
}

void page_open();
const HcAppsList g_list = { page_count, page_row, page_sel, page_select, page_open };

int open_hook(CoreCtx *c, const char *app, const char *action, const char *file, char *msg, int msglen)
{
    rescan();                                                    // a file that was just copied is found
    const int rc = AppHost::open_op(c, app, action, file, msg, msglen);
    if (rc == OPE_OK) {
        snprintf(g->file, sizeof(g->file), "%s", file ? file : "");
    }
    return rc;
}

void open_and_tell(const char *app, const char *action, const char *file)
{
    char msg[200] = "";
    if (open_hook(hostops_ctx(), app, action, file, msg, sizeof(msg)) != OPE_OK) {
        g->env.note(msg, true);
    }
}

void page_open()
{
    const AppEntry *e = page_entry(page_sel());
    if (!e) {
        return;
    }
    char name[U2A3_NAME_MAX];
    snprintf(name, sizeof(name), "%s", e->name);                 // the open reads the folders again
    snprintf(g->page_keep, sizeof(g->page_keep), "%s", name);
    g->from_page = true;
    g->page_screens = false;
    open_and_tell(name, "", "");
}

const char *file_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

void add_act(int host, const char *label, const char *app, const char *action)
{
    if (g->nact >= ACTS_MAX) {
        return;
    }
    Act &a = g->act[g->nact++];
    a.host = host;
    snprintf(a.label, sizeof(a.label), "%s", label);
    snprintf(a.app, sizeof(a.app), "%s", app);
    snprintf(a.action, sizeof(a.action), "%s", action);
}

// The `[[file_action]]` entries of the applications for this file, in the order of the applications and of their records.
void app_actions(const char *path)
{
    uint64_t size = 0;
    bool dir = false;
    g->env.fs->stat(path, &size, &dir);
    for (int i = 0; i < g->idx.count(); i++) {
        const AppEntry *e = g->idx.at(i);
        if (!g->idx.offered(*e) || !g->idx.available(*e, g->ld)) {
            continue;
        }
        for (int k = 0; k < e->host.nfile_actions; k++) {
            const LibFileActionDecl &fa = e->host.file_actions[k];
            bool hit = false;
            for (int x = 0; x < fa.next; x++) {
                hit |= ends_in(path, fa.ext[x]);
            }
            if (hit && fa.nsize_in) {
                bool in = false;
                for (int x = 0; x < fa.nsize_in; x++) {
                    in |= fa.size_in[x] == size;
                }
                hit = in;
            }
            if (!hit || strcmp(fa.op, "app.open")) {             // the host has no operations of a core
                continue;
            }
            const char *app = e->name, *action = "";
            for (int b = 0; b < fa.nbind; b++) {
                if (fa.bind[b].kind == BIND_STR && !strcmp(fa.bind[b].arg, "app")) {
                    app = fa.bind[b].s;
                } else if (fa.bind[b].kind == BIND_STR && !strcmp(fa.bind[b].arg, "action")) {
                    action = fa.bind[b].s;
                }
            }
            add_act(0, fa.label, app, action);
        }
    }
}

void take_act(int i)
{
    const Act a = g->act[i];
    char path[FS_PATH_MAX];
    snprintf(path, sizeof(path), "%s", g->act_path);
    g->nact = 0;
    if (a.host) {
        g->env.host_action(path, a.host);
    } else {
        open_and_tell(a.app, a.action, path);
    }
}

// The labels of the applications' actions for a file, for the File Browser's footer and panel (from the index as it stands: a row draws no folder).
void labels_of(const char *path, char *out, int n)
{
    out[0] = 0;
    if (!g) {
        return;
    }
    const int was = g->nact;
    if (was) {
        return;                                                  // the choice is open: its list stays
    }
    app_actions(path);
    int p = 0;
    for (int i = 0; i < g->nact && p < n - 1; i++) {
        p += snprintf(out + p, n - p, "%s%s", i ? " / " : "", g->act[i].label);
    }
    g->nact = 0;
}

// ---- the pages ------------------------------------------------------------------------------------------------------------------------------
#define ROWS 6                           // lines of a list on a page

void copy_n(char *out, int cap, const char *s, int n)          // the board's printf has no precision
{
    int l = 0;
    while (l < n && l < cap - 1 && s[l]) {
        out[l] = s[l];
        l++;
    }
    out[l] = 0;
}

// A text in the lines of a page from line `at`: at a newline, else 100 characters, cut at a space where there is one. Returns the next line.
int text_lines(HcPage *pg, int at, int max, const char *p)
{
    while (*p && at < max) {
        int len = 0;
        while (p[len] && p[len] != '\n') {
            len++;
        }
        int cut = len > 100 ? 100 : len;
        for (int i = cut; len > 100 && i > 60; i--) {
            if (p[i] == ' ') {
                cut = i;
                break;
            }
        }
        char ln[124];
        copy_n(ln, sizeof(ln), p, cut);
        hp_line(pg, at++, HCT_INK, ln);
        p += cut;
        while (*p == ' ' || *p == '\n') {
            p++;
        }
    }
    return at;
}

void row_line(HcPage *pg, int at, bool sel, const char *text)
{
    char ln[124] = "  ";
    ln[0] = sel ? '>' : ' ';
    copy_n(ln + 2, sizeof(ln) - 2, text, 110);
    hp_line(pg, at, sel ? HCT_OK : HCT_INK, ln);
}

void list_page(HcPage *pg, const char *const *items, int n, int sel)
{
    const int first = sel >= ROWS ? sel - ROWS + 1 : 0;
    for (int i = 0; i < ROWS && first + i < n; i++) {
        row_line(pg, i, first + i == sel, items[first + i]);
    }
    snprintf(pg->pct, sizeof(pg->pct), "%d / %d", sel + 1, n);
    snprintf(pg->hint, sizeof(pg->hint), "UP/DOWN select    RETURN takes it    <- cancels");
}

void dialog_page(HcPage *pg, const DlgView &v)
{
    const char *who = v.title[0] ? v.title : g->app->open_name();
    switch (v.kind) {
    case DK_MESSAGE:
        hp_page(pg, HCT_HOST, who);
        text_lines(pg, 0, ROWS, v.text);
        snprintf(pg->hint, sizeof(pg->hint), "RETURN continues");
        hp_ok(pg);
        break;
    case DK_BUTTONS: {
        const bool yes = (v.buttons & SVC_BUTTON_YES) != 0, no = (v.buttons & SVC_BUTTON_NO) != 0;
        hp_page(pg, HCT_WARN, who);
        text_lines(pg, 0, ROWS - 1, v.text);
        if (yes && no) {
            hp_line(pg, ROWS - 1, HCT_OK, v.caret ? "  Yes    > No" : "> Yes      No");
            snprintf(pg->hint, sizeof(pg->hint), "Y yes    N no    RETURN takes the marked one    <- cancels");
            hp_choice(pg, "yes", "Yes", 'y');
            hp_choice(pg, "no", "No", 'n');
        } else {
            snprintf(pg->hint, sizeof(pg->hint), "RETURN continues    <- cancels");
            hp_yesno(pg, yes ? "Yes" : "Continue", KEY_RETURN, no ? "No" : "Cancel");
        }
        break;
    }
    case DK_CHOOSE: {
        hp_page(pg, HCT_HOST, who);
        static const char *rows[24];                             // the rows for a client: 24 around the cursor
        const int sel = v.first + (v.sel - v.first), from = sel > 12 ? sel - 12 : 0;
        const int n = v.nitems - from < 24 ? v.nitems - from : 24;
        for (int i = 0; i < n; i++) {
            rows[i] = g->app->dialog().choice(from + i);
        }
        list_page(pg, rows, n, sel - from);
        snprintf(pg->pct, sizeof(pg->pct), "%d / %d", sel + 1, v.nitems);
        pg->rows = rows;
        pg->nrows = n;
        pg->sel = sel - from;
        break;
    }
    case DK_TEXT: {
        hp_page(pg, HCT_HOST, who);
        pg->input = true;
        const int n = (int)strlen(v.input), max = (int)sizeof(pg->typed) - 1;
        snprintf(pg->typed, sizeof(pg->typed), "%s", n > max ? v.input + n - max : v.input);
        snprintf(pg->hint, sizeof(pg->hint), "type it    RETURN takes it    <- cancels");
        break;
    }
    case DK_PICK_FILE:
    case DK_PICK_FOLDER: {
        hp_page(pg, HCT_HOST, who);
        hp_line(pg, 0, HCT_MUTED, v.input);
        const int sel = v.sel - v.first, first = sel >= ROWS ? sel - ROWS + 1 : 0;
        for (int i = 0; i < ROWS && first + i < v.rows; i++) {
            row_line(pg, 1 + i, first + i == sel, v.row[first + i]);
        }
        snprintf(pg->pct, sizeof(pg->pct), "%d / %d", v.nitems ? v.sel + 1 : 0, v.nitems);
        snprintf(pg->hint, sizeof(pg->hint), "UP/DOWN select    RETURN takes it    ESC one folder up    <- cancels");
        break;
    }
    default:                             // the bar
        hp_page(pg, HCT_HOST, v.bar_title[0] ? v.bar_title : g->app->open_name());
        hp_line(pg, 0, HCT_INK, v.bar_text);
        pg->bar = v.bar_total > 0 ? (int)((int64_t)v.bar_value * 100 / v.bar_total) : 0;
        pg->bar = pg->bar > 100 ? 100 : pg->bar;
        snprintf(pg->hint, sizeof(pg->hint), "working    no key stops it");
        break;
    }
}

}  // namespace

void hostapps_init(const HostAppsEnv &env)
{
    if (g) {
        return;
    }
    g = new Rig(env);
    CoreCtx *c = hostops_ctx();
    memset(&g_none, 0, sizeof(g_none));
    g_none.cor_name = "";
    g_none.title = g_none.short_title = "Host";
    g_none.menu_first = true;
    c->desc = &g_none;
    c->fs = env.fs;
    c->io = env.io;
    g->ld = new LibLoader(env.lh, ops_of(c), U2A_BASE_MINOR);
    g->ld->add_services();
    g->ld->set_board_io(env.io);
    g->ld->set_local(env.local);
    g->app = new AppHost(c, g->ld, &g->idx, env.os, &g->lock, 0, &g_mh);
    g->app->set_note_sink(env.note);
    g->app->set_text_hook(env.text_screen);
    g->app->install();
    g->app->set_machine_groups(env.net, env.flash_read, env.handover);
    c->app_open = open_hook;
    g->idx.set_multicore(true);                                  // no program that wants the C64 (PRG_APP_NEED), no cartridge tool
    g->idx.set_cart_port(false);
    core_lists_cart_port = false;
    hc_file_labels = labels_of;
    hc_apps_state = hostapps_state;
    hc_apps_rev = hostapps_rev;
    hc_app_add = &g_add;
    hc_apps_list = &g_list;
    rescan();
    g->page_gen = g->idx.generation();
}

void hostapps_reset(void)
{
    if (!g) {
        return;
    }
    hc_file_labels = 0;
    hc_apps_state = 0;
    hc_apps_rev = 0;
    hc_app_add = 0;
    hc_apps_list = 0;
    CoreCtx *c = hostops_ctx();
    c->app_open = 0;
    c->app_close = 0;
    delete g->app;
    g->idx.clear();
    delete g->ld;
    delete g;
    g = 0;
}

bool hostapps_ready(void) { return g != 0; }
AppHost *hostapps_apphost(void) { return g ? g->app : 0; }
LibLoader *hostapps_loader(void) { return g ? g->ld : 0; }

bool hostapps_service(bool may_open)
{
    if (!g) {
        return false;
    }
    const bool was_pending = g->app->busy();
    bool changed = g->app->service(may_open);
    if (g->app->session()) {
        g->page_screens = true;
        snprintf(g->page_ran, sizeof(g->page_ran), "%s", g->app->open_name());
    }
    if (g->app->open_name()[0]) {
        g->was_busy = true;
    } else if (!g->app->busy() && (g->was_busy || (was_pending && may_open))) {
        g->from_page &= g->page_screens;                         // one that never had screens leaves its own sentence on the page
        g->was_busy = false;
        g->env.ended(g->file);
    }
    if (g->from_page && g->page_screens && !g->app->session() && !g->app->pending()) {      // its screens are gone (a resident one stays loaded)
        g->from_page = false;
        rescan();
        char t[U2A3_NAME_MAX + 16];
        snprintf(t, sizeof(t), "%s closed.", g->page_ran);       // the page says it, however it was closed
        g->env.note(t, false);
        changed = true;
    }
    return changed;
}

MenuCtl *hostapps_screen(void) { return g ? g->app->session() : 0; }

void hostapps_open_page(void)
{
    if (!g || g->app->session()) {
        return;
    }
    rescan();                                                    // a file that was just copied is listed
    g->nact = 0;
    g->page_gen = g->idx.generation();
}

uint32_t hostapps_rev(void) { return g ? g->idx.generation() : 0; }

int hostapps_state(void)
{
    if (!g) {
        return 0;
    }
    return g->app->session() ? 3 : g->idx.page_count() > 0 ? 1 : 0;
}

bool hostapps_rescan(void)
{
    if (!g) {
        return false;
    }
    rescan();
    // D16: the page follows the folder, whoever had it read again (here, app.open, app.add, RETURN on a file)
    if (g->page_gen == g->idx.generation()) {
        return false;
    }
    g->page_gen = g->idx.generation();
    return true;
}

bool hostapps_browse(const char *path)
{
    if (!g) {
        return false;
    }
    rescan();
    if (ends_in(path, ".u2a")) {
        open_and_tell("", "", path);
        return true;
    }
    g->nact = 0;
    g->sel = 0;
    snprintf(g->act_path, sizeof(g->act_path), "%s", path);
    const bool cor = ends_in(path, ".cor") || ends_in(path, ".cfw") || ends_in(path, ".ue2"), txu = ends_in(path, ".txu");
    if (cor || txu) {
        add_act(cor ? HAPP_START : HAPP_INSTALL, cor ? "Start" : "Install", "", "");
    }
    app_actions(path);
    if ((cor || txu) && g->nact == 1) {                          // no application: RETURN on such a file does what it did
        g->nact = 0;
        return false;
    }
    if (!g->nact) {
        if (ends_in(path, ".zip")) {
            g->env.note("No application in the folder cores/apps opens this file.", true);
            return true;
        }
        return false;
    }
    if (g->nact == 1) {
        take_act(0);
    }
    return true;
}

bool hostapps_page(HcPage *pg)
{
    memset(pg, 0, sizeof(*pg));
    if (!g) {
        return false;
    }
    if (g->app->session()) {
        return false;
    }
    const DlgView &v = g->app->dialog_view();
    if (v.kind != DK_NONE) {
        dialog_page(pg, v);
    } else if (g->nact > 1) {
        static const char *rows[ACTS_MAX];
        for (int i = 0; i < g->nact; i++) {
            rows[i] = g->act[i].label;
        }
        hp_page(pg, HCT_HOST, file_of(g->act_path));
        list_page(pg, rows, g->nact, g->sel);
        pg->rows = rows;
        pg->nrows = g->nact;
        pg->sel = g->sel;
    } else if (v.bar) {
        dialog_page(pg, v);
    } else {
        return false;
    }
    return true;
}

bool hostapps_key(int k)
{
    if (!g) {
        return false;
    }
    if (g->app->dialog_open()) {
        g->app->dialog_key(k);
        return true;
    }
    if (MenuCtl *s = g->app->session()) {                        // D7: the application's screens have the keys
        if (k >= HC_ACT_KEY(0)) {
            return false;                                        // a client's intent for the host: it does not wait for an application that is open (S7)
        }
        if (s->key(k) == MenuCtl::R_CLOSE) {
            char why[160], name[U2A3_NAME_MAX];
            snprintf(name, sizeof(name), "%s", g->app->open_name());
            if (!g->app->close_session(why, sizeof(why))) {
                s->say(why, true);
            } else {
                snprintf(why, sizeof(why), "%s closed.", name);
                g->env.note(why, false);
            }
        }
        return true;
    }
    if (g->nact > 1) {
        if (k == KEY_UP && g->sel > 0) {
            g->sel--;
        } else if (k == KEY_DOWN && g->sel + 1 < g->nact) {
            g->sel++;
        } else if (k == KEY_RETURN) {
            take_act(g->sel);
        } else if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT || k == 0x60) {          // 0x60: the C64's left arrow
            g->nact = 0;
        }
        return true;
    }
    return g->app->dialog().bar_on();                            // under the bar's page no key reaches the menu
}

bool hostapps_answer(const char *text, char *why, int n)
{
    if (!g || !g->app->dialog_open()) {
        snprintf(why, n, "The question is not open any more.");
        return false;
    }
    if (!text) {
        g->app->dialog_key(KEY_BREAK);
        return true;
    }
    return g->app->dialog().answer(text, why, n);
}

bool hostapps_leave(char *why, int n)
{
    if (!g) {
        return true;
    }
    g->nact = 0;
    g->from_page = false;
    if (g->app->working()) {
        snprintf(why, n, "%s is still working: the core is not started.", g->app->open_name());
        return false;
    }
    char w[160];
    if (g->app->busy() && !g->app->leave_app(false, w, sizeof(w)) && g->env.log) {
        g->env.log(w);                                           // D6: it does not answer; the FPGA is loaded anew anyway
    }
    return true;
}
