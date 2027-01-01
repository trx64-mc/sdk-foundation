// The host application's headless core (T192.2 P1, T192 D23): what the host's screen is a client of. No LVGL, no FreeRTOS, no trx_*, no key waits.
//
// The key map is ONE table (host_core.cc, KEYMAP): (context, key) -> intent. The board's keys, a remote `key` intent and a declared action all end in an intent
// of this file's enum; hostui.cc runs the intent (on_key) and draws what the state says. The footer legends of the screen are generated from the same table
// (hc_foot), so a key that moves in the table moves in the legend.
#ifndef HOST_HOSTCORE_H
#define HOST_HOSTCORE_H

#include <stdint.h>
#include "bootcfg.h"
#include "startcheck.h"
#include "hostvideo.h"
#include "coreboot.h"
#include "cor.h"
#include "cfw.h"

// ---- the contexts: which part of the keymap the screen takes a key with -------------------------------------------------------------------
enum HcCtx {
    HCX_PICTURE = 0,       // a picture change waits for a key: the first key of any view is spent on it (RETURN or any key keeps it, LEFT / ESC goes back)
    HCX_MENU,              // F1
    HCX_BROWSE,            // F3, normal mode
    HCX_BROWSE_PICK,       // F3, the copy / move target pick
    HCX_BROWSE_INSPECT,    // F3, the pick of a .cfw/.ue2 to look into
    HCX_BROWSE_ASK,        // F3, "replace the file that is there?"
    HCX_BROWSE_ASK_REG,    // T271: the same question for the registering of a .txp ("Replace? Y/N": Y says yes too)
    HCX_EDIT,              // F7 (T328 D1)
    HCX_SET,               // F8, every tab
    HCX_WIFI,              // F8, the WiFi page
    HCX_ETH,               // T328 D13: F8, the Ethernet page
    HCX_PICMODES,          // F8, the Picture page (T187 D5): the modes the screen names
    HCX_CORES,             // F8, Cores and ROMs, the list
    HCX_CORES_ASK1,        // ... the first question
    HCX_CORES_ASK2,        // ... the second question
    HCX_DOWNLOAD,          // T328 D1: F5 Download
    HCX_COLORS,            // the colour test
    HCX_CFG,               // T198: the config overlay over F1 or F3
    HCX_FIND,              // T192.4: the search overlay is open: it owns every key (no global keys, like HCX_PICTURE)
    HCX_WIZARD,            // T294: the setup wizard is open: it owns every key (no global keys); the picture question still comes first
    HCX_SET_ASK,           // T305 D2: F8, the question of Power cycle / Power off: RETURN says yes, every other key no
    HCX_DL_ASK,            // T328 D16, D21: F5, the question of DEL or U: RETURN says yes, every other key no
    HCX_DL_HOME,           // T239.4.2 S16: F5, the question of the home medium (an empty boot menu): LEFT / RIGHT another medium, RETURN yes, <- no
    HCX_DL_GATE,           // T328 D20: F5 has no list (the box of the four checks, no client, no index): RETURN tries again
    HCX_DL_BUSY,           // T328 D22: F5, a download runs (its bar is up): <- cancels it (the progress callback reads the key; the context names it in the foot);
                           // T239.4.2 D10: also while the indexes are read on their task: <- cancels the read, no global key leaves F5 before it ended
    HCX_APPS,              // T324 D17: F6, the page Apps
    HCX_N,
    HCX_GLOBAL = HCX_N,    // the keys of every context (the F keys, V); consulted first (not in HCX_PICTURE and HCX_FIND)
    HCX_LIST               // T296: the default keys of every list context (hc_ctx_is_list): consulted after the context's own entries, so a view's own row wins (F7: + and - move an entry)
};

