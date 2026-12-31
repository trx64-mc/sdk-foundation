#include "settings.h"
#include "ctx.h"
#include "cfgfile.h"
#include "picture.h"
#include "hostshare.h"
#include "ledshare.h"
#include "setloc_corefs.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static uint32_t s_generation;
static uint32_t s_find_calls, s_find_compares, s_find_linear;   // find_stats: plain counters, a lookup from another task may miss an increment

static uint32_t key_hash(const char *k)
{
    uint32_t h = 2166136261u;                                    // FNV-1a over the case-folded characters
    for (; *k; k++) {
        char c = *k;
        h = (h ^ (uint8_t)(c >= 'A' && c <= 'Z' ? c + 32 : c)) * 16777619u;
    }
    return h;
}

Settings::Settings(const Setting *items, int n, const char *store, CoreFs *fs, const char *cfg_path, FlashLayer *flash)
    : items_(items), gen_(++s_generation), n_(n > SETTINGS_MAX ? SETTINGS_MAX : n), store_(store), fs_(fs), flash_(flash),
      save_failed_(false), notice_pending_(false)
{
    strncpy(cfg_path_, cfg_path ? cfg_path : "", sizeof(cfg_path_) - 1);
    cfg_path_[sizeof(cfg_path_) - 1] = 0;
    notice_[0] = 0;
    ntext_ = 0;
    autosave_ = 2;
    dirty_ = false;
    memset(held_, 0, sizeof(held_));
    memset(extra_, 0, sizeof(extra_));
    memset(mnt_, 0, sizeof(mnt_));
    for (int i = 0; i < SETTINGS_MAX; i++) {
        host_[i] = core_[i] = ovr_[i] = -1;
        tix_[i] = hix_[i] = -1;
    }
    index_build();
}

Settings::~Settings()
{
    shadow_drop();
}

void Settings::shadow_drop()
{
    free(shadow_);
    shadow_ = 0;
    shadow_len_ = 0;
    keep_ = false;
    drop_mounts_ = false;
}

void Settings::index_build()
{
    for (int h = 0; h < SETTINGS_HASH; h++) {
        hidx_[h] = -1;
    }
    for (int i = 0; i < n_; i++) {
        if (!items_[i].key) {
            continue;
        }
        uint32_t h = key_hash(items_[i].key) & (SETTINGS_HASH - 1);
        bool dup = false;
        while (hidx_[h] >= 0) {
            if (!strcasecmp(items_[hidx_[h]].key, items_[i].key)) {
                dup = true;                                      // the first of two equal keys is the one find answers
                break;
            }
            h = (h + 1) & (SETTINGS_HASH - 1);
        }
        if (!dup) {
            hidx_[h] = (int16_t)i;
        }
    }
}

int Settings::label_index(int i, const char *label) const
{
    for (int v = 0; v < items_[i].nvalues; v++) {
        if (cfgfile_label_equal(items_[i].values[v], label)) {
            return v;
        }
    }
    for (int v = 0; v < items_[i].nvalues; v++) {
        if (cfgfile_label_head_equal(items_[i].values[v], label)) {
            return v;
        }
    }
    return -1;
}

void Settings::remap(int i, const char *const *old_values, int old_n)
{
    int16_t *layer[2] = { &host_[i], &core_[i] };
    for (int k = 0; k < 2; k++) {
        int x = *layer[k];
        if (x < 0) {
            continue;
        }
        *layer[k] = (x < old_n && old_values[x]) ? (int16_t)label_index(i, old_values[x]) : (int16_t)-1;
    }
}

int Settings::find(const char *key) const
{
    s_find_calls++;
    if (key) {
        for (uint32_t h = key_hash(key) & (SETTINGS_HASH - 1); hidx_[h] >= 0; h = (h + 1) & (SETTINGS_HASH - 1)) {
            s_find_compares++;
            if (!strcasecmp(items_[hidx_[h]].key, key)) {
                s_find_linear += (uint32_t)hidx_[h] + 1;
                return hidx_[h];
            }
        }
    }
    s_find_linear += (uint32_t)n_;
    return -1;
}

Settings::FindStats Settings::find_stats()
{
    FindStats s = { s_find_calls, s_find_compares, s_find_linear };
    return s;
}

