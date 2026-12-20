#include "mediamounts.h"
#include "menubuild.h"
#include "engines.h"
#include "boot.h"
#include "cfgfile.h"
#include "configlist.h"
#include "ops_glue.h"
#include "core_hooks.h"                 // SLOT_MORE (T312)
#include "exec.h"                       // CoreLock::mine (T312: the drops run under the core lock only)
#include <stdio.h>
#include <string.h>
#include <strings.h>

const char *persist_extend(const CoreDesc *d, CoreDesc *out, Setting *store)
{
    *out = *d;
    if (!mounts_have_slots(d)) {
        return 0;
    }
    for (int i = 0; i < d->nsettings; i++) {
        if (!strcasecmp(d->settings[i].key, PERSIST_KEY)) {
            return 0;
        }
    }
    const BaseRow *row = menu_base_row(PERSIST_OP, PERSIST_KEY);      // the row is the base UI TOML's: off by default, it has to be set actively (Alex, 2026-11-04)
    if (!row) {
        return "settings: the base UI TOML has no Persist row";
    }
    if (d->nsettings + 1 > SETTINGS_MAX) {
        return "settings: no room for the Persist item the application adds";
    }
    if (store != d->settings) {
        for (int i = 0; i < d->nsettings; i++) {
            store[i] = d->settings[i];
        }
    }
    menu_base_setting(store[d->nsettings], *row);
    out->settings = store;
    out->nsettings = d->nsettings + 1;
    return 0;
}

bool persist_on(CoreCtx *c)
{
    if (!c->settings) {
        return false;
    }
    if (c->config[0]) {
        return true;                               // T198 D5: a run with a config keeps its mounts in the config
    }
    int i = c->settings->find(PERSIST_KEY);
    return i >= 0 && c->settings->value(i) == 1;
}

// ---- the slots
static int nwin(CoreCtx *c) { return c->desc->window_media ? c->desc->window_media->nslots : 0; }
static int nsec(CoreCtx *c) { return c->desc->sector_media ? c->desc->sector_media->nunits : 0; }
static int neng(CoreCtx *c) { return c->desc->mount_slots ? c->desc->mount_slots->n : 0; }

int mounts_slots(CoreCtx *c)
{
    return nwin(c) + nsec(c) + neng(c);
}

void mounts_slot_name(CoreCtx *c, int idx, char *out, int n)
{
    if (idx < nwin(c)) {
        snprintf(out, n, "%s%d", c->desc->window_media->prefix, idx);
    } else if (idx < nwin(c) + nsec(c)) {
        snprintf(out, n, "%s%d", c->desc->sector_media->prefix, idx - nwin(c));
    } else {
        snprintf(out, n, "%s", c->desc->mount_slots->names[idx - nwin(c) - nsec(c)]);
    }
}

// The engine's text of a slot, null when it is empty. A text too long for a key of the file is as good as none for the file (the slot is mounted all the same).
static const char *engine_spec(CoreCtx *c, int idx)
{
    const MountSlots *ms = c->desc->mount_slots;
    return ms->spec(c, idx - nwin(c) - nsec(c));
}

const char *mounts_slot_spec(CoreCtx *c, int idx)
{
    if (idx >= nwin(c) + nsec(c)) {
        const char *s = engine_spec(c, idx);
        return s && strlen(s) < Settings::MOUNT_VAL_LEN ? s : 0;
    }
    if (!c->eng) {
        return 0;
    }
    if (idx < nwin(c)) {
        const WinSlot &f = c->eng->win.slot[idx];
        return f.mounted && f.spec[0] ? f.spec : 0;
    }
    const SecUnit &h = c->eng->sec.unit[idx - nwin(c)];
    return h.mounted && h.spec[0] ? h.spec : 0;
}

int mounts_unit_source(CoreCtx *c, const char *slot, char *buf, int n)
{
    if (!c || !c->desc || !slot || !buf || n <= 0) {
        return -1;
    }
    buf[0] = 0;
    size_t sl = strlen(slot);
    sl -= sl && slot[sl - 1] == ':';
    for (int i = 0; i < nwin(c) + nsec(c); i++) {
        char name[32];
        mounts_slot_name(c, i, name, sizeof(name));
        if (strlen(name) == sl && !strncasecmp(name, slot, sl)) {
            const char *spec = mounts_slot_spec(c, i);
            if (!spec || !spec[0]) {
                return 0;
            }
            snprintf(buf, n, "%s", spec);
            return 1;
        }
    }
    return -1;
}

static bool slot_mounted(CoreCtx *c, int idx)
{
    if (idx >= nwin(c) + nsec(c)) {
        return engine_spec(c, idx) != 0;
    }
    return c->eng && (idx < nwin(c) ? c->eng->win.slot[idx].mounted : c->eng->sec.unit[idx - nwin(c)].mounted);
}

static void key_of(CoreCtx *c, int idx, char *out, int n)
{
    char name[16];
    mounts_slot_name(c, idx, name, sizeof(name));
    snprintf(out, n, "Mount %s", name);
}

// A line for the screen from the settings (a .cfg that cannot be written), told once
static void take_settings_notice(CoreCtx *c)
{
    const char *n = c->settings->take_notice();
    if (n[0]) {
        snprintf(c->notice, sizeof(c->notice), "%s", n);
        c->notice_pending = true;
    }
}

static void store_slot(CoreCtx *c, int idx)
{
    char key[24];
    key_of(c, idx, key, sizeof(key));
    if (!c->settings->mount_put(key, mounts_slot_spec(c, idx))) {
        take_settings_notice(c);
    }
}

static void changed_idx(CoreCtx *c, int idx)
{
    if (!c->mounts_ready || !persist_on(c)) {
        return;
    }
    if (idx >= 0 && idx < mounts_slots(c)) {
        store_slot(c, idx);
    }
}

void mounts_changed(CoreCtx *c, bool sector, int n)
{
    changed_idx(c, (sector ? nwin(c) : 0) + n);
}

// CoreCtx::mount_changed: slot n of the core's own engine
void mounts_engine_changed(CoreCtx *c, int n)
{
    changed_idx(c, nwin(c) + nsec(c) + n);
}

// SvcCtx::mount_notify: the slots a library marked since the last pass are stored, once each. Under the core lock. Marks wait until the start has mounted what the
// .cfg stores (mounts_ready), as a change of the core's own engine does.
static void config_drop_due(CoreCtx *c);
static void action_drop_due(CoreCtx *c);
static const char *load_under_way(bool *config);
static void store_all(CoreCtx *c);
static bool s_persist_due;                                          // T312 (final review A3, A5): an apply of "Persist medium mounts" came while the menu's job loaded
void mounts_pass(CoreCtx *c)
{
    config_drop_due(c);                                             // T312 (review 2): a stepped config load whose menu closed or whose job ended goes through its cancel path
    action_drop_due(c);                                             // T312 (self-review S4): a file action's job whose menu closed is ended (a load half in is cancelled first)
    if (!c->mounts_ready) {
        return;
    }
    bool cfg;
    if (s_persist_due && !load_under_way(&cfg)) {                   // T312 (final review A3): the store_all the apply left for the end of the load
        s_persist_due = false;
        if (mounts_have_slots(c->desc)) {
            store_all(c);
        }
    }
    for (int i = 0; i < 32 && i < neng(c); i++) {
        if (c->mounts_dirty[i]) {
            c->mounts_dirty[i] = 0;                                 // before the spec is read: a mark that comes in now is stored at the next pass
            changed_idx(c, nwin(c) + nsec(c) + i);
        }
    }
}