// ---- the intents -------------------------------------------------------------------------------------------------------------------------
// The names are the declared actions' names (hostdecl.cc) where there is one; the others are the keys of the pages that have no row to name (the WiFi page's
// cursor, the colour test's patterns).
#define HC_ACT_LIST(X) \
    X(NONE, "") \
    X(NAV_MENU, "nav.menu") X(NAV_BROWSE, "nav.browse") X(NAV_DOWNLOAD, "nav.download") X(NAV_EDIT, "nav.edit") X(NAV_NET, "nav.net") X(NAV_SETTINGS, "nav.settings") X(NAV_APPS, "nav.apps") X(APPS_OPEN, "apps.open") \
    X(PICTURE_STEP, "picture.step") X(PICTURE_KEEP, "picture.keep") X(PICTURE_REVERT, "picture.revert") X(PM_APPLY, "picture.apply") \
    X(CURSOR_UP, "cursor.up") X(CURSOR_DOWN, "cursor.down") X(LIST_PAGE_DOWN, "list.page_down") X(LIST_PAGE_UP, "list.page_up") X(LIST_JUMP_DOWN, "list.jump_down") X(LIST_JUMP_UP, "list.jump_up") X(LIST_FIRST, "list.first") X(BACK, "back") \
    X(ENTRY_START, "entry.start") X(ENTRY_RECHECK, "entry.recheck") X(ENTRY_CHECK_ALL, "entry.check_all") X(SETLOC_PICK1, "setloc.pick1") X(SETLOC_PICK2, "setloc.pick2") X(ENTRY_MOVE_UP, "entry.move_up") X(ENTRY_MOVE_DOWN, "entry.move_down") \
    X(ENTRY_DEFAULT, "entry.default") X(ENTRY_REMOVE, "entry.remove") X(ENTRY_RENAME, "entry.rename") \
    X(BROWSE_OPEN, "browse.open") X(BROWSE_ENTER, "browse.enter") X(BROWSE_UP, "browse.up") \
    X(BROWSE_ADD, "browse.add") X(BROWSE_START, "browse.start") X(BROWSE_COPY, "browse.copy") X(BROWSE_MOVE, "browse.move") X(BROWSE_DELETE, "browse.delete") X(BROWSE_MARK, "browse.mark") X(BROWSE_MARK_ALL, "browse.mark_all") X(BROWSE_MARK_NONE, "browse.mark_none") \
    X(BROWSE_CONVERT, "browse.convert") X(BROWSE_RESTORE, "browse.restore") X(BROWSE_UPDATE, "browse.update") X(BROWSE_FORMAT, "browse.format") X(BROWSE_MCFOLDER, "browse.mcfolder") \
    X(BROWSE_PICK_CANCEL, "browse.pick_cancel") X(BROWSE_REPLACE, "browse.replace") X(BROWSE_REPLACE_CANCEL, "browse.replace_cancel") \
    X(SET_DEC, "set.dec") X(SET_INC, "set.inc") X(SET_ACTIVATE, "set.activate") \
    X(SET_TAB1, "set.tab1") X(SET_TAB2, "set.tab2") X(SET_TAB3, "set.tab3") X(SET_TAB4, "set.tab4") X(SET_TAB5, "set.tab5") \
    X(SET_KEY_REPORT, "set.key_report") X(SET_KEY_CYCLE, "set.key_cycle") X(SET_KEY_OFF, "set.key_off") \
    X(WIFI_DEC, "wifi.dec") X(WIFI_INC, "wifi.inc") X(WIFI_ACTIVATE, "wifi.activate") X(WIFI_SCAN, "wifi.scan") X(WIFI_MANUAL, "wifi.manual") \
    X(WIFI_LAST, "wifi.last") X(WIFI_DISCONNECT, "wifi.disconnect") X(WIFI_FORGET, "wifi.forget") \
    X(CORES_DELETE, "cores.delete") X(CORES_FOLDER, "cores.folder") X(CORES_IMPORT, "cores.import") X(CORES_YES, "cores.yes") X(CORES_NO, "cores.no") \
    X(NET_COLORS, "net.colors") \
    X(CONFIG_LIST, "config.list") X(CONFIG_START, "config.start") X(CONFIG_RENAME, "config.rename") X(CONFIG_DELETE, "config.delete") X(CONFIG_DEFAULT, "config.default") X(CONFIG_CREATE, "config.create") X(CONFIG_SETTINGS, "config.settings") \
    X(BROWSE_RENAME, "browse.rename") X(BROWSE_MKDIR, "browse.mkdir") X(BROWSE_HOME, "browse.home") \
    X(START_LATER, "start.later") \
    X(FIND_OPEN, "find.open") X(FIND_KEY, "find.key") \
    X(COLORS_REPORT, "colors.report") X(COLORS_SINGLE, "colors.single") X(COLORS_MULTI, "colors.multi") X(COLORS_PATTERN, "colors.pattern") X(COLORS_CLOSE, "colors.close") \
    X(WIZ_NEXT, "wizard.next") X(WIZ_BACK, "wizard.back") \
    X(SET_POWER_YES, "set.power_yes") X(SET_POWER_NO, "set.power_no") \
    X(DL_INSTALL, "download.install") X(DL_KEY_INSTALL, "download.install_key") X(DL_DOWNLOAD, "download.download") X(DL_REMOVE, "download.remove") X(DL_PREVIOUS, "download.previous") \
    X(DL_ALL, "download.update_all") X(DL_RETRY, "download.retry") X(DL_YES, "download.yes") X(DL_NO, "download.no") \
    X(DL_HOME_PREV, "download.home_prev") X(DL_HOME_NEXT, "download.home_next") X(REG_ADD, "registry.add") X(REG_REMOVE, "registry.remove") X(ND_TEST, "netdrive.test") \
    X(DL_READ, "download.read")

