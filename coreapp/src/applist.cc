// T324 D4: the list `apps` of the service (appops.h). Apart from the operations, so that a build with the operations and without the service's lists links.
#include "appops.h"
#include "appindex.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool core_lists_cart_port = true;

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
    if (ok && a->apps_page) {                       // T324 D16: the list marks what is on the page Apps, by AppIndex's rule; on the network's task, so the file is read here, no member of the index is touched
        AppEntry *e = (AppEntry *)malloc(sizeof(AppEntry));
        a->apps_page = false;
        if (e && AppIndex::read_file(c->fs, a->path, *e, 0)) {
            a->apps_page = AppIndex::page_rule(*e);
            AppIndex::drop_entry(*e);
        }
        free(e);
    }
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
            !json_put(w.out, w.cap, &w.p, ",\"path\":") || !json_put_string(w.out, w.cap, &w.p, a[i].path) ||
            !json_put(w.out, w.cap, &w.p, ",\"apps_page\":%s}", a[i].apps_page ? "true" : "false")) {
            w.full(i);
            break;
        }
    }
    free(dir);
    free(e);
    free(a);
    return w.end();
}
