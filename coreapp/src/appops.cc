// T324 D4: the applications a client sees (appops.h). Its own file, so that the host links it without the core's other lists.
#include "appops.h"
#include "appindex.h"
#include "ops_glue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool core_lists_cart_port = true;

// T104.3 D6: a menu entry of an application (a file action on its type, a node in a tab) opens it by name: the application, the action it is opened with
// (its manifest's word: "write", "dump") and the file the entry was on, empty for a node. It does not wait for the application: the host (apphost.cc) loads
// it on the menu task, and what it says goes to the status line.
static int op_app_open(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (!c->app_open) {
        snprintf(o.msg, o.msglen, "This build has no applications.");
        return OPE_UNSUPPORTED;
    }
    return c->app_open(c, a.s(0), a.s(1), a.s(2), o.msg, o.msglen);
}
static const ArgSpec app_open_args[] = { ARG_STRING("app", 15), ARG_STRING("action", 31), ARG_STRING("file", FS_PATH_MAX - 1) };

// T324 D4, D6: closes the application that is open.
static int op_app_close(CoreCtx *c, const OpArgs &, OpOut &o)
{
    if (!c->app_close) {
        snprintf(o.msg, o.msglen, "This build has no applications.");
        return OPE_UNSUPPORTED;
    }
    return c->app_close(c, o.msg, o.msglen);
}

void ops_register_apps(OpRegistry &r)
{
    r.add_op("app.open", app_open_args, 3, op_app_open);
    r.add_op("app.close", 0, 0, op_app_close);
}

const OpDesc app_op_descs[2] = {
    { "app.open", "Open an application", "Opens an application by its name, with an action and a file if it takes them.", "/app", 2, 0 },
    { "app.close", "Close the application", "Closes the application that is open.", "/closeapp", 0, 0 },
};

// ---- applications: the headers of the files, by the rules of AppIndex::scan (the first of a name counts, at most APPS_MAX) and AppIndex::offered
struct AppRow {
    char name[U2A3_NAME_MAX];
    uint32_t version;
    char path[APP_PATH_MAX];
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
    c->fs->close(f);
    if (ok) {
        h.name[U2A3_NAME_MAX - 1] = 0;
        strcpy(a->name, h.name);
        a->version = h.version;
    }
    return ok;
}

int svc_list_apps(CoreCtx *c, const char *, int from, char *out, int cap, int *status)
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
        if (!w.item() || !json_put(w.out, w.cap, &w.p, "{\"name\":") || !json_put_string(w.out, w.cap, &w.p, a[i].name) || !json_put(w.out, w.cap, &w.p, ",\"version\":\"%u.%u\"", (unsigned)(a[i].version >> 16), (unsigned)(a[i].version & 0xFFFF)) ||
            !json_put(w.out, w.cap, &w.p, ",\"path\":") || !json_put_string(w.out, w.cap, &w.p, a[i].path) || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    free(dir);
    free(e);
    free(a);
    return w.end();
}