enum HcAct {
#define HC_X(e, n) HCA_##e,
    HC_ACT_LIST(HC_X)
#undef HC_X
    HCA_N
};

const char *hc_act_name(int act);              // "entry.start"; "" for HCA_NONE
int hc_act_by_name(const char *name);          // HCA_NONE when there is none

// ---- the key map -------------------------------------------------------------------------------------------------------------------------
#define HC_KEY_ANY (-2)                         // any key that no entry before it in the context names
#define HC_KEY_NONE (-3)                        // no key: an intent only the service queues (start.later)
// T348 D1: SHIFT with + / - jumps HC_JUMP_PAGES pages in every list. The screen turns the key and the SHIFT into one of these two codes (hc_jump_key), as the core menu's volume keys
// are made (menu_volume_key): the key map then has no SHIFT in it, and no character is used twice.
#define HC_KEY_JUMP_DOWN 0x10001
#define HC_KEY_JUMP_UP 0x10002
#define HC_JUMP_PAGES 4
// The logical key of a key and the SHIFT: HC_KEY_JUMP_DOWN / HC_KEY_JUMP_UP, else `k`. C64 keyboard: SHIFT and + / - are '{' and '}' (keyboard_c64.cc), `usb_shift` false. USB keyboard
// (keyboard_usb.cc, one US usage map): SHIFT with the + / - key of the main row is '+' / '_', with the keypad's key the same '+' / '-' as without SHIFT, so the report's modifier tells
// (`usb_shift`); the bare '+' and '-' stay the page keys. The same characters from the other keyboard's SHIFT ('{' '}' with the USB SHIFT: the keys [ and ]) are no jump keys.
int hc_jump_key(int k, bool usb_shift);
// The key the screen hands to hc_ui_input: hc_jump_key for the five characters it decides on (`usb_shift` is asked only then, and only once), every other key as it is.
int hc_logical_key(int k, bool (*usb_shift)(void));
// The USB keyboard's SHIFT (host_core.cc): the sink hands every keyboard report to hc_usb_report with the time it came; hc_usb_shift is asked for a key that came from the USB keyboard.
void hc_usb_report(const uint8_t report[8], uint32_t now);
bool hc_usb_shift(uint32_t now);
void hc_usb_reset(void);
// The key the screen hands to hc_ui_input: `from_usb` says the key came from the USB keyboard's queue (then the report's SHIFT counts); a key of the C64 keyboard, the web page or REST never sees it.
int hc_input_key(int k, bool from_usb, uint32_t now);
// The page intents (the page keys and the jump keys): the direction (+1 down, -1 up, 0 for any other intent) and the number of pages (1 for a page, HC_JUMP_PAGES for a jump).
int hc_page_dir(int act);
int hc_page_n(int act);
// `n` pages of a list: listwin_page `hc_page_n(act)` times, in the direction of `act`. True when the selection or the window moved.
bool hc_list_pages(int *sel, int *first, int count, int rows, int act);
// An intent travels in the key queue as a value no key has (the service queues intents and keys alike; on_key takes both).
#define HC_ACT_KEY_BASE 0x20000
#define HC_ACT_KEY(a) (HC_ACT_KEY_BASE + (a))
#define HC_IS_ACT_KEY(k) ((k) >= HC_ACT_KEY_BASE && (k) < HC_ACT_KEY_BASE + HCA_N)
#define HC_ACT_OF_KEY(k) ((k) - HC_ACT_KEY_BASE)

struct HcKey {
    uint8_t ctx;                               // HcCtx or HCX_GLOBAL
    int key;                                   // a KEY_ code, a character (a letter in both cases is two entries), or HC_KEY_ANY
    uint16_t act;                              // HcAct
};
const HcKey *hc_keymap(int *n);
// The intent a key takes in a context: the global entries first (not in HCX_PICTURE), then the context's own, the first match wins; HCA_NONE when there is none.
int hc_resolve(int ctx, int key);
// T296: a context whose screen shows a list (a page of rows, a window of rows, the Cores and ROMs lines): + / - and Page Down / Page Up page it unless the context's own entry takes the key.
bool hc_ctx_is_list(int ctx);
// Is `act` bound to some key in `ctx` (or globally)? An intent that no key reaches there does nothing there.
bool hc_act_in_ctx(int ctx, int act);
// The intent "back" is whatever the escape key does on the page: HCA_NONE when it does nothing there.
int hc_back_act(int ctx);
// The name the legends give the first key bound to `act` in `ctx` (global entries too): "RETURN", "UP", "A", "F1", "+". Empty when there is none.
void hc_key_name(int ctx, int act, char *out, int cap);