// What is mounted now is what the file says (item on), or the file says nothing (item off)
static void store_all(CoreCtx *c)
{
    if (!c->settings) {
        return;
    }
    if (!persist_on(c)) {
        const int pi = c->settings->find(PERSIST_KEY);
        const bool chosen = pi >= 0 && c->settings->layer(pi) == Settings::L_CORE;   // T294 review nit 6: Off is the person's choice (in the fallback start the .cfg's mounts go too), not the start's default
        if (!c->settings->mounts_clear(chosen)) {
            take_settings_notice(c);
        }
        return;
    }
    for (int i = 0; i < mounts_slots(c); i++) {
        store_slot(c, i);
    }
}

// ---- mounting a stored spec
// "folder <path>[, <size> GB]" -> sec_mount_folder's "<path>/<size>"
static int mount_folder_spec(CoreCtx *c, int u, const char *spec, char *msg, int msglen)
{
    char arg[260];
    char path[240];
    char size[16];
    snprintf(path, sizeof(path), "%s", spec + 7);
    const char *gb = "";
    char *comma = strrchr(path, ',');
    if (comma && comma[1] == ' ') {
        int l = (int)strlen(comma + 2);
        const char *t = comma + 2;
        bool digits = l > 3 && !strcmp(t + l - 3, " GB");
        for (int i = 0; digits && i < l - 3; i++) {
            digits = (t[i] >= '0' && t[i] <= '9') || t[i] == '.' || t[i] == ',';
        }
        if (digits) {
            int sl = l - 3 < 15 ? l - 3 : 15;
            memcpy(size, t, (size_t)sl);
            size[sl] = 0;
            gb = size;
            *comma = 0;
        }
    }
    int pl = (int)strlen(path);
    while (pl > 1 && path[pl - 1] == '/') {
        path[--pl] = 0;
    }
    snprintf(arg, sizeof(arg), "%s/%s", path, gb);
    return sec_mount_folder(c, u, arg, msg, msglen);
}

static int mount_spec(CoreCtx *c, int idx, const char *spec, BootUi *ui, char *msg, int msglen)
{
    if (idx < nwin(c)) {
        return win_mount(c, idx, spec, msg, msglen);
    }
    if (idx >= nwin(c) + nsec(c)) {
        return c->desc->mount_slots->mount(c, idx - nwin(c) - nsec(c), spec, msg, msglen);
    }
    int u = idx - nwin(c);
    if (!strncmp(spec, "folder ", 7)) {
        if (ui) {
            ui->message("Media", "Mounting the folder...", false);
        }
        int rc = mount_folder_spec(c, u, spec, msg, msglen);
        if (ui) {
            ui->clear();
        }
        return rc;
    }
    return sec_mount(c, u, spec, msg, msglen);
}

static int eject_idx(CoreCtx *c, int idx, char *msg, int msglen)
{
    if (idx >= nwin(c) + nsec(c)) {
        return c->desc->mount_slots->eject(c, idx - nwin(c) - nsec(c), msg, msglen);
    }
    return idx < nwin(c) ? win_eject(c, idx, msg, msglen) : sec_eject(c, idx - nwin(c), msg, msglen);
}

// A note for the slots that could not be mounted: "HD0: <reason>; DF0: <reason>"
static void add_note(char *notes, int n, const char *slot, const char *why)
{
    int l = (int)strlen(notes);
    if (l < n - 1) {
        snprintf(notes + l, n - l, "%s%s: %s", l ? "; " : "", slot, why);
    }
}

