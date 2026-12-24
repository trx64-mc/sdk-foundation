// Where a core's configs are, their list, and the start with one (T198; T354 step 2: the kernel's part of the media block's file). A config is "<core folder>/configs/<name>.cfg": the host names one in the hand-over
// page and any core starts with it, with media or without (the settings are read from its file; the mounts it holds are the media block's to put in, mediamounts.cc). Saving and loading a config is the block's.
#include "mediarec.h"
#include "cfgfile.h"
#include "configlist.h"
#include <stdio.h>
#include <string.h>

bool config_core_folder(CoreCtx *c, char *out, int n)
{
    out[0] = 0;
    if (!c->cfg_path[0]) {
        return false;
    }
    const char *slash = strrchr(c->cfg_path, '/');
    if (!slash || slash == c->cfg_path || (int)(slash - c->cfg_path) + 1 >= n) {
        return false;
    }
    memcpy(out, c->cfg_path, (size_t)(slash - c->cfg_path));
    out[slash - c->cfg_path] = 0;
    return true;
}

bool configs_dir(CoreCtx *c, char *out, int n)
{
    char cf[260];
    return config_core_folder(c, cf, sizeof(cf)) && config_dir_path(cf, false, out, n);
}

bool config_file_of(CoreCtx *c, const char *name, bool legacy, char *out, int n)
{
    char cf[260];
    return config_core_folder(c, cf, sizeof(cf)) && config_file_path(cf, name, legacy, out, n);
}

static int s_list_reads;                                   // the directory reads of configs_list (the bench counts them, S15)
int configs_list_reads(void) { return s_list_reads; }

static void list_dir(CoreCtx *c, const char *dir, bool legacy, ConfigList *l)
{
    static FsEntryShort raw[CONFIG_DIR_ENTRIES];
    s_list_reads++;
    int n = c->fs->list_short(dir, raw, CONFIG_DIR_ENTRIES);
    if (!legacy && n > 0) {
        // an interrupted save (power loss) is put right before the list is made: X.bak without X.cfg is the old config and comes back, leftovers go
        struct G { static const char *get(void *ctx, int i, bool *d) { FsEntryShort *e = (FsEntryShort *)ctx; *d = e[i].dir; return e[i].cut ? 0 : e[i].name; } };
        static ConfigFix fix;
        configlist_fix_plan(&fix, n, G::get, raw);
        bool changed = false;
        for (int i = 0; i < fix.n; i++) {
            char from[400], to[400];
            snprintf(from, sizeof(from), "%s/%s", dir, fix.act[i].file);
            snprintf(to, sizeof(to), "%s/%s", dir, fix.act[i].to);
            changed |= fix.act[i].recover ? c->fs->rename(from, to) : c->fs->remove(from);
        }
        if (changed) {
            s_list_reads++;
            n = c->fs->list_short(dir, raw, CONFIG_DIR_ENTRIES);
        }
    }
    for (int i = 0; i < n; i++) {
        if (!raw[i].cut) {
            configlist_add(l, raw[i].name, raw[i].dir, legacy);
        }
    }
}

int configs_list(CoreCtx *c, ConfigList *l)
{
    configlist_clear(l);
    char cf[260], d[300];
    if (!config_core_folder(c, cf, sizeof(cf))) {
        return -1;
    }
    if (config_dir_path(cf, false, d, sizeof(d))) {
        list_dir(c, d, false, l);
    }
    if (config_dir_path(cf, true, d, sizeof(d))) {
        list_dir(c, d, true, l);
    }
    configlist_sort(l);
    return l->n;
}

// The list the menu and the state read: read once and kept until a save, a load or a start changes the folder (S15). The operations below drop it.
static ConfigList s_cache;
static bool s_cache_ok;
void config_cache_drop(void) { s_cache_ok = false; }
int configs_cached(CoreCtx *c, const ConfigList **out)
{
    if (!s_cache_ok) {
        configs_list(c, &s_cache);
        s_cache_ok = true;
    }
    *out = &s_cache;
    char cf[260];
    return config_core_folder(c, cf, sizeof(cf)) ? s_cache.n : -1;
}

// The file of a config: configs/<name>.cfg; a media set of before T198 is copied there first (verified, the .mnt stays). path is the file to read and to keep writing to;
// false when the config is not there at all.
bool config_resolve_file(CoreCtx *c, const char *name, char *path, int n)
{
    uint64_t size;
    bool dir;
    char legacy[330];
    if (!config_file_of(c, name, false, path, n)) {
        return false;
    }
    if (c->fs->stat(path, &size, &dir) && !dir) {
        return true;
    }
    if (!config_file_of(c, name, true, legacy, sizeof(legacy)) || !c->fs->stat(legacy, &size, &dir) || dir || size > 4096) {
        return false;
    }
    static char a[4096], b[4096];
    int got = c->fs->load(legacy, a, sizeof(a));
    char cd[300];
    if (got >= 0 && configs_dir(c, cd, sizeof(cd))) {
        c->fs->mkdir(cd);
        if (c->fs->save(path, a, (uint32_t)got) && c->fs->load(path, b, sizeof(b)) == got && !memcmp(a, b, (size_t)got)) {
            printf("[core] config %s: copied from the media set %s\n", name, legacy);
            config_cache_drop();
            return true;
        }
        c->fs->remove(path);
    }
    snprintf(path, (size_t)n, "%s", legacy);                 // cannot be copied (read only medium): the set is used where it lies
    return true;
}

// The start (T198 D7, P4): the host named a config in the hand-over page. The settings are read from its file instead of the .cfg, so the first frame already runs with its settings
// and mounts (mounts_restore, boot_start). A config that is not there, or a core with no folder, starts plain with a line on the screen.
void config_start(CoreCtx *c, const char *name)
{
    config_cache_drop();
    c->config[0] = 0;
    c->settings_path[0] = 0;
    if (!name || !name[0]) {
        return;
    }
    char path[330];
    if (!c->cfg_path[0] || !c->fs) {
        snprintf(c->notice, sizeof(c->notice), "Config \"%s\": this core has no folder of its own, so it started plain.", name);
        c->notice_pending = true;
        return;
    }
    if (!config_name_ok(name) || !config_resolve_file(c, name, path, sizeof(path))) {
        snprintf(c->notice, sizeof(c->notice), "The config \"%s\" is not there (any more), so the core started plain.", name);
        c->notice_pending = true;
        printf("[core] config %s: not found, plain start\n", name);
        return;
    }
    snprintf(c->config, sizeof(c->config), "%s", name);
    snprintf(c->settings_path, sizeof(c->settings_path), "%s", path);
    printf("[core] config %s: %s\n", name, path);
}