void Settings::find_stats_reset()
{
    s_find_calls = s_find_compares = s_find_linear = 0;
}

// The keys of the core's own that are not choices: the pad maps ("Pad ...") and, T288 D5, the screens that kept a picture rate ("Seen EDID").
bool Settings::extra_key(const char *key)
{
    return !strncasecmp(key, "Pad ", 4) || !strcasecmp(key, "Seen EDID");
}

void Settings::on_item(void *user, const char *store, const char *key, const char *value)
{
    Settings *s = (Settings *)user;
    if (strcasecmp(store, s->store_) != 0) {
        return;                                      // a section of another machine: ignored, as Gideon's reader does
    }
    int i = s->find(key);
    if (i < 0) {
        if (extra_key(key)) {
            s->extra_set_mem(key, value);
        } else if (!strncasecmp(key, "Mount ", 6)) {
            s->mount_set_mem(key, value);
        }
        return;
    }
    if (s->items_[i].kind) {                          // a text: the line's text as it stands
        if (s->tix_[i] < 0 && s->ntext_ < TEXT_N) {
            s->tix_[i] = (int8_t)s->ntext_++;
        }
        if (s->tix_[i] >= 0) {
            snprintf(s->tpool_[s->tix_[i]], TEXT_LEN, "%s", value);
            s->core_[i] = 0;
        }
        return;
    }
    int v = s->label_index(i, value);
    if (v >= 0) {
        s->core_[i] = (int16_t)v;
    }
}

// T294 D19: the fallback start reads only the screens that kept a picture rate from the .cfg (state, not a setting): a picture question answered in that run
// then adds this screen to them, and a write keeps the others
void Settings::on_seen(void *user, const char *store, const char *key, const char *value)
{
    Settings *s = (Settings *)user;
    if (!strcasecmp(store, s->store_) && !strcasecmp(key, "Seen EDID")) {
        s->extra_set_mem(key, value);
    }
}

void Settings::load(bool core_layer)
{
    dirty_ = false;
    memset(held_, 0, sizeof(held_));                                  // every core value is dropped below and read again: nothing is held back any more
    ntext_ = 0;
    memset(extra_, 0, sizeof(extra_));
    memset(mnt_, 0, sizeof(mnt_));
    shadow_drop();
    fallback_ = !core_layer;
    prior_i_ = -1;                                                    // T294 review SF1: what a set() before replaced is no longer what the item holds
    int nh = 0;
    for (int i = 0; i < n_; i++) {
        host_[i] = core_[i] = ovr_[i] = -1;
        tix_[i] = hix_[i] = -1;
        char val[96];
        if (flash_ && flash_->get(store_, items_[i].key, val, sizeof(val))) {
            if (!items_[i].kind) {
                int hv = label_index(i, val);
                if (hv < 0 && !strcasecmp(val, "Disabled")) {                // T212 D14: the host says Disabled/Enabled where the core shows No/Yes
                    hv = label_index(i, "No");
                } else if (hv < 0 && !strcasecmp(val, "Enabled")) {
                    hv = label_index(i, "Yes");
                }
                host_[i] = (int16_t)hv;
            } else if (val[0] && nh < HTEXT_N) {                           // T212 S9: a text host.cfg has in this store's own section (Home Directory) is this core's default; no other section's (T403: [File Browser] is the host's alone)
                snprintf(hpool_[nh], TEXT_LEN, "%s", val);
                hix_[i] = (int8_t)nh++;
                host_[i] = 0;
            }
        }
    }
    if (!cfg_path_[0]) {
        return;
    }
    uint64_t size = 0;
    bool dir = false;
    if (!fs_->stat(cfg_path_, &size, &dir) || dir) {
        return;                                      // no .cfg: every value is the host's or the default
    }
    keep_ = !core_layer;                             // T294 B1: the fallback start keeps the file's text aside; a write merges into it (build)
    static char buf[16384];
    int got = size <= sizeof(buf) ? fs_->load(cfg_path_, buf, sizeof(buf)) : -1;
    if (got < 0) {
        fail("The settings file cannot be read");
        return;                                      // in the fallback start keep_ stays without a shadow: write_cfg refuses
    }
    if (!core_layer) {
        shadow_ = (char *)malloc((size_t)got + 1);   // the file's size, only for this run; value() never reads it
        if (shadow_) {
            memcpy(shadow_, buf, (size_t)got);
            shadow_[got] = 0;
            shadow_len_ = got;
        }
        cfgfile_parse(buf, got, on_seen, this);
        return;
    }
    cfgfile_parse(buf, got, on_item, this);
}