// T312: the file a progress line names: the base name of the path the library reported (ctx.job_progress), else of the spec ("ro /usb0/x.gba": x.gba)
static const char *load_file_name(CoreCtx *c, const char *spec)
{
    const char *p = c->job_path[0] ? c->job_path : spec;
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

// T312 (review 13): a library that keeps answering SLOT_MORE with no progress would be called for ever (at the start: the core never starts). STEP_STALL_MAX answers in a
// row in which the progress it reports does not change (ctx.job_progress(pct, path): CoreCtx::job_pct, 0-100, and CoreCtx::job_path): the load is cancelled as by <- (the
// next calls carry job_cancel); as many again after the cancel: the base stops calling and the slot is ejected. Before the cancel any change is progress (second review 2):
// a percentage that starts again from 0 for a second file or phase, a new path, a percentage that goes down. After the cancel (<- or the base's own) every SLOT_MORE
// answer counts, progress or not (final review A9): a library that ignores the cancel but moves its progress is stopped all the same. One rule for the restore and the
// config job (self-review): the count starts with the first answer, which is compared with the progress the base set before the first call (begin: 0 and no path at the
// start, 0 and the spec's path in a config job), so a library that never reports anything is cancelled after its 256th answer. 256: a 16 MiB cartridge that moves its
// percentage at least once in 256 chunks has chunks of 656 bytes or more (a 32 MiB image: 1,311); at the start every answer renders the boot screen, so 256 answers
// without a change are seconds with nothing moving on it. STEP_STALL_MAX is in mediamounts.h (the menu bounds a file action's job after <- with it, final review A2).
struct StepWatch {
    int pct = 0;                                      // the progress of the last answer, or the one the base set before the first call (begin)
    char path[sizeof(CoreCtx::job_path)] = "";
    int stall = 0;
    bool cut = false;                                 // the load is cancelled: every answer counts (final review A9)
    // Before a slot's first call: the progress the base set for it (the first answer that reports nothing new counts)
    void begin(const CoreCtx *c)
    {
        pct = c->job_pct;
        snprintf(path, sizeof(path), "%s", c->job_path);
        stall = 0;
        cut = false;
    }
    // One SLOT_MORE answer seen with the progress c reports, `cancelled`: the call carried the cancel. True when the run of answers without a change reached
    // STEP_STALL_MAX (a new run starts); from the first answer to a call with the cancel on, the run counts every answer and starts again at that answer
    bool stalled(const CoreCtx *c, bool cancelled)
    {
        if (cancelled && !cut) {
            cut = true;
            stall = 0;
        }
        if (!cut && (c->job_pct != pct || strcmp(c->job_path, path))) {
            pct = c->job_pct;
            snprintf(path, sizeof(path), "%s", c->job_path);
            stall = 0;
            return false;
        }
        if (++stall < STEP_STALL_MAX) {
            return false;
        }
        stall = 0;
        return true;
    }
};

// T312 S3, D3-D5: the restore at the start steps the mount of a slot that may answer SLOT_MORE (MountSlots::steps: a hooks library's slot_mount) when there is a screen.
// Between two chunks the boot screen's message says "<file>: <pct>%" with the percentage the library reports, its last line the cancel key (the boot screen has no status
// line), the board renders (BootUi::tick) and <- cancels (BootUi::keys): the next call carries c->job_cancel, the library lets go of the partial load and the slot is empty
// (D4; one that finished anyway is ejected). A cancel answers 1 with *cancelled set and msg "cancelled"; a load the base stopped (STEP_STALL_MAX) answers 1 with *cancelled
// set and msg "stopped: no progress". Any other slot, or no screen: one call, as before.
static int mount_restore(CoreCtx *c, int idx, const char *spec, BootUi *ui, char *msg, int msglen, bool *cancelled)
{
    *cancelled = false;
    if (!ui || idx < nwin(c) + nsec(c) || !c->desc->mount_slots->steps) {
        return mount_spec(c, idx, spec, ui, msg, msglen);
    }
    c->job_step = true;
    c->job_pct = 0;
    c->job_path[0] = 0;
    bool shown = false, stalled = false;
    StepWatch watch;
    watch.begin(c);
    int rc;
    for (;;) {
        c->job_cancel = *cancelled;                   // ctx.job_cancelled() reads and clears it: every call after <- carries it again
        rc = mount_spec(c, idx, spec, ui, msg, msglen);
        if (rc != SLOT_MORE) {
            break;
        }
        if (watch.stalled(c, *cancelled)) {           // *cancelled: this call carried the cancel
            if (*cancelled) {
                break;                                // the cancel was not taken either: no more calls, the slot is ejected below
            }
            *cancelled = stalled = true;              // no progress: cancelled as by <-
        }
        char text[200];
        snprintf(text, sizeof(text), "%s: %d%s\n\n<- cancels", load_file_name(c, spec), c->job_pct, "%");     // the firmware's printf has no %%
        ui->message("Loading", text, false);
        shown = true;
        ui->tick();
        bool leave = false, cancel = false;
        ui->keys(&leave, &cancel);                    // `leave` is no question here: the ROM wait, the only place that asks it, is over (boot_start step 4)
        *cancelled = *cancelled || cancel;
    }
    c->job_step = false;
    c->job_cancel = false;
    c->job_pct = 0;
    c->job_path[0] = 0;
    if (shown) {
        ui->clear();
    }
    if (*cancelled) {
        if (slot_mounted(c, idx)) {
            char m[160];
            eject_idx(c, idx, m, sizeof(m));
        }
        const int eng_slot = idx - nwin(c) - nsec(c);   // self-review S3: the marks the library set for this slot while it loaded or let go (ctx.mount_notify) go too, or
        if (eng_slot < 32) {                            // the first mounts_pass after the start (mounts_ready is up by then) stores the empty slot over its Mount key (S4)
            c->mounts_dirty[eng_slot] = 0;
        }
        snprintf(msg, msglen, "%s", stalled ? "stopped: no progress" : "cancelled");
        return 1;
    }
    return rc;
}

void mounts_restore(CoreCtx *c, BootUi *ui)
{
    if (!mounts_have_slots(c->desc)) {
        return;
    }
    if (c->settings && persist_on(c)) {
        c->media_restoring = true;                // the machine is held and boot_start releases it: a mount does not reset (desc.h MountSlots)
        char notes[200];
        notes[0] = 0;
        for (int i = 0; i < mounts_slots(c); i++) {
            char key[24], val[Settings::MOUNT_VAL_LEN], name[16], msg[160];
            key_of(c, i, key, sizeof(key));
            if (!c->settings->mount_get(key, val, sizeof(val)) || !val[0]) {
                continue;
            }
            mounts_slot_name(c, i, name, sizeof(name));
            msg[0] = 0;
            bool cancelled = false;
            if (mount_restore(c, i, val, ui, msg, sizeof(msg), &cancelled)) {
                printf("[core] stored medium %s = %s: not mounted: %s\n", name, val, msg);
                if (c->config[0]) {                                   // T198 D12: the note names the medium that is missing
                    char why[240];
                    snprintf(why, sizeof(why), "%s (%s)", val, msg[0] ? msg : "not mounted");
                    add_note(notes, sizeof(notes), name, why);
                } else {
                    char why[200];
                    snprintf(why, sizeof(why), "not mounted (%s)", msg);         // T312: "not mounted (cancelled)", "not mounted (stopped: no progress)"
                    add_note(notes, sizeof(notes), name, cancelled ? why : msg[0] ? msg : "not mounted");
                }
            } else {
                printf("[core] stored medium %s = %s: mounted\n", name, val);
            }
        }
        if (notes[0]) {
            if (c->config[0]) {
                snprintf(c->notice, sizeof(c->notice), "Config \"%s\": left empty - %s. The config is not changed: put the medium back and load it again", c->config, notes);
            } else {
                snprintf(c->notice, sizeof(c->notice), "Stored media not mounted - %s", notes);
            }
            c->notice_pending = true;
        }
        c->media_restoring = false;
    }
    c->mounts_ready = true;
}

// ---- the item's operation
// T312 (final review A3, A5): while the menu's job loads (load_under_way) the store_all waits for the load's end (mounts_pass after it, or the next apply): it would
// store the slot half in (coordinator 2026-12-16: a write that would store a half-loaded slot is refused). The setting itself is stored by settings.set as always.
static int op_persist_apply(CoreCtx *c, const OpArgs &, OpOut &)
{
    bool cfg;
    if (load_under_way(&cfg)) {
        s_persist_due = true;
        return OPE_OK;
    }
    if (c->mounts_ready && mounts_have_slots(c->desc)) {
        s_persist_due = false;
        store_all(c);
    }
    return OPE_OK;
}

// ---- configs (T198; the media sets of T180 D5 are configs without settings, D3)
// A config is "<core folder>/configs/<name>.cfg": the text format of the core's own .cfg, a full copy of the settings (D6) and one "Mount <slot>=<spec>" key per mounted
// slot. A media set of before T198 ("<core folder>/media/<name>.mnt") is listed as a config; the first start or load of one copies it into configs/ (verified, the .mnt stays).
// A run that started with a config, or loaded one, keeps its settings and its mounts in THAT file (D4, D5): the core's own .cfg is not touched.
static bool core_folder(CoreCtx *c, char *out, int n)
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
    return core_folder(c, cf, sizeof(cf)) && config_dir_path(cf, false, out, n);
}

static bool config_path(CoreCtx *c, const char *name, bool legacy, char *out, int n)
{
    char cf[260];
    return core_folder(c, cf, sizeof(cf)) && config_file_path(cf, name, legacy, out, n);
}

