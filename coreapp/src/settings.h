// Settings of a core application: three layers and one place to write (T93 D10, T84 D11).
//
//   value = the core layer (<name>.cfg beside the .cor) if the item is set there,
//           else the host layer (the flash settings, read only),
//           else the descriptor's default.
//   Every change goes into the .cfg at once (Q3); nothing here can write the flash - FlashLayer has no write method, and
//   tests/coreapp/ counts the flash accesses of a whole session.
// A medium that cannot be written is reported once; the settings keep working for the session. Pure.
#ifndef COREAPP_SETTINGS_H
#define COREAPP_SETTINGS_H

#include <stdint.h>
#include "desc.h"
#include "ledshare.h"

// The host's settings, as the flash holds them. Read only on purpose. get() fills val with the item's label and returns
// true when the flash has a value for [store] key.
class FlashLayer {
public:
    virtual ~FlashLayer() { }
    virtual bool get(const char *store, const char *key, char *val, int n) = 0;
};

#define SETTINGS_MAX 340                 // the descriptor's own, the application's Picture and what libraries contribute (T104.1 D5)
#define SETTINGS_HASH 1024               // slots of the name index: a power of two above twice SETTINGS_MAX

class Settings {
public:
    enum Layer { L_DEFAULT = 0, L_HOST, L_CORE };

    // items/n/store from the descriptor. cfg_path may be "" (no hand-over): the settings then live in memory only.
    Settings(const Setting *items, int n, const char *store, CoreFs *fs, const char *cfg_path, FlashLayer *flash);
    ~Settings();
    Settings(const Settings &) = delete;
    Settings &operator=(const Settings &) = delete;

    // Reads the flash layer, then the .cfg. A missing .cfg is the normal case; an unreadable one is told once.
    // T294 D8: with core_layer false the .cfg's values are not used (no value, no pad map, no mount of the core's own): the host layer and the defaults run.
    // Its "Seen EDID" (T288 D5, the screens that kept a picture rate) is read all the same: state, not a setting or a medium (T294 D19). Its text is kept aside (the shadow, on the heap) and value() never reads it; a write of the .cfg in this run (a change the person makes, written at once as in a
    // normal run, or a save) is the shadow with only the items, pad maps and mounts this run changed replaced, so every other saved value and mount stays (T294 review B1).
    void load(bool core_layer = true);
    // T294 D8: the last load() was the fallback start's (core_layer false): the .cfg gave no value. A rescan that would read the .cfg again (romset.cc) leaves it so.
    bool fallback() const { return fallback_; }

    int count() const { return n_; }
    // Counts up with every new Settings object and every rebind (a new config): equal generation, equal indexes (SvcSettings::generation).
    uint32_t generation() const { return gen_; }
    const Setting &item(int i) const { return items_[i]; }
    int value(int i) const;
    Layer layer(int i) const;
    const char *label(int i) const { return items_[i].values[value(i)]; }
    // The index of the setting named `key` (case folded, as the stored keys of the .cfg are), -1 for none; with two equal keys the first. A name-hash index answers it, built when the
    // object is made and never again (a rebind changes the generation, not the items), so a lookup costs about one key comparison instead of one per setting before it.
    int find(const char *key) const;
    // What the lookups cost, process wide, for the menu simulator and the unit: calls of find, the key comparisons they made, and the comparisons the linear scan this index replaced
    // would have made for the same calls (index + 1 for a hit, every setting for a miss).
    struct FindStats { uint32_t calls, compares, linear; };
    static FindStats find_stats();
    static void find_stats_reset();

    // Sets the core layer and writes the .cfg. Returns false when the file could not be written (the value holds anyway).
    bool set(int i, int v);
    // T294 review SF1: what item i held before the last set(i) changed it - its core layer, its override (override_value), whether it waited for a save.
    // take_prior hands it out once: false when the last set() was another item's, or it was taken already (load() drops it). restore(i, p) puts it back and
    // writes the .cfg as set() does, so a change that is taken back (a picture question nobody answered) leaves the file as it was: in the fallback start
    // the override is in force again and the shadow's line of the item is written again, never the override.
    struct Prior { int16_t core, ovr; bool held; };
    bool take_prior(int i, Prior *p);
    bool restore(int i, const Prior &p);

    // A text setting (Setting::kind 1 to 4): the text in force (the core layer, else the default), and a new one. A text setting has no value index.
    // set_text keeps at most text_max() characters (a longer text is cut here; SvcSettings::set_text refuses it).
    const char *text(int i) const;
    bool set_text(int i, const char *s);
    static int text_max() { return TEXT_LEN - 1; }