int Settings::value(int i) const
{
    if (ovr_[i] >= 0) {
        return ovr_[i];
    }
    return stored_value(i);
}

void Settings::override_value(int i, int v)
{
    if (i >= 0 && i < n_ && v >= 0 && v < items_[i].nvalues && !items_[i].kind) {
        ovr_[i] = (int16_t)v;
    }
}

int Settings::stored_value(int i) const
{
    if (core_[i] >= 0) {
        return core_[i];
    }
    if (host_[i] >= 0) {
        return host_[i];
    }
    return items_[i].def;
}

Settings::Layer Settings::layer(int i) const
{
    return core_[i] >= 0 ? L_CORE : (host_[i] >= 0 ? L_HOST : L_DEFAULT);
}

void Settings::fail(const char *what)
{
    if (!save_failed_) {
        snprintf(notice_, sizeof(notice_), "%s. The settings hold until the next start.", what);
        notice_pending_ = true;
    }
    save_failed_ = true;
}

// T294 B1: a mount key this run set or removed (the fallback start writes its own value for it, never the shadow's)
bool Settings::mount_touched(const char *key) const
{
    for (int i = 0; i < MOUNT_MAX; i++) {
        if ((mnt_[i].used || mnt_[i].gone) && !strcasecmp(mnt_[i].key, key)) {
            return true;
        }
    }
    return false;
}

// T294 B1: one line of the fallback start's shadow, written again when this run did not change its key - an item without a core value of this run (whatever
// its label: review SF2, a Picture row the screen of this start does not offer is the saved row of another screen, and the next normal load ignores a label
// its item lacks anyway), a pad map this run did not set, a mount this run did not set or remove (none after the person's Persist Off: review nit 6). Another
// section, an unknown key and a pad map or mount longer than its slot are dropped, as a normal load drops them.
struct ShadowOut { char *buf; int max; int *pos; bool ok; const Settings *s; };

void Settings::on_shadow(void *user, const char *store, const char *key, const char *value)
{
    ShadowOut *o = (ShadowOut *)user;
    const Settings *s = o->s;
    if (!o->ok || strcasecmp(store, s->store_) != 0) {
        return;
    }
    int i = s->find(key);
    bool keep;
    if (i >= 0) {
        keep = s->core_[i] < 0;
    } else if (extra_key(key)) {
        char v[sizeof(s->extra_[0].val)];
        keep = strlen(key) < sizeof(s->extra_[0].key) && strlen(value) < sizeof(s->extra_[0].val) && !s->extra_get(key, v, sizeof(v));
    } else if (!strncasecmp(key, "Mount ", 6)) {
        keep = !s->drop_mounts_ && strlen(key) < sizeof(s->mnt_[0].key) && strlen(value) < sizeof(s->mnt_[0].val) && !s->mount_touched(key);
    } else {
        keep = false;
    }
    if (keep) {
        o->ok = cfgfile_item(o->buf, o->max, o->pos, key, value);
    }
}