enum { SLOTS_ALL = WIN_SLOTS_MAX + SEC_UNITS_MAX + MOUNT_SLOTS_MAX };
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
    if (!core_folder(c, cf, sizeof(cf))) {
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
static void cache_drop(void) { s_cache_ok = false; }
int configs_cached(CoreCtx *c, const ConfigList **out)
{
    if (!s_cache_ok) {
        configs_list(c, &s_cache);
        s_cache_ok = true;
    }
    *out = &s_cache;
    char cf[260];
    return core_folder(c, cf, sizeof(cf)) ? s_cache.n : -1;
}

static bool load_refused(char *msg, int msglen, const char *then);
int config_save(CoreCtx *c, const char *name, char *msg, int msglen)
{
    config_drop_due(c);
    action_drop_due(c);                                             // T312 (self-review S4): nor a file action's job that the closed menu left
    const bool loading = load_refused(msg, msglen, "Save when it is in, or cancel it.");
    if (loading) {                                                  // T312 (second review 4, final review A3): the menu's job loads and its slot is half in: a save would store it
        return 1;
    }
    if (!config_name_ok(name) || config_name_patch(name)) {
        snprintf(msg, msglen, "%s", config_name_ok(name) ? "A config name cannot be @<file>.txp (a patch)." : config_name_why(name));
        return 1;
    }
    char dir[300], path[330];
    if (!configs_dir(c, dir, sizeof(dir)) || !config_path(c, name, false, path, sizeof(path)) || !c->settings) {
        snprintf(msg, msglen, "This core has no folder of its own (it did not start from a .cor), so it has no configs.");
        return 1;
    }
    static ConfigList l;                             // T307 D5: static as mk/mv below, 2,184 bytes off the stack of the "Core ops" task (Executor::execute runs one operation at a time)
    configs_list(c, &l);
    cache_drop();
    int at = configlist_find(&l, name);
    if (at < 0 && (l.n >= CONFIGS_MAX || l.more)) {
        snprintf(msg, msglen, "A core has at most %d configs - delete one first.", CONFIGS_MAX);
        return 1;
    }
    static char mk[SLOTS_ALL][24], mv[SLOTS_ALL][Settings::MOUNT_VAL_LEN];
    const char *pk[SLOTS_ALL], *pv[SLOTS_ALL];
    int count = 0;
    for (int i = 0; i < mounts_slots(c) && i < SLOTS_ALL; i++) {
        const char *spec = mounts_slot_spec(c, i);
        if (spec) {
            key_of(c, i, mk[count], sizeof(mk[count]));
            snprintf(mv[count], sizeof(mv[count]), "%s", spec);
            pk[count] = mk[count];
            pv[count] = mv[count];
            count++;
        } else if (slot_mounted(c, i)) {
            snprintf(msg, msglen, "A medium in slot %d has a path too long for a config.", i);   // mounted, but nothing can be said about it in a file
            return 1;
        }
    }
    c->fs->mkdir(dir);
    int ns = 0;
    // The file is written whole beside the old one and then takes its place: a write that fails midway leaves the old config as it was (the swap is rename old -> .bak,
    // rename new -> name, delete .bak; FatFs cannot rename over an existing file). A leftover .tmp / .bak is no config (the list takes .cfg only); configs_list puts an interrupted swap right (X.bak without X.cfg comes back).
    char tmp[340], bak[340];
    snprintf(tmp, sizeof(tmp), "%s", path);
    snprintf(bak, sizeof(bak), "%s", path);
    memcpy(tmp + strlen(tmp) - 4, ".tmp", 5);                                       // path ends in ".cfg" (config_path)
    memcpy(bak + strlen(bak) - 4, ".bak", 5);
    const bool replace = at >= 0 && !l.legacy[at];
    bool restore_failed = false;
    bool ok = c->settings->export_config(tmp, pk, pv, count, &ns);
    if (ok && replace) {
        c->fs->remove(bak);                                                       // a stale .bak (power loss before the last remove): FatFs cannot rename over it
        ok = c->fs->rename(path, bak);
    }
    if (ok) {
        ok = c->fs->rename(tmp, path);
        if (!ok && replace) {
            restore_failed = !c->fs->rename(bak, path);                               // the old config goes back; if not, the list recovers X.bak
        }
    }
    if (!ok) {
        c->fs->remove(tmp);
        if (restore_failed) {
            snprintf(msg, msglen, "The config \"%s\" cannot be saved and the old one could not be put back (it is kept as %s.bak and returns with the next list).", name, name);
            return 1;
        }
        snprintf(msg, msglen, "The config \"%s\" cannot be saved to %s (medium read only, full or removed).", name, dir);
        return 1;
    }
    if (replace) {
        c->fs->remove(bak);
    }
    snprintf(msg, msglen, "Config \"%s\" saved: %d medi%s, %d settings", name, count, count == 1 ? "um" : "a", ns);
    return 0;
}

struct SetRead {
    CoreCtx *c;
    char (*val)[Settings::MOUNT_VAL_LEN];
    bool *has;
};

static void set_item(void *user, const char *, const char *key, const char *value)
{
    SetRead *r = (SetRead *)user;
    if (strncasecmp(key, "Mount ", 6)) {
        return;
    }
    for (int i = 0; i < mounts_slots(r->c); i++) {
        char k[24];
        key_of(r->c, i, k, sizeof(k));
        if (!strcasecmp(k, key) && strlen(value) < Settings::MOUNT_VAL_LEN) {
            snprintf(r->val[i], Settings::MOUNT_VAL_LEN, "%s", value);
            r->has[i] = value[0] != 0;
        }
    }
}

// The file of a config: configs/<name>.cfg; a media set of before T198 is copied there first (verified, the .mnt stays). path is the file to read and to keep writing to;
// false when the config is not there at all.
static bool config_resolve_file(CoreCtx *c, const char *name, char *path, int n)
{
    uint64_t size;
    bool dir;
    char legacy[330];
    if (!config_path(c, name, false, path, n)) {
        return false;
    }
    if (c->fs->stat(path, &size, &dir) && !dir) {
        return true;
    }
    if (!config_path(c, name, true, legacy, sizeof(legacy)) || !c->fs->stat(legacy, &size, &dir) || dir || size > 4096) {
        return false;
    }
    static char a[4096], b[4096];
    int got = c->fs->load(legacy, a, sizeof(a));
    char cd[300];
    if (got >= 0 && configs_dir(c, cd, sizeof(cd))) {
        c->fs->mkdir(cd);
        if (c->fs->save(path, a, (uint32_t)got) && c->fs->load(path, b, sizeof(b)) == got && !memcmp(a, b, (size_t)got)) {
            printf("[core] config %s: copied from the media set %s\n", name, legacy);
            cache_drop();
            return true;
        }
        c->fs->remove(path);
    }
    snprintf(path, (size_t)n, "%s", legacy);                 // cannot be copied (read only medium): the set is used where it lies
    return true;
}

// T312 S3a, D6: Load config as the menu's job. MenuCtl's JOB_CONFIG calls the operation config.load_job (CONFIG_JOB_OP, config_load_job) and nothing else steps a config:
// config.load (REST, a key, a library) loads in one call, whatever c->job_step says (review 2c), and op_load_job refuses a call that is not the menu's (second review 1).
// Between two calls of the job the load waits at the slot whose mount answered SLOT_MORE. From the first call to the last c->mounts_ready stays false (no slot is stored:
// the config's file is what it is, D12) and c->media_restoring true (a mount does not reset, the after-operation program_sync waits), as in one call; the slots, the notes
// and the count of what went in are kept here.
static char s_val[SLOTS_ALL][Settings::MOUNT_VAL_LEN];
static bool s_has[SLOTS_ALL];
static struct {
    bool on;                                  // a stepped load waits for its next call
    bool cancel;                              // <- was asked: every later call carries it to the mount (ctx.job_cancelled() clears the flag)
    bool stalled;                             // the cancel was the base's own: the mount made no progress (StepWatch)
    volatile bool abandon;                    // the job ended without its last call (config_load_abandon, the menu's task): config_drop_due drops the load; config_begin clears it
    char name[CONFIG_NAME_MAX + 1];
    char path[330];
    int i;                                    // the slot whose mount answered SLOT_MORE
    bool was_ready;
    int mounted;
    char notes[240];
    StepWatch watch;                          // SLOT_MORE answers without progress (review 13)
    uint32_t touched;                         // the engine slots (bit = slot of MountSlots) this load mounted or ejected: a cancel clears their marks only (config_cancel_store)
    char dropped[48];                         // why the waiting load was dropped by another door than its job's next call (config_drop_due): that call answers it; every call
                                              // that goes on (config_job_call: a next call whose load still waits, any first call) clears it
} s_cl;

// The engine slot of slot index i, -1 for a window or sector slot (or one past the 32 marks of CoreCtx::mounts_dirty)
static int eng_of(CoreCtx *c, int i)
{
    const int e = i - nwin(c) - nsec(c);
    return e >= 0 && e < 32 ? e : -1;
}

// This load changes slot i (a mount or an eject): its mark is this load's (config_cancel_store)
static void config_touch(CoreCtx *c, int i)
{
    const int e = eng_of(c, i);
    if (e >= 0) {
        s_cl.touched |= 1u << e;
    }
}

// The path in a spec ("ro /usb0/x.gba": "/usb0/x.gba"), for the menu's row until the library reports its own (ctx.job_progress)
static void job_path_of(CoreCtx *c, const char *spec)
{
    const char *p = strchr(spec, '/');
    snprintf(c->job_path, sizeof(c->job_path), "%s", p ? p : spec);
}

// The answer of slot i's mount: a medium that is not there leaves the slot empty with a note; 0, or the slot would not be let go (msg says why)
static int config_slot_done(CoreCtx *c, int i, int mr, char *m, int ml, char *msg, int msglen)
{
    if (!mr) {
        s_cl.mounted++;
        return 0;
    }
    char slot[16], why[200];
    mounts_slot_name(c, i, slot, sizeof(slot));
    snprintf(why, sizeof(why), "%s (%s)", s_val[i], m[0] ? m : "not mounted");
    add_note(s_cl.notes, sizeof(s_cl.notes), slot, why);
    if (slot_mounted(c, i) && eject_idx(c, i, m, ml)) {        // the config names a medium that is not there: the slot is empty, not what it held before
        snprintf(msg, msglen, "%s", m);
        return 1;
    }
    return 0;
}

// The settings and the reset, after the last slot (rc: a slot would not be let go)
static int config_finish(CoreCtx *c, int rc, char *msg, int msglen)
{
    const char *name = s_cl.name, *path = s_cl.path;
    s_cl.on = false;
    c->media_restoring = false;
    c->mounts_ready = s_cl.was_ready;
    program_sync_flag(c);                                       // T298: a hooks core's program is what its slot holds now; before any operation can see the change (the reset below releases)
    if (rc) {
        return 1;                                               // a medium that would not be let go: the machine is not reset
    }
    // D4, D5: from here the settings live in the config's file; the core's own .cfg stays as it was
    c->settings->rebind(path);
    snprintf(c->config, sizeof(c->config), "%s", name);
    snprintf(c->settings_path, sizeof(c->settings_path), "%s", path);
    cache_drop();
    boot_apply_settings(c, true);                               // every setting of the config goes in, the live ones too
    char rm[160];
    rm[0] = 0;
    bool waits = c->desc->needs_program && !c->program_loaded;   // a game cartridge is the program: a config that leaves the slot empty leaves nothing to reset into
    if (!waits && boot_cold_reset(c, rm, sizeof(rm))) {
        snprintf(msg, msglen, "Config \"%s\" is loaded, but the core did not reset: %s", name, rm);
        return 1;
    }
    const int mounted = s_cl.mounted;
    int w = snprintf(msg, msglen, "Config \"%s\" loaded: %d medi%s, %s", name, mounted, mounted == 1 ? "um" : "a", waits ? "no program: the core waits for one" : "core reset");
    if (s_cl.notes[0] && w < msglen) {
        snprintf(msg + w, msglen - w, ". Left empty - %s. The config is not changed: put the medium back and load it again", s_cl.notes);
    }
    return 0;
}

// T312 D7 (Alex, 2026-12-16, "Yes, unchanged"): what a cancelled config load stores - nothing. The file the run is bound to (its config's, or the core's own .cfg) stays as
// it was, with Persist medium mounts on or off: no store_all, no slot written. The marks a library set for the slots the load went through (ctx.mount_notify,
// CoreCtx::mounts_dirty) go too, or the next writeback.poll (mounts_pass) would store what the load left in them; a slot the load did not touch keeps its mark. The
// one place of this rule.
static void config_cancel_store(CoreCtx *c)
{
    for (int e = 0; e < 32; e++) {
        if (s_cl.touched & (1u << e)) {
            c->mounts_dirty[e] = 0;                             // only the slots this load mounted or ejected (self-review): a slot it did not touch keeps the mark of its own change
        }
    }
}

// T312 D4: the end of a load cancelled at slot i. The slot is empty (one the library finished anyway is ejected), the slots before it hold what the config gave them, the
// slots after it are not touched; the settings stay the run's (no rebind), c->config is unchanged, nothing is reset, and nothing is stored (D7: config_cancel_store).
// msg is the reason only, for the menu's one short line "Cancelled: Load config (<reason>)" (second review 6): "no progress" when the base cancelled (StepWatch), "" after
// <-; the details go to the console. An eject that fails (final review A6) leaves the medium in slot i: 1 and the eject's reason, as config_slot_done answers it.
static int config_cancelled(CoreCtx *c, int i, char *msg, int msglen)
{
    char slot[16], m[160];
    m[0] = 0;
    mounts_slot_name(c, i, slot, sizeof(slot));
    const bool kept = slot_mounted(c, i) && eject_idx(c, i, m, sizeof(m));   // the library finished anyway: the slot is empty all the same (D4), unless the eject fails
    s_cl.on = false;
    c->media_restoring = false;
    program_sync(c);                                            // T298: a hooks core whose program slot is now empty is held; one the load filled (a slot before i) and that
                                                                // never started is released here (final review A4), before mounts_ready is up again: its settings store nothing (D7)
    c->mounts_ready = s_cl.was_ready;                           // the run stores its mounts again as before the load (the marks of the load go below)
    config_cancel_store(c);
    printf("[core] config %s: not loaded%s: %s is %s, the slots before it keep what the config gave them, the settings are this run's, nothing is stored, "
           "the core was not reset\n", s_cl.name, s_cl.stalled ? " (the load made no progress)" : " (cancelled)", slot, kept ? "not emptied" : "empty");
    if (kept) {
        printf("[core] config %s: %s keeps the medium: %s\n", s_cl.name, slot, m);
        snprintf(msg, msglen, "%s", m[0] ? m : "the slot cannot be emptied");
        return 1;
    }
    snprintf(msg, msglen, "%s", s_cl.stalled ? "no progress" : "");
    return 0;
}

// The cancel of the waiting load from outside its job's next call: the slot's mount is called with the cancel until the library lets go of the partial load (it answers 0),
// at most STEP_STALL_MAX times (review 13), then config_cancelled. c->job_step and c->job_cancel are put back as they were (self-review): a cancel the menu's job asked
// for its own next call stays asked.
static int config_cancel_slot(CoreCtx *c, char *msg, int msglen)
{
    const int i = s_cl.i;
    const bool step_was = c->job_step, cancel_was = c->job_cancel;
    c->job_step = true;
    for (int n = 0; n < STEP_STALL_MAX; n++) {
        char m[160];
        m[0] = 0;
        c->job_cancel = true;
        if (mount_spec(c, i, s_val[i], 0, m, sizeof(m)) != SLOT_MORE) {
            break;
        }
    }
    c->job_cancel = cancel_was;
    c->job_step = step_was;
    return config_cancelled(c, i, msg, msglen);
}

// T312 (review 2): a load that waits and whose job will not call again goes through the cancel path here: the menu closed (the menu's job runs only while it is open,
// MenuCtl::pump: c->menu_open is down) or the job ended without its last call (config_load_abandon). mounts_pass (writeback.poll, every WB_POLL_MS while the machine runs:
// a poll that is not when_frozen waits while the menu has the machine frozen) and every config call (config_save, config_load, config_load_job) ask it first. Only under
// the core lock (self-review): the library's slot_mount is "Task: lock" (core_hooks.h), and config.load can run on the menu's task without the lock (a key row with
// `direct`, menuctl.cc m_call_direct), which leaves the drop to the next caller that holds it. The job's next call (the menu opened again) answers "cancelled" with the
// reason kept in s_cl.dropped.
static void config_drop_due(CoreCtx *c)
{
    if (!s_cl.on || (c->menu_open && !s_cl.abandon) || (c->lock && !c->lock->mine())) {
        return;
    }
    const char *why = !c->menu_open ? "the menu closed" : "the job ended";
    printf("[core] config %s: the load that waited is dropped (%s)\n", s_cl.name, why);
    char m[OP_MSG_MAX];
    config_cancel_slot(c, m, sizeof(m));
    snprintf(s_cl.dropped, sizeof(s_cl.dropped), "%s", why);
    s_cl.abandon = false;
}

void config_load_abandon(CoreCtx *)
{
    if (s_cl.on) {
        s_cl.abandon = true;
    }
}

// T312 (self-review S4): the menu's job of a file action with `job` (MenuCtl JOB_ACTION) is called only while the menu is open (MenuCtl::tick, pump). From the job's start
// (MenuCtl::start_load, before its first call; final review A3) to its end the menu notes it here (action_job_begin, action_job_end): what its tick binds (ops_glue.cc
// ops_run_bound: the file and the asked value); action_job_loading once the first call answered `more`. While it is noted, config_save and config_load are refused and the
// store_all of "Persist medium mounts" waits (load_under_way): the slot is half in, or will be. A menu that closes while the job is noted (a library's exit_to_machine; keys
// do not close a busy menu) would leave a load half in to the library until the menu opens again. So the next caller under the core lock while the menu is closed
// (mounts_pass at writeback.poll, config_save, config_load) ends the job: a load half in first gets the operation called with c->job_step and c->job_cancel until it
// answers done or fails, at most STEP_STALL_MAX times (review 13), and the library lets go of it; a job whose first call has not run is not called (nothing is loaded).
// The base does not know the action's slot and ejects nothing (an operation that ignores the cancel and finishes keeps the medium, as on <-). The menu's next tick ends
// the job without a call: "Cancelled: <label> (the menu closed)". Written by the menu's task while the menu is open and read here only while it is closed: run.cc
// open_menu raises `frozen` and passes the core lock before the menu's first tick, so the two never overlap on a core that runs (a core that has not started runs no
// writeback.poll).
static struct {
    volatile bool on;                         // a job is noted: from its start to its end
    volatile bool half;                       // its first call answered `more`: the load is half in
    volatile bool dropped;                    // the drop ran: the job's next tick ends it
    const char *op;                           // the action's operation and bindings (the descriptor's: they live as long as the run)
    const OpBind *bind;
    int nbind;
    char file[FS_PATH_MAX];
    int32_t ask;
} s_aj;

void action_job_begin(const char *op, const OpBind *bind, int nbind, const char *file, int32_t ask)
{
    s_aj.on = false;
    s_aj.op = op;
    s_aj.bind = bind;
    s_aj.nbind = nbind < OP_ARGS_MAX ? nbind : OP_ARGS_MAX;
    snprintf(s_aj.file, sizeof(s_aj.file), "%s", file ? file : "");
    s_aj.ask = ask;
    s_aj.dropped = false;
    s_aj.half = false;
    s_aj.on = true;
}

void action_job_loading(void) { s_aj.half = s_aj.on; }

bool action_job_dropped(void) { return s_aj.on && s_aj.dropped; }

void action_job_end(void)
{
    s_aj.on = false;
    s_aj.half = false;
    s_aj.dropped = false;
}

static void action_drop_due(CoreCtx *c)
{
    if (!s_aj.on || s_aj.dropped || c->menu_open || !s_aj.op || (c->lock && !c->lock->mine())) {
        return;
    }
    if (!s_aj.half) {                         // its first call has not run: nothing is loaded, nothing is called; the job ends all the same
        printf("[core] the menu closed before its job loaded %s: the job ends\n", s_aj.file);
        s_aj.dropped = true;
        return;
    }
    printf("[core] the menu closed while its job loaded %s: the load is cancelled\n", s_aj.file);
    static OpIn in[OP_ARGS_MAX];              // static: one drop at a time under the core lock, off the stack of the task that runs it
    static OpResult r;
    for (int i = 0; i < s_aj.nbind; i++) {    // as ops_run_bound binds the action's call; here on this task (ops_call_direct): the caller holds the core lock
        const OpBind &b = s_aj.bind[i];
        switch (b.kind) {
        case BIND_FILE: in[i] = in_str(b.arg, s_aj.file); break;
        case BIND_INT: in[i] = in_int(b.arg, b.i); break;
        case BIND_ASK: in[i] = in_int(b.arg, s_aj.ask); break;
        case BIND_TEXT: in[i] = in_str(b.arg, ""); break;
        default: in[i] = in_str(b.arg, b.s); break;
        }
    }
    const bool step_was = c->job_step, cancel_was = c->job_cancel;
    for (int n = 0; n < STEP_STALL_MAX; n++) {
        c->job_step = true;
        c->job_cancel = true;                 // ctx.job_cancelled() reads and clears it: every call carries it again
        if (ops_call_direct(c, s_aj.op, in, s_aj.nbind, &r) || !r.more) {
            break;
        }
    }
    c->job_step = step_was;
    c->job_cancel = cancel_was;
    s_aj.dropped = true;
}

// T312 (final review A3, A5; coordinator 2026-12-16: a write that would store a half-loaded slot is refused): what the menu's job is loading, null when nothing: the config
// whose load waits for the job's next call (*config true) or the file of a file action's job, noted from its start to its end and not yet dropped (*config false).
static const char *load_under_way(bool *config)
{
    *config = s_cl.on;
    if (s_cl.on) {
        return s_cl.name;
    }
    return s_aj.on && !s_aj.dropped ? s_aj.file : 0;
}

// The refusal of config_save and config_load while the menu's job loads: "The config "<name>" is being loaded. <then>", or "<file> is being loaded. <then>"
static bool load_refused(char *msg, int msglen, const char *then)
{
    bool cfg;
    const char *what = load_under_way(&cfg);
    if (!what) {
        return false;
    }
    const char *base = strrchr(what, '/');
    if (cfg) {
        snprintf(msg, msglen, "The config \"%s\" is being loaded. %s", what, then);
    } else {
        snprintf(msg, msglen, "%s is being loaded. %s", base ? base + 1 : what, then);
    }
    return true;
}

// An operation the descriptor changes a slot with: the window and sector operations of the base, every file action (a library's declared ones are merged into the file
// types, contrib.cc), every media slot's eject
static bool slot_op(const CoreDesc *d, const char *op)
{
    static const char *const base_ops[] = { "window.mount", "window.eject", "sectors.mount", "sectors.eject", "sectors.mount_folder" };
    for (unsigned k = 0; k < sizeof(base_ops) / sizeof(base_ops[0]); k++) {
        if (!strcmp(op, base_ops[k])) {
            return true;
        }
    }
    for (int t = 0; d && t < d->nfiletypes; t++) {
        const FileType &f = d->filetypes[t];
        for (int k = 0; k < f.nactions; k++) {
            if (f.actions[k].op && !strcmp(op, f.actions[k].op)) {
                return true;
            }
        }
        for (int k = 0; k < f.ninner; k++) {
            if (f.inner[k].op && !strcmp(op, f.inner[k].op)) {
                return true;
            }
        }
    }
    for (int m = 0; d && m < d->nmedia; m++) {
        if (d->media[m].eject_op && !strcmp(op, d->media[m].eject_op)) {
            return true;
        }
    }
    return false;
}

// CoreCtx::op_gate (final review A5): while a config load waits, a slot it has not reached or the one it loads would change under it: after a cancel the slot would hold
// the other door's medium while the file keeps the old key (a window or sector change carries no mark the cancel could drop). The file action's own job is not refused
// here: its operation is the one the menu calls; config_save, config_load and the Persist apply wait for it (load_under_way).
int mounts_op_gate(CoreCtx *c, const char *op, char *msg, int msglen)
{
    if (!s_cl.on || !op || !c || !slot_op(c->desc, op)) {
        return OPE_OK;
    }
    snprintf(msg, msglen, "The config \"%s\" is being loaded. Wait until it is in, or cancel it.", s_cl.name);
    return OPE_FAILED;
}

// T312 (fourth review 2): slot i's mount, the one call of a config job that runs with c->job_step up (step: the job; config.load passes false). The write-back before the
// slots, an eject, and the reset after the last slot (config_finish: boot_cold_reset writes back what is pending, then holds and releases the core) run with it down, so
// a hooks library that writes in chunks while job_step() is true does its whole write there in one call. Only an engine slot that steps (MountSlots::steps) gets it, as
// in mount_restore (self-review): a window or sector slot, or an engine that does not step, loads in one call with the flag down.
static int config_mount(CoreCtx *c, int i, bool step, char *m, int ml)
{
    const bool step_was = c->job_step;
    config_touch(c, i);
    c->job_step = step && eng_of(c, i) >= 0 && c->desc->mount_slots->steps;
    const int mr = mount_spec(c, i, s_val[i], 0, m, ml);
    c->job_step = step_was;
    return mr;
}

// The slots from `from` on. Stepped (`more`: config_mount raises c->job_step around each mount): a SLOT_MORE answer leaves the load waiting at that slot and answers
// *more; else one call loads each slot to its end (with c->job_step clear no slot answers SLOT_MORE: a hooks slot takes it for a failure, hookhost.cc s_mount).
static int config_slots(CoreCtx *c, int from, char *msg, int msglen, bool *more)
{
    int rc = 0;
    for (int i = from; i < mounts_slots(c) && i < SLOTS_ALL && !rc; i++) {
        char m[160];
        m[0] = 0;
        if (!s_has[i]) {
            if (slot_mounted(c, i)) {
                config_touch(c, i);
                rc = eject_idx(c, i, m, sizeof(m));
                if (rc) {
                    snprintf(msg, msglen, "%s", m);
                }
            }
            continue;
        }
        if (more && i >= nwin(c) + nsec(c)) {
            c->job_pct = 0;
            job_path_of(c, s_val[i]);
        }
        StepWatch watch;
        watch.begin(c);                                         // the progress before the first call: 0 and the spec's path
        int mr = config_mount(c, i, more != 0, m, sizeof(m));
        if (mr == SLOT_MORE && more) {
            s_cl.on = true;
            s_cl.cancel = s_cl.stalled = false;
            s_cl.i = i;
            s_cl.watch = watch;
            s_cl.watch.stalled(c, false);                       // this answer is the first of the run and counts as the restore's first does (STEP_STALL_MAX > 1: not the last)
            *more = true;
            return 0;
        }
        rc = config_slot_done(c, i, mr, m, sizeof(m), msg, msglen);
    }
    return config_finish(c, rc, msg, msglen);
}

// The next call of the load that waits: the same slot again (with c->job_cancel once <- was asked), then the slots after it. *cancelled: the load ended by its cancel.
static int config_resume(CoreCtx *c, char *msg, int msglen, bool *more, bool *cancelled)
{
    const int i = s_cl.i;
    s_cl.cancel = s_cl.cancel || c->job_cancel;               // read before the call: the library's ctx.job_cancelled() clears it
    c->job_cancel = s_cl.cancel;
    char m[160];
    m[0] = 0;
    int mr = config_mount(c, i, true, m, sizeof(m));
    if (mr == SLOT_MORE) {
        if (s_cl.watch.stalled(c, s_cl.cancel)) {             // s_cl.cancel: this call carried the cancel (final review A9: from then on every answer counts)
            if (s_cl.cancel) {                                 // the cancel was not taken either: the base calls no more, the slot is ejected
                c->job_cancel = false;
                *cancelled = true;
                return config_cancelled(c, i, msg, msglen);
            }
            s_cl.cancel = s_cl.stalled = true;                 // no progress: cancelled as by <-
        }
        *more = true;
        return 0;
    }
    if (s_cl.cancel) {
        c->job_cancel = false;
        *cancelled = true;
        return config_cancelled(c, i, msg, msglen);
    }
    int rc = config_slot_done(c, i, mr, m, sizeof(m), msg, msglen);
    return rc ? config_finish(c, rc, msg, msglen) : config_slots(c, i + 1, msg, msglen, more);
}

// The first call: the config is read, what is pending is written back, then its slots (stepped with `more`)
static int config_begin(CoreCtx *c, const char *name, char *msg, int msglen, bool *more)
{
    char path[330];
    if (!config_name_ok(name) || !c->settings || !config_resolve_file(c, name, path, sizeof(path))) {
        snprintf(msg, msglen, name && name[0] ? "There is no config \"%s\"." : "Give the name of a config.", name ? name : "");
        return 1;
    }
    static char buf[16384];
    int got = c->fs->load(path, buf, sizeof(buf));
    if (got < 0) {
        snprintf(msg, msglen, "There is no config \"%s\".", name);
        return 1;
    }
    memset(s_val, 0, sizeof(s_val));
    memset(s_has, 0, sizeof(s_has));
    SetRead r = { c, s_val, s_has };
    cfgfile_parse(buf, got, set_item, &r);
    // D4 of T180: what the machine has pending goes to its media before any of them is let go; one that cannot be written keeps everything as it is, and no reset follows
    if (media_writeback(c, WB_WHY_RESET, msg, msglen)) {
        return 1;
    }
    snprintf(s_cl.name, sizeof(s_cl.name), "%s", name);
    snprintf(s_cl.path, sizeof(s_cl.path), "%s", path);
    s_cl.abandon = false;                                     // second review 7: a flag config_load_abandon left for an earlier load (set without the lock, after that load ended) would drop this one
    s_cl.was_ready = c->mounts_ready;
    s_cl.mounted = 0;
    s_cl.notes[0] = 0;
    s_cl.touched = 0;
    c->mounts_ready = false;                                  // nothing is stored while the slots change: the config's file is what it is (D12)
    c->media_restoring = true;                                // the machine is reset once, at the end: a mount does not reset it
    return config_slots(c, 0, msg, msglen, more);             // config.load: one call (more is null); config.load_job: each slot's mount steps (config_mount)
}

int config_load(CoreCtx *c, const char *name, char *msg, int msglen)
{
    config_drop_due(c);
    action_drop_due(c);                                             // T312 (self-review S4): a file action's job that the closed menu left goes first
    if (load_refused(msg, msglen, "Wait until it is in, or cancel it.")) {     // the menu's job loads (a config, final review A3: a file action's): nothing else loads in between
        return 1;
    }
    const bool step_was = c->job_step;
    c->job_step = false;                                      // one call: no slot steps here, even while the menu steps a job of its own (MenuCtl::tick sets c->job_step around the call of a file action's or a task's job)
    const int rc = config_begin(c, name, msg, msglen, 0);
    c->job_step = step_was;
    return rc;
}

// The call of config_load_job with c->job_step down
static int config_job_call(CoreCtx *c, const char *name, bool next, char *msg, int msglen, bool *more, bool *cancelled)
{
    config_drop_due(c);
    if (next && !(s_cl.on && name && !strcmp(name, s_cl.name))) {          // its load does not wait any more (config_drop_due, a new job): the job ends as cancelled
        snprintf(msg, msglen, "%s", s_cl.dropped[0] ? s_cl.dropped : "stopped");
        s_cl.dropped[0] = 0;
        *cancelled = true;
        return 0;
    }
    if (!next && s_cl.on) {                                   // a new job while the load of an old one waits (its job never called again): that load is cancelled first
        char m[OP_MSG_MAX];
        config_cancel_slot(c, m, sizeof(m));
    }
    s_cl.dropped[0] = 0;
    return next ? config_resume(c, msg, msglen, more, cancelled) : config_begin(c, name, msg, msglen, more);
}

int config_load_job(CoreCtx *c, const char *name, bool next, char *msg, int msglen, bool *more, bool *cancelled)
{
    *more = *cancelled = false;
    const bool step_was = c->job_step;
    c->job_step = false;                                      // whoever calls, only a slot's mount steps (config_mount, config_cancel_slot): not the write-back before the
                                                              // slots (third review 5), an eject, nor the reset after the last one (config_finish, fourth review 2)
    const int rc = config_job_call(c, name, next, msg, msglen, more, cancelled);
    c->job_step = step_was;
    return rc;
}

// T312 (third review 3): the token of the menu's config job. A counter mixed with the clock, so a caller that is not the menu does not hit it by chance; never 0.
static volatile int32_t s_job_token;
int32_t config_job_token(CoreCtx *c)
{
    static uint32_t n;
    uint32_t t = (++n * 0x9E3779B1u) ^ ((c && c->io ? c->io->now_ms() : 0) * 0x85EBCA6Bu);
    t &= 0x7FFFFFFFu;
    s_job_token = (int32_t)(t ? t : 1);
    return s_job_token;
}

// The start (T198 D7, P4): the host named a config in the hand-over page. The settings are read from its file instead of the .cfg, so the first frame already runs with its settings
// and mounts (mounts_restore, boot_start). A config that is not there, or a core with no folder, starts plain with a line on the screen.
void config_start(CoreCtx *c, const char *name)
{
    cache_drop();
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

static int op_save(CoreCtx *c, const OpArgs &a, OpOut &o) { return config_save(c, a.s(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }
static int op_load(CoreCtx *c, const OpArgs &a, OpOut &o) { return config_load(c, a.s(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK; }
// T312 S3a: the menu's job (CONFIG_JOB_OP): `more` until the last chunk of a slot's mount is in; done, it says how it ended in one byte (review 5: the menu reads the cancel
// here, not from CoreCtx::job_cancel). Second review 1: the operation is registered as any other (GET /v1/ops lists it), so it refuses every call that is not the menu's:
// the menu must be on the screen (CoreCtx::menu_open, the run loop's: MenuCtl::tick runs only then) and a call the menu made must be under way (CoreCtx::menu_op, raised by
// MenuOpScope on the menu's task around its call). POST /v1/ops (the REST task), the remote UI's op intent (rest_op_exec on the UI task, outside MenuOpScope) and a
// library outside an operation the menu called find one of them down. menu_op does not tell the menu's own call: a call queued on the executor just ahead of it or just
// behind it (the executor runs at the UI's priority and takes the next request before ~MenuOpScope) runs with it up, and so does a library's operation the menu called.
// So the call must also carry the token config_job_token gave the menu's job (third review 3); a caller without the argument is refused by the registry (OPE_ARG).
static int op_load_job(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (!c->menu_open || !c->menu_op || !s_job_token || a.i(2) != s_job_token) {
        snprintf(o.msg, o.msglen, "%s is the menu's job; use config.load", CONFIG_JOB_OP);
        return OPE_FAILED;
    }
    bool cancelled = false;
    if (config_load_job(c, a.s(0), a.i(1) != 0, o.msg, o.msglen, &o.more, &cancelled)) {
        return OPE_FAILED;
    }
    if (!o.more && o.datacap > 0) {
        o.data[0] = cancelled ? CONFIG_JOB_CANCELLED : CONFIG_JOB_LOADED;
        o.ndata = 1;
    }
    return OPE_OK;
}

static const char *state_count(CoreCtx *c)
{
    static char text[8];
    const ConfigList *l;
    int n = configs_cached(c, &l);
    if (n <= 0) {
        return 0;
    }
    snprintf(text, sizeof(text), "%d", n);
    return text;
}

static const char *state_active(CoreCtx *c) { return c->config[0] ? c->config : 0; }

static const ArgSpec apply_args[] = { ARG_INT("value", 0, 1) };
static const ArgSpec name_args[] = { ARG_STRING("name", CONFIG_NAME_MAX) };
static const ArgSpec job_args[] = { ARG_STRING("name", CONFIG_NAME_MAX), ARG_BOOL("next"), ARG_INT("token", 0, 0x7FFFFFFF) };

void mounts_register(OpRegistry &r)
{
    r.add_op(PERSIST_OP, apply_args, 1, op_persist_apply);
    r.add_op("config.save", name_args, 1, op_save);
    r.add_op("config.load", name_args, 1, op_load);
    r.add_op(CONFIG_JOB_OP, job_args, 3, op_load_job);
    r.add_state("config.count", state_count);
    r.add_state("config.active", state_active);
}