// ---- the legends -------------------------------------------------------------------------------------------------------------------------
// The footer of each screen, generated: "UP/DOWN select    RETURN start    ...". The key names come from the key map; the words from the table in host_core.cc.
enum HcFoot {
    HCF_MENU = 0, HCF_BROWSE,                  // HCF_BROWSE: a boot-menu file (the longest of the browser's)
    HCF_BR_MEDIA, HCF_BR_PLAIN, HCF_BR_FILE, HCF_BR_DIR, HCF_BR_PICK_COPY, HCF_BR_PICK_MOVE, HCF_BR_ASK, HCF_BR_BACKUP, HCF_BR_TXU, HCF_BR_INSPECT, HCF_BR_CFW,
    HCF_EDIT, HCF_DOWNLOAD, HCF_SET, HCF_CM_LIST, HCF_CM_ASK1, HCF_CM_ASK2, HCF_WM, HCF_CM_EMPTY, HCF_PM, HCF_CFG, HCF_BR_APP,
    HCF_MENU_PLAIN, HCF_BROWSE_PLAIN, HCF_CFG_PLAIN, HCF_EDIT_PLAIN, HCF_BR_TXP, HCF_CFG_PATCH, HCF_BR_ASK_REG, HCF_BR_PATCH, HCF_SET_ASK, HCF_SET_TAB, HCF_ET,          // T198 D9: the same without "configs", for a selected row that has none
    HCF_DL_NOU, HCF_DL_ASK, HCF_DL_HOME, HCF_DL_GATE, HCF_DL_BUSY, HCF_SET_REG, HCF_MENU_EMPTY, HCF_SET_ACT, HCF_SET_JOB, HCF_SET_WRITE, HCF_SET_ND, HCF_BR_NOMED,   // HCF_BR_NOMED: a root entry that is no medium to format (a network drive): the media foot without F; HCF_SET_ND: T352, F8 tab 5 (network drives); UX review 0.3.5 (T327 S7): F8 tab 3 on an action row (RETURN run) and while a flash job runs (<- stops); T328 D15, D16, D20-D22: F5 (HCF_DOWNLOAD names U, HCF_DL_NOU does not: D21), F8 tab 4 (D14, D16)
    HCF_BR_PICK_ROMS,          // T373: the folder pick of the ROM import
    HCF_CFG_TAKE,              // T382: the config overlay on "Take over settings from ..."
    HCF_BR_MARKS,              // T393: the browser with marked rows
    HCF_BR_U2A,                // T324 D16: a .u2a: start it or add it to the apps
    HCF_DL_BEFORE, HCF_DL_NOU_BEFORE,   // T412 D5: F5 on a core that has a version before: B in the place of V, with and without U
    HCF_APPS,                  // T324 D17: F6, the page Apps
    HCF_N
};
const char *hc_foot(int foot);                 // generated once, kept
// T296: `base` and the page keys of the context's list ("+/- page", or "PGDN/PGUP page" where the view takes + and - for itself), for a list longer than its window; `buf` holds it.
const char *hc_foot_page(char *buf, int cap, const char *base, int ctx);
const char *hc_foot_add(char *buf, int cap, const char *base, int ctx, int act, const char *word);   // T389 D9: base and one more "<key> <word>" (buf is not base)
// T348 D1: the screen's measure. hc_foot_page adds "SHIFT +/- 4 pages" when fit(base, with) says the longer text still fits the line(s) the base has; none set: the jump is not named.
void hc_foot_set_fit(bool (*fit)(const char *base, const char *with));
// T299 S19: the segment of the bar of context `ctx` that names `act` ("A auto", "UP/DOWN select"); false when no footer of that context names it.
bool hc_seg_text(int ctx, int act, char *out, int cap);
// The footer of a view of the navigation (the rail's order: V_MENU, V_BROWSE, V_DOWNLOAD, V_EDIT, V_SET as 0..4).
const char *hc_foot_of_view(int view);
// "F1" .. "F8": the navigation key of a view, from the key map.
const char *hc_nav_key(int view);
const char *hc_apps_key(void);                              // T324 D15: the key of the page Apps, which is no view