// The text of the file: the items the core layer holds (all = every item, at the value in force: a config is a full copy, T198 D6), the extras, and the
// mounts (those the settings keep, or `mk`/`mv` when a caller brings the live ones). In the fallback start (keep_) the shadow's lines this run did not change follow.
bool Settings::build(char *buf, int max, int *pos, bool all, const char *const *mk, const char *const *mv, int nm) const
{
    bool ok = cfgfile_begin(buf, max, pos, store_);
    for (int i = 0; i < n_ && ok; i++) {
        if (core_[i] >= 0 || all) {
            const char *val = items_[i].kind ? (core_[i] >= 0 && tix_[i] >= 0 ? tpool_[tix_[i]] : text(i)) : items_[i].values[stored_value(i)];   // never the override (T224 D2)
            ok = cfgfile_item(buf, max, pos, items_[i].key, val);
        }
    }
    for (int i = 0; i < EXTRA_MAX && ok; i++) {
        if (extra_[i].used) {
            ok = cfgfile_item(buf, max, pos, extra_[i].key, extra_[i].val);
        }
    }
    if (mk) {
        for (int i = 0; i < nm && ok; i++) {
            ok = cfgfile_item(buf, max, pos, mk[i], mv[i]);
        }
    } else {
        for (int i = 0; i < MOUNT_MAX && ok; i++) {
            if (mnt_[i].used) {
                ok = cfgfile_item(buf, max, pos, mnt_[i].key, mnt_[i].val);
            }
        }
    }
    if (ok && keep_ && shadow_ && !all) {
        ShadowOut o = { buf, max, pos, true, this };
        cfgfile_parse(shadow_, shadow_len_, on_shadow, &o);
        ok = o.ok;
    }
    return ok && cfgfile_end(buf, max, pos);
}

bool Settings::write_cfg()
{
    if (!cfg_path_[0]) {
        return false;
    }
    if (safe_) {                                       // safe mode: the change runs, the stored file keeps what it had (set_safe)
        dirty_ = true;
        return true;
    }
    if (keep_ && !shadow_) {                           // T294 B1: the fallback start could not keep the file's text: a write would lose what this run never saw
        fail("The settings file could not be read at this start, so it is not written");
        return false;
    }
    static char buf[16384];
    int pos = 0;
    if (!build(buf, sizeof(buf), &pos, false, 0, 0, 0)) {
        fail("The settings would be longer than the 16 KB of a settings file, so it is not written");   // review nit 5: the text does not fit, the medium is not the cause
        return false;
    }
    if (!fs_->save(cfg_path_, buf, pos)) {
        fail("The settings cannot be saved (medium read only, full or removed)");
        return false;
    }
    save_failed_ = false;
    dirty_ = false;
    memset(held_, 0, sizeof(held_));
    return true;
}

bool Settings::export_config(const char *path, const char *const *mk, const char *const *mv, int nm, int *nsettings) const
{
    static char buf[16384];
    int pos = 0;
    if (!build(buf, sizeof(buf), &pos, true, mk, mv, nm) || !fs_->save(path, buf, (uint32_t)pos)) {
        return false;
    }
    if (nsettings) {
        *nsettings = n_;
    }
    return true;
}

void Settings::rebind(const char *path)
{
    gen_ = ++s_generation;                             // the items and their keys are the same, so the name index stays as it is: a lookup on another task never meets it cleared
    snprintf(cfg_path_, sizeof(cfg_path_), "%s", path ? path : "");
    safe_ = false;                                     // a config loaded on purpose: its changes are written as always
    save_failed_ = false;
    notice_pending_ = false;
    dirty_ = false;
    memset(held_, 0, sizeof(held_));
    load();
}

bool Settings::save()
{
    safe_ = false;                                     // a save on purpose: from now on the file is written as it always is
    return write_cfg();
}

bool Settings::set(int i, int v)
{
    if (i < 0 || i >= n_ || v < 0 || v >= items_[i].nvalues) {
        return false;
    }
    prior_i_ = (int16_t)i;                             // T294 review SF1: what it held, for a change that is taken back (restore)
    prior_.core = core_[i];
    prior_.ovr = ovr_[i];
    prior_.held = held_[i];
    core_[i] = (int16_t)v;
    ovr_[i] = -1;                                      // T224 D2: the person chose a value here: it is stored like any other
    if (!cfg_path_[0]) {
        fail("There is no bundle path, so there is no settings file");
        return false;
    }
    if (autosave_ != 2) {
        dirty_ = true;
        held_[i] = true;
        return true;
    }
    return write_cfg();
}

bool Settings::take_prior(int i, Prior *p)
{
    if (i < 0 || prior_i_ != i) {
        return false;
    }
    *p = prior_;
    prior_i_ = -1;
    return true;
}