    // T164 G12: the labels of item i changed (the Picture list follows the screen). The stored indexes of the host and core layers are looked up again
    // by their old label in the new list; a label the new list lacks falls back to the next layer. Nothing is written.
    void remap(int i, const char *const *old_values, int old_n);

    // Removes the core layer: deletes the .cfg (or, when it cannot be deleted, empties it). The values fall back to the host
    // layer and then to the defaults. Returns false when the file could not be removed.
    bool reset_to_host();

    // Auto Save Config (T104.2 UI, Gideon's item): 0 Off and 1 Ask keep a change in memory until save() writes the .cfg, 2 Auto writes at once (the default).
    void set_autosave(int mode) { autosave_ = mode; }
    // T228 R21 safe mode (RESTORE held at the start): the defaults run and no change reaches the stored file, only a save on purpose (save()).
    void set_safe(bool on) { safe_ = on; }
    bool safe() const { return safe_; }
    int autosave() const { return autosave_; }
    bool dirty() const { return dirty_; }
    bool item_held(int i) const { return i >= 0 && i < n_ && held_[i]; }   // T192.3 S11: this setting was changed and waits for save()
    bool save();                                      // writes the .cfg now; false when it could not be written
    // T224 D2/D3: a value in force for this run only. value() answers it; no file (the .cfg, a config exported by "Save as config") is ever written with it, they get the stored value
    // (the core layer, else the host layer, else the default). set() on the same item ends the override: what the person chooses is stored as always. load() and rebind() drop all.
    void override_value(int i, int v);
    // T156: keys of the core's own that are not choices from a list (the recorded pad maps, "Pad 1 map=..."). Only keys that start with
    // "Pad " and the key "Seen EDID" (T288 D5, the screens that kept a picture rate) are kept; they are written with the settings and removed with them.
    bool extra_get(const char *key, char *val, int n) const;
    bool extra_set(const char *key, const char *val);
    // T180 D2: the media that are mounted, one key per slot ("Mount DF0=/usb0/WB32/Install.adf"). They are not settings (no descriptor item): the file holds
    // them beside the items and the application writes and reads them (mediamounts.h). mount_put writes the .cfg at once - a mount is stored when it happens,
    // whatever Auto Save Config says - and with it any other change that is held back. A null `val` removes the key. False: no room, a value that does not fit
    // a line of the file, or the file could not be written (the value holds in memory).
    enum { MOUNT_MAX = 12, MOUNT_KEY_LEN = 16, MOUNT_VAL_LEN = 200 };
    bool mount_get(const char *key, char *val, int n) const;
    bool mount_put(const char *key, const char *val);
    // Removes every stored mount; writes the file when there was one. stored_too (T294 review nit 6): in the fallback start the .cfg's own mounts (the shadow's)
    // go too, as a normal run clears every stored mount - the caller passes it when Off is the person's choice of this run, never for the start's own default
    // (T294 D8: the start writes nothing). Outside the fallback start it changes nothing.
    bool mounts_clear(bool stored_too);

    // T198: a config is a full copy of the settings and the mounts in the text format of the .cfg. export_config writes every item at the value in force and the given mounts
    // ("Mount DF0" -> spec; null/0: the ones the settings keep) to `path`, never to the settings' own file; false when it could not be written. *nsettings: the items written.
    bool export_config(const char *path, const char *const *mk, const char *const *mv, int nm, int *nsettings) const;
    // T198 D4, D5: the settings now live in another file (a config): the core layer, the extras and the mounts are read from it and every later change is written to it. The
    // file the settings had before is not touched. A missing file leaves everything at the host layer and the defaults.
    void rebind(const char *path);
    const char *path() const { return cfg_path_; }

