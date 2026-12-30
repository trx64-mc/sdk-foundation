// The config overlay of the host (T198 D2/D9/D11/D13/D14, S2-S6, S9, S12, S15): RIGHT on a core row of the boot menu or on a .cor in the File Browser opens a modal list
// "<core> - start with": "No config" first, then the core's configs (<core folder>/configs/*.cfg, and media/*.mnt of before T198 through configlist.h). The state is here;
// the screen draws it as the pick list it already has (hc_cfgov_pick) and the keys come through the key map (context HCX_CFG). No LVGL, no FreeRTOS. The host lists,
// starts, renames, deletes, makes (T389 D9) and marks the default.
#ifndef HOST_HOSTCORE_CFGOV_H
#define HOST_HOSTCORE_CFGOV_H

#include "bootcfg.h"
#include "cfw.h"
#include "configlist.h"
#include "coremaint.h"
#include "fileops.h"
#include "host_core_txp.h"

#define HC_CFGOV_ROWS 8                                  // D11: rows visible in the overlay, the rest scrolls

struct HcCfgOv {
    bool open;
    bool can_new;                                        // T389 D9: a config can be made (a core with a folder of its own, no firmware file)
    bool browse;                                         // opened from the File Browser: the sub text names the file that RETURN starts
    int entry;                                           // the boot.cfg entry of the core, -1 when the core is not in the boot menu
    char path[200];                                      // the .cor
    char dir[200];                                       // its core folder
    char title[96];
    ConfigList l;
    char def[CONFIG_NAME_MAX + 1];                       // the default config of the entry ("" = none)
    bool fw;                                             // T271: a foreign firmware (.cfw/.ue2): no configs, and no safe-graphics row (nothing is handed over to it)
    bool gideon;                                         // T304 D3, D4: a stock firmware (a large .cor of origin foreign or backup, a .cfw/.ue2): the last row is "Start with default settings"
    int np;                                              // T271 D12: the patch rows, after the configs: the registered .txp that fit the entry's bitstream, and the one that is its default but no longer fits
    uint8_t prow[HC_TXP_ROWS];                           // the patch's index in the registry
    bool pgrey[HC_TXP_ROWS];                             // D5: it no longer fits: greyed with its reason, neither starts nor is the default
    char pwhy[HC_TXP_ROWS][64];
    int8_t src;                                          // T382: does another stock firmware of the boot menu have settings: -1 not looked yet (the cursor on the row looks), 0 no, 1 yes
    int cur;                                             // 0 = "No config" ("Start with its settings" for a firmware file, T304), 1..l.n = config cur-1, then the np patches, then (not for a foreign firmware) "Boot safe graphics mode" (T224 D1),
                                                         // then (a stock firmware only) "Take over settings from ..." (T382) and "Start with default settings" (T304 D3)
    int top;                                             // first visible row
    int ask;                                             // 1: delete is armed (the second DEL deletes)
    char msg[96];
    int msgtone;
};

// The directory listing and the file operations: the board's (hostfs_cm / hostfs_fo) or a bench's.
void hc_cfgov_io(CmFs *cm, FoFs *fo);

// The number of configs of a core (the badge, `configs: n` of the status). One directory read per generation and path (S15); hc_cfgov_forget() starts a new generation.
int hc_cfgov_count(const char *cor_path);
int hc_cfgov_nconfigs(int entry, const char *cor_path);            // T271: hc_cfgov_count without the patches the entry offers: what a large .cor's "N configs" badge shows
void hc_cfgov_forget(void);
// T229 Q3: the cached count (peek), a count out of the row cache is put back (seed). The first frame shows it; recount_step then lists the folders of one seeded
// core (one unit, called by the main loop when it has nothing else to read) and says which boot.cfg entry it was and whether the count changed.
bool hc_cfgov_peek(const char *cor_path, int *n);
void hc_cfgov_seed(const char *cor_path, int n);
bool hc_cfgov_recount_step(int *idx, bool *changed);

// Opens the overlay for a core. T224 D1: it opens with no config too (the last row is the rescue start); the caller keeps it from foreign firmware (.cfw/.ue2); a large .cor opens it (T223 D4). `entry`: its boot.cfg index or -1.
bool hc_cfgov_open(const char *cor_path, const char *title, int entry, bool browse = false);
void hc_cfgov_close(void);
const HcCfgOv &hc_cfgov(void);
bool hc_cfgov_is_open(void);