bool Settings::restore(int i, const Prior &p)
{
    if (i < 0 || i >= n_ || items_[i].kind) {
        return false;
    }
    core_[i] = p.core;
    ovr_[i] = p.ovr;
    held_[i] = p.held;
    prior_i_ = -1;
    if (!cfg_path_[0]) {
        return false;
    }
    if (autosave_ != 2) {
        return true;                                   // the change waited for a save; so does what is back (a save writes the item as it now is)
    }
    return write_cfg();                                // core_ -1 again: the fallback start's shadow line of the item is written, as before the change
}

const char *Settings::text(int i) const
{
    if (i < 0 || i >= n_ || !items_[i].kind) {
        return "";
    }
    if (core_[i] >= 0 && tix_[i] >= 0) {
        return tpool_[tix_[i]];
    }
    return hix_[i] >= 0 ? hpool_[hix_[i]] : (items_[i].values ? items_[i].values[0] : "");
}

bool Settings::set_text(int i, const char *s)
{
    if (i < 0 || i >= n_ || !items_[i].kind) {
        return false;
    }
    if (tix_[i] < 0) {
        if (ntext_ >= TEXT_N) {
            return false;
        }
        tix_[i] = (int8_t)ntext_++;
    }
    snprintf(tpool_[tix_[i]], TEXT_LEN, "%s", s ? s : "");
    core_[i] = 0;
    if (!cfg_path_[0]) {
        fail("There is no bundle path, so there is no settings file");
        return false;
    }
    if (autosave_ != 2) {
        dirty_ = true;
        held_[i] = true;
        return true;
    }
    return write_cfg();
}

bool Settings::reset_to_host()
{
    memset(extra_, 0, sizeof(extra_));
    memset(mnt_, 0, sizeof(mnt_));
    shadow_drop();                                     // T294 B1: the file goes, the fallback start's copy of it too
    prior_i_ = -1;
    for (int i = 0; i < n_; i++) {
        core_[i] = -1;
    }
    if (!cfg_path_[0]) {
        return true;
    }
    uint64_t size = 0;
    bool dir = false;
    if (!fs_->stat(cfg_path_, &size, &dir)) {
        return true;                                 // nothing to remove
    }
    if (fs_->remove(cfg_path_) || write_cfg()) {     // an empty section is the same as no file
        save_failed_ = false;
        return true;
    }
    return false;
}

const char *Settings::take_notice()
{
    if (!notice_pending_) {
        return "";
    }
    notice_pending_ = false;
    return notice_;
}

bool Settings::extra_get(const char *key, char *val, int n) const
{
    for (int i = 0; i < EXTRA_MAX; i++) {
        if (extra_[i].used && !strcasecmp(extra_[i].key, key)) {
            snprintf(val, n, "%s", extra_[i].val);
            return true;
        }
    }
    return false;
}

bool Settings::extra_set_mem(const char *key, const char *val)
{
    if (strlen(key) >= sizeof(extra_[0].key) || strlen(val) >= sizeof(extra_[0].val)) {
        return false;
    }
    int slot = -1;
    for (int i = 0; i < EXTRA_MAX; i++) {
        if (extra_[i].used && !strcasecmp(extra_[i].key, key)) { slot = i; break; }
        if (!extra_[i].used && slot < 0) slot = i;
    }
    if (slot < 0) {
        return false;
    }
    extra_[slot].used = true;
    snprintf(extra_[slot].key, sizeof(extra_[slot].key), "%s", key);
    snprintf(extra_[slot].val, sizeof(extra_[slot].val), "%s", val);
    return true;
}

bool Settings::extra_set(const char *key, const char *val)
{
    if (!extra_key(key) || !extra_set_mem(key, val)) {
        return false;
    }
    if (!cfg_path_[0]) {
        fail("There is no bundle path, so there is no settings file");
        return false;
    }
    if (autosave_ != 2) {                              // Auto Save Config is Off or Ask: the map waits with the other changes for save()
        dirty_ = true;
        return true;
    }
    return write_cfg();
}