// ---- the boot menu: boot.cfg and the settings it holds --------------------------------------------------------------------------------------------
// The state of the boot menu lives here and nowhere else (T192.2 P1). The screen reads it through hc_cfg() (const) and changes it only through the commands
// below; each command is the old call path of hostui.cc (bootcfg_*, then the save), with the same result. Pure C++11: the file comes through HcPlatform.
struct HcStartHooks;
struct HcPlatform {
    int (*cfg_load)(char *buf, int cap);                 // Flash:/boot.cfg: its length; -1 when it is there or may be and cannot be read (the flash disk may not be mounted yet, a read failed); -2 when it is certainly not there (the flash disk is mounted and has no such file). Only -2 lets the host go on without it; defaults are never written over a boot.cfg that exists
    bool (*cfg_save)(const char *text, int n);
    void (*cfg_changed)(void);                           // the entries or the default are about to be saved: whatever the screen armed on a row does not hold any more
    StartFs *fs;                                         // the file system the entries are checked on (stat, open); the core never touches a file but through it
    void (*log)(const char *line);                       // the console line ("[host] ..."), one per call, no newline; null: none
    uint32_t (*now_ms)(void);
    bool (*start_file)(const char *cor_path, const char *text, int n);   // T223 D4: writes the hand-over file of a large core's start (startfile_path of cor_path); null: none
    int (*state_load)(char *buf, int cap);               // T290 D8: Flash:/trx/boot.state (the boot behaviour and the core started last, written only by the host): its length, -1 when there is none, -2 when it cannot be read now (it is not written over then); null: none
    bool (*state_save)(const char *text, int n);         // written only when its text differs from the last one read or written
    void (*record)(const char *line);                    // T297 M2: a line for the start log on the SD card (startlog.txt), without the "[host] " prefix; null: none
    void (*record_flush)(void);                          // T297 M2: writes the start log now (before the power cycle wipes the RAM copy); null: none
    // T304 D1-D4: the settings seesaw of the stock firmwares (cfgseesaw.h cs_board_switch), called once per start after the last point to stop and before anything is
    // handed over: gideon = the core is a stock firmware (a start that writes the store: a large .cor of origin foreign or backup, a .cfw/.ue2), defaults = D3; say/ctx:
    // the start's progress, for the one line the panel shows while the store is saved or written. false: *why, nothing is started. null: none
    bool (*seesaw)(const char *cor_path, bool gideon, bool defaults, int (*say)(int step, int pct, const char *msg, void *ctx), void *ctx, const char **why);
    // T347 D1: Flash:/trx/menu.cfg, the list of the menu (boot.cfg holds the settings only). list_load: its length, -1 when it cannot be read (it may be there: the flash disk is late, a read
    // failed), -2 when it is certainly not there (the flash disk is mounted and has no such file). list_save: makes the folder, writes the file and reads it back; true only when it holds the
    // text. Both null: the platform has no list file and boot.cfg holds the whole menu (the old format; benches that test the settings).
    int (*list_load)(char *buf, int cap);
    bool (*list_save)(const char *text, int n);
    // list_load returns the list that counts (menulist.h: menu.cfg when whole, else menu.new when whole, else what can be read); list_save replaces it safely (the new list is written and read
    // back before the old one goes). list_keep: the list as it is now is copied to menu.bak (true: done, or nothing there). Null: none.
    bool (*list_keep)(void);
    // T358 D13: writes the settings pointer (setloc.h SETLOC_POINTER) into the flash, read back by the platform: the answer to "two media have your serial number" (hc_pick_medium). Null: none.
    bool (*pointer_save)(const char *text, int n);
    // #541 (T148 D15): makes what is missing of the core folder of a .cor (the folder, roms/, saves/, configs/) before the core starts; false and the path that could not be made. Null: none.
    bool (*core_folder)(const char *cor_path, char *failed, int cap);
    // T360: puts right what a power cut left of a change of the core's settings file (cfgswap.h), before the core reads it; one look-up when nothing was cut. Null: none.
    void (*settle_cfg)(const char *cor_path);
    // T414 D3: before a core of ours starts, the ROMs it cannot start without are looked for in the folder set in F8 and copied to its folder (romimport.h ri_start: RI_GO, RI_STOPPED,
    // RI_FAILED with *why). h: the start's hooks; direct: no start panel. Null: none.
    int (*roms)(const char *cor_path, const HcStartHooks &h, bool direct, const char **why);
};
// The person answered the question "two media have the serial number of the settings" with answer idx (0 or 1): the pointer names the picked medium, written through the platform, taken at the next
// start. 1: done; 0: nothing to answer (no such question, answered already); -1: the pointer could not be saved.
int hc_pick_medium(int idx);
void hc_init(const HcPlatform *p);
void hc_ent_alloc_set(void *(*alloc)(size_t n, size_t each));   // the allocator of the entry table (calloc); for a test that makes it fail. The table made so far is freed.
StartFs *hc_fs(void);                                  // the file system the entries are checked on (null: none given)
uint32_t hc_now_ms(void);                              // the platform clock (0 when none is given)

