// What a key or an intent does on the host's screen, as the core runs it (T192.2 P1/P2, T192 D23): one input (a key of the board, a `key` intent of the service, a declared
// action as an intent) is resolved by the key map (host_core.cc) to an intent of the context the screen is in and acted on HERE: the cursor and the pages (host_core_nav),
// the boot menu (hc_entry_*), the settings, the arm of a destructive row action, the browser's pick, delete and add, the questions. What only the screen can do (draw a view,
// run a flow's pages, put a picture mode up, start a core with its progress page) comes through the environment. No LVGL, no FreeRTOS, no key wait.
#ifndef HOST_HOSTCORE_UI_H
#define HOST_HOSTCORE_UI_H

#include "picmodes.h"
#include <stdint.h>
#include "host_core.h"
#include "host_core_nav.h"
#include "host_core_cm.h"
#include "host_core_rows.h"
#include "host_core_flow_fileops.h"
#include "host_core_flow_wifi.h"
#include "hostmodel.h"
#include "host_core_job.h"
#include "lineedit.h"

enum HcUiFlow { HUF_RENAME = 1, HUF_CONVERT, HUF_RESTORE, HUF_UPDATE, HUF_FORMAT, HUF_INSPECT, HUF_CFGRENAME, HUF_CHECKALL, HUF_ROMS, HUF_MCMOVE, HUF_TAKE, HUF_FILES, HUF_INSTALL };      // the flows whose pages the screen runs (arg: the path, the medium's name, the entry's index)
enum HcUiColors { HUC_REPORT = 1, HUC_SINGLE, HUC_MULTI };                                              // the colour test's buffer actions

struct HcUiEnv {
    void *ctx;
    void (*redraw)(void *ctx);                                               // the view is to be built again (the screen's render flag)
    void (*show)(void *ctx, int view);                                       // the view is up: its widgets are shown (show_view)
    void (*note_out)(void *ctx, const char *text, int tone, bool net);       // a note was set: the console line and the service (net: the WiFi pages' note)
    void (*lazy_reset)(void *ctx);                                           // every entry is read again (icons too)
    void (*swapped)(void *ctx, int i, int j);                                // entries i and j changed places (hc_entry_move did the core's part): the screen's icons too
    void (*lazy_mark)(void *ctx, int i);                                     // entry i is read again
    void (*picture_event)(void *ctx, int ev);                                // HvEvent: the picture changed by itself or by a key (reverted, followed): sync, box, note
    void (*pq_hide)(void *ctx);                                              // the picture question's box goes
    bool (*picture_set)(void *ctx, int hdmi, const char *how);               // a picture mode is put up and stored; false: the note says why not
    void (*start_any)(void *ctx, const char *path, const char *title, const BootEntry *trusted, bool ask);
    void (*flow)(void *ctx, int kind, const char *arg, int index);          // HUF_*: the screen runs the flow's pages
    void (*colors)(void *ctx, int what);                                     // HUC_*
    bool (*busy)(void *ctx);                                                 // a format page is open or a format runs: nothing else starts
    bool (*report)(void *ctx, char *name, int ncap, char *why, int wcap);    // writes the bug report; true: written, name = its file
    void (*report_dir)(void *ctx, char *out, int cap);
    void (*ask)(void *ctx, const char *text, int yes_key, int no_key);       // the service's question (null text: gone)
    void (*history)(void *ctx, const char *value);                           // a typed value for the service's history
    bool (*key)(void *ctx, int k);                                           // the board's key path: queue a key
    const char *(*footer)(void *ctx);                                        // what the footer line says now (null: no screen is up)
    void (*job)(void *ctx, HcJob *j);                                        // a job the core made (the WiFi page's modals): the screen steps it and deletes it
    void (*web_result)(void *ctx, const char *text);                         // what the old web page shows about its last command
    const HcFoEnv *fo;
    const HcCmEnv *cm;
    const HcWifiEnv *wifi;
    const HcWifiEnv *eth;                                                    // T328 D13: the same rows on the Ethernet store (HcWifiEnv::cfg_get / cfg_set)
    bool (*power)(void *ctx, bool off, const char **why);                   // T305: the ESP32 control module switches the board off (off) or off and on; true: the request was sent, else *why says why
    bool (*format_flash)(void *ctx, const char **why);                      // T327 D10: the flash drive /Flash is formatted; true: done, else *why says why
    void (*open_file)(void *ctx, const char *path);                          // T324 D11: RETURN on a file: the applications' actions (hostapps_browse)
};
void hc_ui_init(const HcUiEnv *e);
const HcUiEnv &hc_ui_env(void);