// ---- T180 D2: the mounted media in the file ----
bool Settings::mount_set_mem(const char *key, const char *val)
{
    if (strlen(key) >= sizeof(mnt_[0].key) || (val && strlen(val) >= sizeof(mnt_[0].val)) || strncasecmp(key, "Mount ", 6)) {
        return false;
    }
    int slot = -1, free_slot = -1;
    for (int i = 0; i < MOUNT_MAX; i++) {
        if ((mnt_[i].used || mnt_[i].gone) && !strcasecmp(mnt_[i].key, key)) { slot = i; break; }
        if (!mnt_[i].used && !mnt_[i].gone && free_slot < 0) free_slot = i;
    }
    if (!val) {
        if (slot >= 0) {
            memset(&mnt_[slot], 0, sizeof(mnt_[slot]));
            if (keep_) {                               // T294 B1: removed in the fallback start: the shadow's line of this key is left out too
                mnt_[slot].gone = true;
                snprintf(mnt_[slot].key, sizeof(mnt_[slot].key), "%s", key);
            }
        }
        return true;
    }
    if (slot < 0) {
        slot = free_slot;
    }
    if (slot < 0) {
        return false;
    }
    mnt_[slot].used = true;
    mnt_[slot].gone = false;
    snprintf(mnt_[slot].key, sizeof(mnt_[slot].key), "%s", key);
    snprintf(mnt_[slot].val, sizeof(mnt_[slot].val), "%s", val);
    return true;
}

bool Settings::mount_get(const char *key, char *val, int n) const
{
    for (int i = 0; i < MOUNT_MAX; i++) {
        if (mnt_[i].used && !strcasecmp(mnt_[i].key, key)) {
            snprintf(val, n, "%s", mnt_[i].val);
            return true;
        }
    }
    return false;
}

bool Settings::mount_put(const char *key, const char *val)
{
    char was[MOUNT_VAL_LEN];
    bool had = mount_get(key, was, sizeof(was));
    if (had ? (val && !strcmp(was, val)) : !val) {
        return true;                                   // nothing changes, nothing is written
    }
    if (!mount_set_mem(key, val)) {
        fail("A mounted medium cannot be stored (the path is too long or there are too many)");
        return false;
    }
    if (!cfg_path_[0]) {
        fail("There is no bundle path, so there is no settings file");
        return false;
    }
    return write_cfg();
}

// T294 review nit 6: the fallback start's shadow holds a mount of this core (a line the next write would keep)
struct ShadowMount { const Settings *s; bool any; };
bool Settings::shadow_has_mount() const
{
    if (!keep_ || !shadow_ || drop_mounts_) {
        return false;
    }
    ShadowMount m = { this, false };
    cfgfile_parse(shadow_, shadow_len_, [](void *user, const char *store, const char *key, const char *) {
        ShadowMount *sm = (ShadowMount *)user;
        sm->any = sm->any || (!strcasecmp(store, sm->s->store_) && !strncasecmp(key, "Mount ", 6));
    }, &m);
    return m.any;
}

bool Settings::mounts_clear(bool stored_too)
{
    const bool drop = stored_too && shadow_has_mount();
    bool any = drop;
    for (int i = 0; i < MOUNT_MAX; i++) {
        any |= mnt_[i].used;
    }
    if (!any) {
        return true;
    }
    for (int i = 0; i < MOUNT_MAX; i++) {
        if (mnt_[i].used && keep_ && !drop) {          // T294 B1: in the fallback start the run's own mounts are removed; the shadow's stay as they were saved
            mnt_[i].used = false;
            mnt_[i].gone = true;
            mnt_[i].val[0] = 0;
        } else if (!mnt_[i].gone || drop) {
            memset(&mnt_[i], 0, sizeof(mnt_[i]));
        }
    }
    if (drop) {
        drop_mounts_ = true;                           // T294 review nit 6: the person's Off in the fallback start: the shadow's mounts go too, as a normal run clears every stored mount
    }
    return cfg_path_[0] ? write_cfg() : true;
}

// ---- a setting by its key, cheaply: the key literal's address is the cache's key (a Settings object lives for the whole run, but is made again after the merge) ----
int cfg_value(CoreCtx *c, const char *key, int def)
{
    static const Settings *seen;
    static struct { const char *key; int16_t ix; } cache[96];
    static int n;
    if (!c->settings) {
        return def;
    }
    if (seen != c->settings) {
        seen = c->settings;
        n = 0;
    }
    for (int i = 0; i < n; i++) {
        if (cache[i].key == key) {
            return cache[i].ix >= 0 ? c->settings->value(cache[i].ix) : def;
        }
    }
    int ix = c->settings->find(key);
    if (n < 96) {
        cache[n].key = key;
        cache[n].ix = (int16_t)ix;
        n++;
    }
    return ix >= 0 ? c->settings->value(ix) : def;
}