enum HcResult { HCR_OK = 0, HCR_REFUSED, HCR_SAVE_FAILED };     // HCR_SAVE_FAILED: the change is made in memory, the boot menu could not be written

const BootCfg &hc_cfg(void);
bool hc_cfg_loaded(void);                                // boot.cfg (and the list, menu.cfg) was read
bool hc_cfg_edited(void);                                // the person changed the menu: a late boot.cfg must not overwrite it
void hc_cfg_clear(void);                                 // the start state: empty, not loaded
void hc_cfg_reset(const char *text);                     // the start state of a bench: empty, then `text` (null: nothing), loaded
bool hc_cfg_try_load(int *save = 0);                     // reads boot.cfg and menu.cfg; true when they were read (false, nothing changed, nothing written: a list that cannot be read yet, T347 D3, S6). `core=` lines of boot.cfg win over menu.cfg and move to it (written and read back first, then boot.cfg without them).
                                                         // The old `video=` moves to host.cfg once (then boot.cfg is written). *save = the result of those writes: HCR_OK / HCR_SAVE_FAILED, else HCR_REFUSED.
unsigned hc_cfg_saves(void);                              // how often the menu was written since the start: a caller that ran something compares before and after
int hc_entry_checked(int i, const char *hash, unsigned size, unsigned mtime);   // T372: what a full check of entry i found, kept in the list and not saved (the caller saves once, hc_cfg_save)
int hc_cfg_save(void);                                   // writes menu.cfg, then boot.cfg when it needs it (HCR_OK / HCR_SAVE_FAILED); marks the menu as edited by the person
int hc_cfg_save_all(void);                               // the list and the settings: a save that another job of the flash drive refused, made up for (#528)
bool hc_cfg_readback_ok(int i);                          // the list as the board holds it now (menu.cfg, or boot.cfg while the list is there) has as many entries as the menu and the same name at i

// T347 D5: a change of the ORDER is written when the keys have rested for HC_ORDER_REST_MS, when F7 is left, and before a core starts; add, remove, rename and the default are written at once (and take the order with them).
#define HC_ORDER_REST_MS 1000
int hc_entry_move(int i, int dir);                       // dir -1 up, +1 down; the default follows; in memory at once, written later (HCR_OK)
bool hc_order_pending(void);                             // a move that is not written yet
int hc_order_flush(void);                                // writes it now: HCR_OK / HCR_SAVE_FAILED (it stays pending); HCR_REFUSED when nothing was pending
int hc_order_tick(void);                                 // the loop's call: writes when the last move is HC_ORDER_REST_MS old; HCR_SAVE_FAILED once per failure (it is tried again every HC_ORDER_REST_MS), else HCR_REFUSED
int hc_entry_default(int i);
int hc_entry_defcfg(int i, const char *name);           // T198 D8: the entry's default config ("" = none); HCR_REFUSED for a name config_name_ok refuses
void hc_last_follow(const char *from, const char *to);  // T290 D8: the config recorded for the core started last follows a rename (to = the new name) or a delete (""); written only when it was `from`
void hc_start_safe_set(bool on);                            // T224 D2: the next hc_start_sequence hands over "safe graphics mode" (one-shot)
void hc_start_again_set(void);              // T366 D5: the next hc_start_sequence starts a core that asked for it (Restart Core, Load config): its start file says again=1. One-shot
void hc_start_defaults_set(bool on);                        // T304 D3: the next hc_start_sequence starts a stock firmware with its config store erased (one-shot)
const char *hc_start_config(void);                      // T271: the config the next hc_start_sequence will hand over ("@<file>" = a patch)
void hc_start_config_set(const char *name);             // T198: the config the next hc_start_sequence hands over (one-shot, "" = plain)
int hc_entry_remove(int i);
int hc_entry_rename(int i, const char *name);            // HCR_REFUSED: the name cannot be used (nothing changed)
int hc_entry_add(const char *name, const char *path, const char *hash, unsigned size, unsigned mtime, unsigned hdr,
                 const char *old_name = nullptr);    // HCR_REFUSED: full, or a bad name. T254 D7: the entry of `path`, if it is named `old_name`, takes `name`
