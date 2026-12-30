// T389 3.2: the lists of a core. Each runs on the task of the request: it reads the settings, the states and the medium itself and takes nothing the menu's task keeps for its pages.
#include "opdesc.h"
#include "appops.h"
#include "appindex.h"
#include "configlist.h"
#include "contrib.h"
#include "listgrow.h"
#include "mediarec.h"
#include "ops_glue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

static bool put_size(ListW &w, uint64_t v)         // the board's printf has no %llu
{
    if (!fs_size_known(v)) {
        return json_put(w.out, w.cap, &w.p, ",\"size\":null");
    }
    char t[21];
    int i = sizeof(t) - 1;
    t[i] = 0;
    do {
        t[--i] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    return json_put(w.out, w.cap, &w.p, ",\"size\":%s", t + i);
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
        }
        if (!ok || !json_put(w.out, w.cap, &w.p, "}")) {
            w.full(i);
            break;
        }
    }
    free(e);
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

const SvcList core_lists[] = {
    { "settings", list_settings }, { "configs", list_configs }, { "media", list_media }, { "apps", svc_list_apps }, { "files", list_files },
};
const int core_nlists = sizeof(core_lists) / sizeof(core_lists[0]);