int cfg_number(CoreCtx *c, const char *key, int def)
{
    int ix = c->settings ? c->settings->find(key) : -1;
    return ix >= 0 ? c->settings->item(ix).base + c->settings->value(ix) : def;
}

const char *cfg_text(CoreCtx *c, const char *key)
{
    int ix = c->settings ? c->settings->find(key) : -1;
    const char *t = ix >= 0 ? c->settings->text(ix) : "";
    while (*t == ' ') {
        t++;
    }
    return t;
}

// ---- T294 D7: the host layer ---------------------------------------------------------------------------------------------------------------
void HostCfgLayer::on_item(void *user, const char *store, const char *key, const char *value)
{
    HostCfgLayer *l = (HostCfgLayer *)user;
    if (cfgfile_label_equal(store, l->store_)) {
        if (l->nitem_ < ITEMS) {
            Item &it = l->item_[l->nitem_++];
            snprintf(it.key, sizeof(it.key), "%s", key);
            snprintf(it.val, sizeof(it.val), "%s", value);
        }
    }
    for (int i = 0; cfgfile_label_equal(store, LEDSHARE_SECTION) && i < LED_HOST_COUNT; i++) {
        const int v = cfgfile_label_equal(key, ledshare_item(i)) ? ledshare_index(value) : -1;
        if (v >= 0) {
            l->led_[i] = (int8_t)v;
        }
    }
    int n;
    const HostShare *t = hostshare_table(&n);
    for (int i = 0; i < n && i < SHARED; i++) {
        if (cfgfile_label_equal(store, t[i].section) && cfgfile_label_equal(key, t[i].item)) {
            snprintf(l->shared_[i], sizeof(l->shared_[i]), "%s", value);
        }
    }
}

void HostCfgLayer::read(const char *store)
{
    read_ = true;
    snprintf(store_, sizeof(store_), "%s", store ? store : "");
    nitem_ = 0;
    memset(shared_, 0, sizeof(shared_));
    memset(led_, 0, sizeof(led_));
    char *text = fs_ ? (char *)malloc(HOSTSHARE_CFG_MAX + 1) : 0;        // only while it is read: the items it holds are kept, not the file
    if (!text) {
        return;
    }
    SetIoCoreFs io(fs_);
    int got = setloc_load(io, SETF_HOST_CFG, text, HOSTSHARE_CFG_MAX);
    if (got > 0) {
        cfgfile_parse(text, got, on_item, this);
    }
    free(text);
}

bool HostCfgLayer::get(const char *store, const char *key, char *val, int n)
{
    if (!read_ || !cfgfile_label_equal(store ? store : "", store_)) {
        read(store);
    }
    for (int i = 0; i < nitem_; i++) {
        if (cfgfile_label_equal(item_[i].key, key)) {
            snprintf(val, n, "%s", item_[i].val);
            return true;
        }
    }
    int nt;
    const HostShare *t = hostshare_table(&nt);
    for (int i = 0; i < nt && i < SHARED; i++) {
        const char *c = shared_[i][0] && cfgfile_label_equal(t[i].key, key) ? hostshare_core(&t[i], shared_[i]) : 0;
        if (c) {
            snprintf(val, n, "%s", c);
            return true;
        }
    }
    return false;
}

uint8_t HostCfgLayer::led(int n)
{
    if (!read_) {
        read("");                                        // no store's items: a later get() reads again for its own
    }
    return ledshare_byte(n >= 0 && n < LED_HOST_COUNT ? led_[n] : 0);
}

void settings_start(Settings *s, int mode)
{
    switch (mode) {
    case SS_RESTORE:
        s->set_safe(true);                           // the defaults; the stored file is neither read nor written
        break;
    case SS_FALLBACK:                                // T294 D8: the host's defaults, no value and no mount of the core's own; nothing is written here. A change
        s->load(false);                              // the person makes is written at once, merged into the shadow of the .cfg (write_cfg, build)
        break;
    default:
        s->load();
        break;
    }
}