int hc_entry_migrate(int i, StartFs &fs);                // size, mtime (and for a .cfw/.ue2 the bitstream's SHA-256) of an old entry stored once (HCR_REFUSED: nothing stored); the host's own rewrite, not an edit by the person
int hc_boot_set(int boot);                               // T290 D8: boot behaviour BOOT_AUTO / BOOT_LAST / BOOT_MENU, written to boot.cfg (HCR_REFUSED for another value)
int hc_boot_cycle(int dir);                              // the next (+1) or the previous (-1) behaviour

// ---- the settings that live in modules ----------------------------------------------------------------------------------------------------------
// The picture (hostvideo.cc), the flash lock (flashlock.cc) and the FTP switch (ftpstate.h): their state is the modules'; the screen changes it here only.
bool hc_picture_set(int hdmi, char *why, int why_n);     // a change by the person: false and `why` when the screen does not name it
void hc_picture_init(const HostVideoIo *io);             // probes the host once (the bench brings its own hooks)
bool hc_picture_load_default(int boot_sys, int boot_hdmi);   // the stored choice (host.cfg); boot.cfg's old `video=` moves over once (true when it moved)
void hc_picture_start(bool use_saved, int *sys, int *hdmi);   // the start sequence of the picture: reads the screen, picks the default, applies it
HvEvent hc_picture_tick(void);                           // the loop's side of the picture: the hot-plug follow and the revert timer
int hc_picture_sys(void);                                // what the picture is set to now: the mirror the screen and the rows read (hc_picture_start and hc_picture_sync set it)
int hc_picture_hdmi(void);
void hc_picture_sync(void);                              // the mirror follows hostvideo's state
void hc_picture_mirror_test(int sys, int hdmi);          // the bench's way to a state
bool hc_picture_keep(void);                              // any input during the question: keeps the mode and stores it; false when there was no question
void hc_protect_set(bool on);
void hc_ftp_set(bool on);
void hc_avcol_set(int col);                              // T259 D32: the A/V colour system (0 Auto, 1 NTSC, 2 PAL) stored as the fourth field of boot.cfg `video=` and written to the host at once
void hc_av_set(int mode);                                // T265 P4, T259 P5: the A/V port (0 off, 1 RGB, 2 S-Video) stored in boot.cfg `video=` and written to the host at once


// ---- the start sequence (T192.2 P3, D13) ---------------------------------------------------------------------------------------------------------
// ONE sequence starts a firmware (a .cfw or a large .cor), for the menu (RETURN, S, the old web page) and for the direct boot. The order is what the
// screen's start and the direct start did, kept:
//   stage -> [menu: the last steps] -> the check -> [menu: a pause, the last key check] -> lock the flash -> jump
// T284: every core is large; a partial core of 0.3.x is refused with the S3 message. A start while one runs is refused.
enum HcStartMode { HC_START_MENU = 0, HC_START_DIRECT };
struct HcStartEntry {
    const char *path;
    bool full;                      // a .cfw or a large .cor: the full-firmware way, with the flash lock
    const BootEntry *trusted;       // a core: the boot.cfg entry whose stored check stands in for hashing the parts (null: hash everything)
    bool verify;                    // a firmware started once (not from the menu): never hashed, so a copy to the flash is checked against its manifest SHA-256 (T297 D14)
    const char *config;             // T198: a core started with this config (""/null = plain start); handed over in the hand-over page
};
struct HcStartHooks {
    core_progress_t progress;                   // stage and swap report here; non-zero asks to abort. The menu paints the steps and polls RUN/STOP, a direct start samples the held keys
    bool (*abort_key)(void *ctx);               // the last key check of the menu, after the pause
    void (*pause_ms)(void *ctx, int ms);        // the menu waits 200 ms before it (the screen shows the last step)
    void (*settle)(void *ctx);                  // the menu draws the last steps once
    void (*lap)(void *ctx, const char *what);   // null `what`: start the stopwatch; else log "<what> in N ms"
    void (*before_jump)(void *ctx, bool full);  // a direct start puts its overlay text away
    void *ctx;
    void (*cfg_failed)(void *ctx);              // the moved order could not be written before the start: the screen says so, the start goes on (null: none)
};
struct HcStartOutcome {
    bool staged;                    // the file was read and accepted (a failure after it is not the entry's fault)
};
#define HC_START_BUSY "another start is under way"
// Returns only when nothing was started: the reason (CORE_ABORTED, the module's words), or null with no word. A start jumps and does not return.
const char *hc_start_sequence(const HcStartEntry &e, int mode, const HcStartHooks &h, HcStartOutcome *out);
bool hc_start_running(void);
// T152 D4/D6: before the handover to a firmware the flash is protected, read back, and the start is refused when it did not take (off sets nothing).
bool hc_lock_flash(const char **why);