bool hc_cfgov_paged(void);                                // more rows than the overlay shows
void hc_cfgov_page(int pages);                            // T296: a page of rows; the window follows (T348: `pages` of them, negative up)
void hc_cfgov_move(int dir);                              // UP / DOWN; the window follows
const char *hc_cfgov_cur_name(void);                     // "" on "No config" and on the safe row; "@<file>" on a patch row (the name a start and the default take, T271)
bool hc_cfgov_on_patch(void);                            // T271: the cursor is on a patch row
void hc_cfgov_say(const char *msg, int tone);            // the overlay's message line
bool hc_cfgov_patch_grey(void);                          // ... and it does not fit the entry's firmware any more
bool hc_cfgov_on_safe(void);                             // T224 D1: the cursor is on the row "Boot safe graphics mode"
bool hc_cfgov_on_defaults(void);                         // T304 D3: the cursor is on the row "Start with default settings" (a stock firmware only)
// ---- T382: the settings of another stock firmware copied into this one -------------------------------------------------------------------------------------------------
#define HC_TAKE_MAX 24                                   // the list holds as many as the web page shows of a pick list (hostdomain.cc PICK_MAX)
// The board's side (cfgseesaw.h cs_board_last, cs_board_has, cs_board_take); a bench gives its own, null: no firmware has settings.
struct HcTakeIo {
    void (*last)(char *out, int cap);                    // the firmware that ran last, "" none
    bool (*has)(const char *last, const char *path);     // `path` has settings
    bool (*take)(const char *src, const char *dst, const char **why);
};
bool hc_cfgov_stock(const char *path);                    // a stock firmware: it starts with default settings too, and takes the settings of another one
bool hc_cfgov_take_has(const char *path);                 // the entry at `path` has settings to take
bool hc_cfgov_take_paths_run(const char *src, const char *dst, const char **why);     // takes them; the overlay's row and config.take end here
void hc_cfgov_take_io(const HcTakeIo *io);
struct HcTakeFw {
    char path[BOOT_PATH_MAX + 1];
    char name[BOOT_NAME_MAX + 1];                        // the entry's name in the boot menu
    char ver[24];                                        // "" = not said
    CfwInfo ci;                                          // what the file says of itself; self_name "" = nothing
    char label[40];                                      // the row of the list: name and version; `twice`: version and path
    bool twice;                                          // another row has the same name and version
    uint8_t no;                                          // ... and the same version and path as far as the row shows it: its number among them, 0 none
};
bool hc_cfgov_on_take(void);                             // the cursor is on the row "Take over settings from ..."
bool hc_cfgov_take_ready(void);                          // RETURN on that row: another firmware has settings; else the message line says that none has
// The boot menu's other firmwares with settings, the one that ran last first: path and name only, no firmware file is read. *more: there are more than max; without `more` the look ends at the max-th.
int hc_cfgov_take_paths(HcTakeFw *out, int max, bool *more = 0);
bool hc_cfgov_take_read(HcTakeFw *f);                    // reads one file's version (half a megabyte); false: the file is there and is no stock firmware (it has no place in the list)
void hc_cfgov_take_labels(HcTakeFw *f, int n);
// The question, `n` lines of at most HC_PAGE_LINES with their tones, unbroken; the last ones are the warnings (S5)
struct HcTakeAsk {
    char line[5][124];
    uint8_t tone[5];
    int n;
};
void hc_cfgov_take_target(HcTakeFw *f);                  // the overlay's own firmware
void hc_cfgov_take_ask(const HcTakeFw &src, const HcTakeFw &dst, HcTakeAsk *a);
bool hc_cfgov_take(const HcTakeFw &src);                 // copies; the message line says what happened

// D: the config under the cursor becomes the default of the entry (again: no default); on "No config": no default. HCR_*-like: true when changed.
bool hc_cfgov_default(void);
// DEL: the first call arms, the second deletes the config under the cursor. Returns 1 armed, 2 deleted, 0 nothing (No config, or it failed: msg says why).
int hc_cfgov_delete(void);
// The rename of the config under the cursor; false and msg when it cannot be done.
bool hc_cfgov_rename(const char *to);
void hc_cfgov_disarm(void);
// A config was just written (the board's "New config", T389 D9): the list is read again and the cursor stands on it; the message line says so.
void hc_cfgov_created(const char *name);

// The overlay as the screen's pick list (the rows, the window, the keys line).
struct HcWifiPick;
void hc_cfgov_pick(HcWifiPick *p);

// T360: the page's list of the configs of a core, stateless (the overlay's own state is not touched): false when the path has no core folder. `dir` is the core folder.
bool hc_cfgov_names(const char *cor_path, ConfigList *l, char *dir, int dcap);
// The change of a config for every client (the operations config.default, .rename, .delete): HWC_AUTO, HWC_RENAME, HWC_DELETE with the arguments and answers of hc_web_cfg_op
int hc_config_change(int op, const char *cor_path, int entry, const char *a, const char *b, const char **why);
bool hc_cfgov_exists(const char *cor_path, const char *name);   // T198 S13: the core has a config of that name (configs/ or the legacy media/)

// The text of the badge on a core row: "" for none, else "3 configs" / "1 config"; a foreign firmware's count is patches only ("2 patches").
void hc_cfgov_badge_fw(int n, char *out, int cap);
// The text of the badge on a core row: "" for none, else "3 configs" / "1 config".
void hc_cfgov_badge(int n, char *out, int cap);

#endif