// ---- rename an entry (T139 D3) as a job ------------------------------------------------------------------------------------------------------------------
// The modal "Rename menu entry": the entry's path under the title, the typed name with its cursor, a message line. The screen draws the page (and tells the service); the job
// reads the keys, edits, and at RETURN saves the name into the boot menu and reads it back (a note says how it went).
struct HcRenamePage {
    char head[24];                                // the title: "Rename menu entry" / "Rename config"
    char sub[112];                                // the entry's path
    char typed[LE_MAX + 1];
    int cur;                                      // the cursor's place in `typed`
    char msg[64];
};
struct HcRenameEnv {
    void (*draw)(void *ctx, const HcRenamePage &p, bool first);     // draws the page (first: it opens) and tells the service
    void (*end)(void *ctx);                                         // the page is gone
    void (*history)(void *ctx, const char *text);                   // a saved name for the service's history
    void *ctx;
};
HcJob *hc_rename_job(const HcFlowEnv &flow, const HcRenameEnv &re, int entry);

// The argument of the old web page's picture command (web.video): set just before the intent is queued.
void hc_ui_web_arg(int a);
void hc_ui_web_config_none(const char *path);               // T360: the web start of the entry at `path` takes no config at all, not even its auto config (once; nothing is written)
// T360 D13: the page's rename of a file (kind 0, path = the file) and new folder (kind 1, path = the folder it goes into) open the board's own text entry, the one F7's rename uses. `commit`
// takes what was typed (0 done, else a status and a sentence for the entry's message line); the entry stays open on a refusal.
void hc_ui_set_web_name(int (*commit)(int kind, const char *path, const char *name, const char **why));
void hc_ui_web_name(int kind, const char *path);
void hc_ui_set_pin(bool (*store)(const char *pin));      // T360 D21: what F8 > Web PIN calls with four digits; false: not stored, the old PIN stays
void hc_ui_set_key(bool (*make)(void));                  // T360 D17: what F8 > Access key calls after its question: makes and stores a new key; false: not stored, the old one stays
void hc_ui_web_add_progress(void (*cb)(uint32_t done, uint32_t total, void *ctx), void *ctx);   // T360: the hash of the added core in slices
bool hc_ui_web_add(const char *path, char *msg, int cap);   // T360: the page adds the file at `path` to the boot menu as F3's A does; false with the sentence in msg
void hc_ui_web_config(const char *path, const char *name);   // T198 S13: the config a web start hands the entry at `path` (consumed by HCA_WEB_START, "" = the entry's auto config)
bool hc_ui_remote_ask(void);                      // true while a remote client's command (web.start) runs: the question it raises times out (D19a)

// T192.4: the search overlay (C= SPACE; find.h). The screen draws hc_find_state() when hc_find_rev() moved; every key is the overlay's while it is open (context HCX_FIND).
struct FindState;
bool hc_find_open(void);
void hc_find_close(void);                         // a picture question comes up over the page: its card is resident and lies under the overlay's box, so the overlay goes
const FindState &hc_find_state(void);
uint32_t hc_find_rev(void);

// What one input leaves for the screen to do.
struct HcUiResult {
    bool redraw;                                  // the view is to be built again
    bool selmove;                                 // only the selection moved: sel0 / bsel0 are the rows to restyle
    int sel0, bsel0;
    bool done;                                    // T299 P7: the intent changed something and its note is no warning or failure (a refused intent: false)
};
// One input: a key (the board's, or a `key` intent's) or an intent (HC_ACT_KEY, from a declared action).
void hc_ui_input(int k, HcUiResult *r);
void hc_ui_set_tab_enter(void);                    // T327 S7, T328 D14: the tab of F8 that is up reads what it shows (tab 3 the drive, tab 4 the sources)
void hc_ui_set_tab(int tab);                        // T328 D4: F8's tab changes, the one path for every caller; the tab that comes up reads (at once, or when F8 opens)
bool hc_ui_pin_store(const char *pin, char *msg, int n);     // T389: F8 > Web PIN after the typing; msg names no PIN
void hc_ui_rows_changed(void);                     // a row of F8 came or went: the selection stays on a row
void hc_ui_reg_add_open(int open_key);             // T328 D14: the entry field for a registry's URL (A on tab 4)
void hc_ui_list_changed(void);                    // the entries' names, order or configs changed (a save of the list, an op of the web page): the fingerprint moves, so the web page's snapshot is made again
unsigned hc_ui_fingerprint(void);                 // what a key may change; a key that leaves it as it was does not rebuild the view (the service's snapshot follows it too)
int hc_ui_ctx(void);                              // the context the key map is read in now
int hc_ui_view_ctx(void);                         // T299: the context of the view under the wizard (a coach step resolves a key there)
bool hc_ui_wiz_go(void *ctx, const char *name);   // T299 P6: brings up the view a coach step names (HcWizEnv::go)
void hc_ui_changed(void);                         // something changed that the fingerprint does not see (a note, a save, a start)
void hc_ui_go(int view);                          // the view changes (a pending question ends with it) and is shown