// ---- the state of the boot menu's entries ----------------------------------------------------------------------------------------------------------
// What is read per entry, and when (T101 S10). Not at the start: the menu comes up from boot.cfg alone and an entry is read afterwards, one unit per pass of
// the loop (hc_lazy_step). The state is the core's; the icon (a picture) is the screen's cache: the core says when the icon of an entry is due.
enum EState { ES_UNKNOWN, ES_OK, ES_CHANGED, ES_MISSING, ES_BAD, ES_PARTIAL, ES_FWBAD };
EState hc_est(int i);
int hc_ewhy(int i);                                       // T53 S9: cfw_result_t of an ES_FWBAD entry (CFW_OK for any other state)
const CorInfo &hc_einfo(int i);
bool hc_efull(int i);                                    // T115: the entry is a .cfw full firmware or a large .cor (T284: a 0.3.x partial is ES_PARTIAL)
bool hc_ecfg_ok(int i);                                  // T223 D4: the entry takes configs and the rescue start (all but a .cfw/.ue2); T271: a .cfw/.ue2 that a registered patch fits takes the overlay too
// T271 D7: the SHA-256 (64 lower-case hex) of the whole .bit file the host picks for this FPGA, which a .txp's `bits` names. hc_ebitsha: the entry's, from what it stored when
// it was added (a large .cor: its manifest), "" while the entry is not read, changed or has none yet. hc_bitsha_file reads it from the file (a .cfw/.ue2 is hashed: seconds);
// hc_bitsha_now uses the stored one while the file is still the entry's, else hc_bitsha_file. False: the file cannot be read.
const char *hc_ebitsha(int i);
bool hc_bitsha_file(const char *path, char out[65]);
bool hc_bitsha_now(const char *path, char out[65]);
// T297 D14: the entry's stored check stands (the file is the one that was hashed when it was added: size, mtime and header unchanged); a start then hashes nothing.
// False for a null entry, an entry an installer wrote without a check, a changed or missing file: a copy to the flash is checked against the manifest.
bool hc_entry_hashed(const BootEntry *e);
void hc_entry_origin(int i, int origin);                 // a large .cor's icon record names who made it (read with the icon)
bool hc_startable(int i);                                // an entry the lazy reader has not reached yet starts too: the start verifies and refuses by itself
int hc_in_menu(const char *path);                        // the index of the entry with that path, -1
bool hc_is_full(const char *path);                       // a .cfw, or a .cor that is a LARGE core (the full-firmware way)
bool hc_probe_unread(void);                              // the last hc_probe_state found the file and could not read it: at power-on the card may still be coming up
void hc_probe_state(int i);                              // (a) size and mtime of the directory entry, (b) the package header: the state. No part is hashed, no medium is listed.
void hc_lazy_reset(void);                                // every entry is unknown again (a move, a removal, a late boot.cfg)
void hc_lazy_mark(int i);                                // entry i is read again, its old state stays until the new one is in
void hc_lazy_window(int first, int n, bool page = false);                   // T223 D2: the rows the reader may read besides the default and the selection (default: all)
int hc_lazy_next(int sel_hint);                          // the entry the reader would take next (the default first, then `sel_hint`), -1
struct MrRec;                                            // menurows.h (T229)
enum { HCL_STATE = 1, HCL_ICON, HCL_MIGRATE, HCL_VERIFY };
struct HcLazy {
    int index;
    int unit;                                            // HCL_STATE: the state of `index` was read; HCL_ICON: its icon is due, the screen loads it and calls hc_lazy_icon_done;
                                                         // HCL_MIGRATE: an old entry was checked in full once (save: HCR_OK / HCR_SAVE_FAILED, HCR_REFUSED: nothing stored)
    bool icon_next;                                      // HCL_STATE: the icon is due next
    int save;
    bool changed;                                        // HCL_VERIFY (T229): the cached row is not what the file is any more; its state and icon units follow
};
// T229: the settled row as a record (false: not settled), and a record taken back for the entry it was made for (false: another path or boot.cfg line).
// The entry then shows the record's state and waits for HCL_VERIFY (one stat), which says whether it is read again.
bool hc_row_export(int i, MrRec *r);
bool hc_row_import(int i, const MrRec &r);
bool hc_lazy_step(bool quiet, int sel_hint, HcLazy *out);   // one unit, or (last, when quiet) one migration; false when there is nothing to do
void hc_lazy_icon_done(int i);

#endif