    // The one line the screen shows when saving failed, once; "" afterwards (until the next failure after a success).
    const char *take_notice();
    bool saving_possible() const { return cfg_path_[0] != 0 && !save_failed_; }
    bool has_path() const { return cfg_path_[0] != 0; }

private:
    const Setting *items_;
    uint32_t gen_;
    int n_;
    const char *store_;
    CoreFs *fs_;
    char cfg_path_[256];
    FlashLayer *flash_;
    int16_t hidx_[SETTINGS_HASH];     // the name index: the item of each slot of an open-addressing table over the case-folded key, -1 empty (index_build)
    void index_build();
    int16_t host_[SETTINGS_MAX];      // -1: not set in the flash
    int16_t core_[SETTINGS_MAX];      // -1: not set in the .cfg
    int16_t ovr_[SETTINGS_MAX];       // -1: none; else the value this run uses instead (override_value)
    enum { TEXT_N = 120, TEXT_LEN = 128 };
    int8_t tix_[SETTINGS_MAX];        // a text setting's place in tpool_, -1 none
    char tpool_[TEXT_N][TEXT_LEN];    // the texts the core layer holds (T104.2 UI)
    int ntext_;
    enum { HTEXT_N = 8 };
    int8_t hix_[SETTINGS_MAX];        // T212 D2/S9: a text setting's host value, its place in hpool_, -1 none
    char hpool_[HTEXT_N][TEXT_LEN];
    int autosave_;
    bool safe_ = false;
    bool dirty_;
    bool held_[SETTINGS_MAX];         // per setting: changed, not written yet (Auto Save Config Off or Ask)
    enum { EXTRA_MAX = 6 };
    struct Extra { char key[24]; char val[80]; bool used; } extra_[EXTRA_MAX];
    // gone: T294 B1, the fallback start only - this run removed the mount of `key`, so a write leaves the shadow's line of that key out too
    struct Mount { char key[MOUNT_KEY_LEN]; char val[MOUNT_VAL_LEN]; bool used; bool gone; } mnt_[MOUNT_MAX];
    bool save_failed_;
    bool notice_pending_;
    char notice_[160];
    // T294 B1: the fallback start's .cfg (load(false)). keep_: a .cfg was there, so a write merges into its text; shadow_ null with keep_ set: it could not be
    // read or kept, and a write is refused (it would replace values this run never saw).
    bool keep_ = false;
    bool fallback_ = false;
    bool drop_mounts_ = false;        // T294 review nit 6: the person's Persist Off in the fallback start: a write leaves the shadow's mounts out too
    char *shadow_ = 0;
    int shadow_len_ = 0;
    int16_t prior_i_ = -1;            // T294 review SF1: the item of the last set(), -1 none (take_prior)
    Prior prior_;
    void shadow_drop();
    bool mount_touched(const char *key) const;
    bool shadow_has_mount() const;
    static void on_shadow(void *user, const char *store, const char *key, const char *value);
    static void on_seen(void *user, const char *store, const char *key, const char *value);

    static bool extra_key(const char *key);
    bool write_cfg();
    bool build(char *buf, int max, int *pos, bool all, const char *const *mk, const char *const *mv, int nm) const;
    bool extra_set_mem(const char *key, const char *val);
    bool mount_set_mem(const char *key, const char *val);
    void fail(const char *what);
    static void on_item(void *user, const char *store, const char *key, const char *value);
    int label_index(int i, const char *label) const;
    int stored_value(int i) const;    // value() without the override
};

// T294 D7: the host layer of the core application: host.cfg (setloc.h SETF_HOST_CFG), read only (hostshare.h). get(store, key): the item `key` of the section [store]
// when host.cfg has it; else, for a setting the host shares with the cores (hostshare.h), the host's item with its label mapped to the core's. The file is
// read once, at the first get (and again for another store); a missing or unreadable host.cfg gives nothing.
// led(n): the register byte of the host's LED row n (T385 D6, ledshare.h [LED]); LED_HOST_AUTO without the file, the section or a known value.
class HostCfgLayer : public FlashLayer {
public:
    explicit HostCfgLayer(CoreFs *fs) : fs_(fs) { }
    bool get(const char *store, const char *key, char *val, int n);
    uint8_t led(int n);
    enum { ITEMS = 16, KEY = 40, VAL = 40, SHARED = 4 };
private:
    struct Item { char key[KEY], val[VAL]; };
    static void on_item(void *user, const char *store, const char *key, const char *value);
    void read(const char *store);
    CoreFs *fs_;
    bool read_ = false;
    char store_[48] = "";
    Item item_[ITEMS];
    int nitem_ = 0;
    char shared_[SHARED][VAL];                         // the host's label of each row of hostshare_table, "" when host.cfg has none
    int8_t led_[LED_HOST_COUNT] = { };                 // the value of each [LED] item (ledshare.h), 0 = Auto
};

// T294 D8, T228 R21: how a start reads the settings. SS_NORMAL both layers; SS_RESTORE (RESTORE held) the defaults, nothing read and nothing written but a save on
// purpose (safe mode); SS_FALLBACK (the boot menu's fallback start, the hand-over's safe flag) the host layer and the defaults: the core's .cfg gives no value and no
// mount (load(false); only its screens that kept a picture rate, "Seen EDID") and the start writes nothing; a change the person makes in this run is written at once, as in a normal run, and keeps every saved value and
// mount the run did not change (the shadow, load); a .cfg that could not be read at the start is not written. run.cc calls it for each Settings object of a start.
enum SettingsStart { SS_NORMAL = 0, SS_RESTORE, SS_FALLBACK };
void settings_start(Settings *s, int mode);

#endif