// The pieces the screen's own flows and callbacks use.
void hc_ui_cfgov_draw(bool fresh);                // the config overlay's panel (T198)
struct HcUiStart {                                 // T389: a start of an entry (entry >= 0) or of a file
    int entry;
    char path[200], title[96], config[CONFIG_NAME_MAX + 8];      // config: a name, "@<file>" for a patch, "" none
    bool safe, defaults;
};
void hc_ui_start_run(const HcUiStart &s);          // starts it now (start_any asks what it has to ask); returns when the start was refused
bool hc_ui_start_later(const HcUiStart &s);        // the same with the next key of the queue, so a call gets its reply first; false: the queue is full
bool hc_ui_entry_move_to(int at, int to);          // entry `at` goes to place `to`, the cursor with it
bool hc_ui_report_write(char *msg, int cap);       // F8 > Bug report: true with the file in msg, else why not
void hc_ui_note(const char *text, int tone);      // the feedback line (and its console line and the service's note)
void hc_ui_net_note(const char *text, int tone);  // the WiFi pages' note
void hc_ui_cfg_after(int r);                      // what a command that wrote the boot menu left: the note when it could not be written
void hc_ui_refuse(int cor_res, const CorInfo &ci);
void hc_ui_refuse_full(int cfw_res);
void hc_ui_pick_end(void);                        // the browser comes back from the target pick
void hc_ui_pick_confirm(void);                    // RETURN in the target pick
void hc_ui_inspect_pick_start(void);
void hc_ui_cores_reopen(void);
void hc_ui_mc_pick_start(void);                    // T358 D9 (#423)                    // T373: F8, Cores and ROMs, read again (after an import, or when the folder pick was cancelled)
const PicPage &hc_ui_pm(void);             // T187 D5: the Picture page's rows and cursor (hc_nav().pm_mode)
void hc_ui_pm_refresh(bool keep);                 // the rows are read again (a change, a hot-plug); keep: the cursor keeps its mode
void hc_ui_pm_open(void);                         // the Picture page opens over the settings rows (F8 > Picture, RETURN)
void hc_ui_pm_key(int act);
enum HcPowerAsk { HCPW_CYCLE = 1, HCPW_OFF, HCPW_FORMAT, HCPW_COMPACT, HCPW_DELCOPY };      // HcNav::pw_ask
void hc_ui_power_run(int q);                     // the yes to that question: does it, and the note says how it went
void hc_ui_power_ask_end(void);                  // T305: the question of Power cycle / Power off ends unanswered (nothing runs)
bool hc_ui_picture_step(void);                    // V: opens the Picture page
bool hc_ui_stepped_to(int hdmi);
void hc_ui_settings_change(int kind, int dir);    // dir: -1 LEFT, +1 RIGHT / RETURN
void hc_ui_wifi_key(int act, int rawk);           // the WiFi page's keys
void hc_ui_eth_key(int act, int rawk);            // T328 D13: the Ethernet page's keys
const char *hc_ui_wifi_forget_arm(void);          // the first F: arms and says so, or the reason it cannot (null: armed)
void hc_ui_entry_remove_arm(int row);
void hc_ui_entry_remove_run(int row);
int hc_ui_delete_check(char *path, int pcap, const char **warn);    // 0 go on, 1 nothing to do, 2 refused (`*warn` is the note)
void hc_ui_delete_arm(const char *path);
void hc_ui_delete_run(const char *path);

#endif
