// What a key or an intent does on the host's screen (host_core_ui.h): the code of hostui.cc's on_key and of the functions it called, moved with its conditions, texts and order
// unchanged. The screen's own work (drawing, the flows' pages, the picture mode, the start page) comes through HcUiEnv.
#include "host_core_ui.h"
#include "host_core_setov.h"
#include "host_core_webcfg.h"
#include "host_core_wiz.h"
#include "setloc.h"
#include "uic.h"
#include "tour.h"
#include "host_core_nav_rw.h"
#include "hostvideo.h"
#include "flashlock.h"
#include "ftpstate.h"
#include "ntpstate.h"
#include "discover.h"
#include "cfw.h"
#include "txu.h"
#include "host_core_flow.h"
#include "cor.h"
#include "keyboard.h"
#include "listwin.h"
#include "find.h"
#include "hostdecl.h"
#include "host_core_model.h"
#include "host_core_cfgov.h"
#include "host_core_txp.h"
#include "romimport.h"
#include <stdio.h>
#include <string.h>
#include "hostsetup.h"
#include "ledshare.h"
#include "host_core_dl.h"
#include "fmtconfirm.h"
#include "host_core_fh.h"
#include "host_core_flow_wifi.h"
#include "regclient.h"
#include "hostops.h"

// A key whose operation makes the note itself. When the operation refuses before it made one, its sentence is the note: no key ends without a word.
static void refused(int code, const char *was, const char *m)
{
    if (code != OPE_OK && m[0] && !strcmp(was, hc_nav().note)) {
        hc_ui_note(m, HCT_WARN);
    }
}
static void key_op(const char *op, const char *a, const char *b = 0, const char *c = 0, const char *d = 0)
{
    char m[200], was[HC_NOTE_MAX];
    snprintf(was, sizeof(was), "%s", hc_nav().note);
    refused(hostops_board(op, m, sizeof(m), a, b, c, d), was, m);
}

namespace {

HcUiEnv g_env;
bool g_changed;

bool env_busy(void) { return g_env.busy && g_env.busy(g_env.ctx); }

const BootCfg &cfg(void) { return hc_cfg(); }

}  // namespace

void hc_ui_init(const HcUiEnv *e)
{
    g_env = *e;
}

void hc_ui_changed(void) { g_changed = true; }
static bool g_remote_ask;
// T327 Q7 review: the question of Format / Compact / Delete the core copy takes a board RETURN only as a new press, by the rule of fmtconfirm.h (T111): not within
// FMTC_MIN_GAP_MS of the question opening (the first repeat of a held key comes 250-660 ms after the press), and not within FMTC_REPEAT_MS of the previous RETURN,
// which counts as the previous one even when it was ignored (a held key repeats faster than that, so holding RETURN never answers). The host has no flag for a repeat.
static uint32_t g_ask_t;                      // when the question opened (hc_now_ms)
static uint32_t g_ask_ret;                    // the last board RETURN while it is open (the one that opened it first)
static bool (*g_key_new)(void);                       // T360 D17: makes a new access key (hostui.cc sets it); null: no service
void hc_ui_set_key(bool (*make)(void)) { g_key_new = make; }
static bool (*g_pin_set)(const char *pin);
void hc_ui_set_pin(bool (*store)(const char *pin)) { g_pin_set = store; }
bool hc_ui_pin_store(const char *pin, char *msg, int n)
{
    const bool valid = uic_pin_valid(pin), ok = valid && g_pin_set && g_pin_set(pin);
    snprintf(msg, (size_t)n, "%s", ok ? "Web PIN stored." : valid ? "PIN not stored (is the card or stick out?). Nothing was changed." : "A PIN is four digits. Nothing was changed.");
    return ok;
}
static void pin_typed(void *, const char *text)          // the notes name no PIN: a note goes into the snapshot and the start log
{
    char m[120];
    const int r = hostops_board("access.pin", m, sizeof(m), text);
    hc_ui_note(m, r == OPE_OK ? HCT_OK : r == OPE_ARG ? HCT_WARN : HCT_BAD);
}
static char g_web_name_path[220];
void hc_ui_web_name(int kind, const char *path)
{
    snprintf(g_web_name_path, sizeof(g_web_name_path), "%s", path);
    if (g_env.flow) {
        g_env.flow(g_env.ctx, HUF_CFGRENAME, "", kind == 0 ? -3 : kind == 1 ? -4 : kind == 2 ? -5 : -6);   // the rename job's four more cases: a file (-3), a folder to make (-4), a config to make under the open overlay (-5), the text of a setting in the settings overlay (-6; `path` is its present text)
    }
}

// The name typed for the cases -3 to -6: the operation every client calls (T389 D9). False: refused, `why` says it and the entry stays.
static bool name_commit(int idx, const char *name, char *why, int n)
{
    why[0] = 0;
    if (idx == -6) {
        const char *w = "";
        const int st = hc_setov_text_commit(name, &w);       // config.set, as the overlay's other rows
        snprintf(why, (size_t)n, "%s", w);
        return st == 0;
    }
    if (idx == -5) {
        const HcCfgOv &o = hc_cfgov();
        const int r = o.entry >= 0 ? hostops_board_entry("config.create", o.entry, why, n, name, "") : hostops_board("config.create", why, n, o.path, name, "");
        if (r == OPE_OK) {
            hc_cfgov_created(name);
        }
        return r == OPE_OK;
    }
    char full[520];
    snprintf(full, sizeof(full), "%s/%s", g_web_name_path, name);
    const int r = idx == -3 ? hostops_board("files.rename", why, n, g_web_name_path, name) : hostops_board("files.mkdir", why, n, full);
    if (r != OPE_OK) {
        return false;
    }
    hc_browse_load();                                        // the folder as it is now, the cursor on the new name
    for (int i = 0; i < hc_nav().bn; i++) {
        if (!strcmp(hc_nav().bl[i].name, name)) {
            hc_nav_set_bsel(i);
            break;
        }
    }
    return true;
}
bool hc_ui_remote_ask(void) { return g_remote_ask; }
const HcUiEnv &hc_ui_env(void) { return g_env; }

// ---- notes -----------------------------------------------------------------------------------------------------------------------------------
void hc_ui_note(const char *text, int tone)
{
    g_changed = true;
    hc_note_set(text, tone);
    if (g_env.note_out) {
        g_env.note_out(g_env.ctx, hc_nav().note, tone, false);
    }
}

void hc_ui_net_note(const char *text, int tone)
{
    hc_nnote_set(text, tone);
    if (g_env.note_out) {
        g_env.note_out(g_env.ctx, hc_nav().nnote, tone, true);
    }
}

void hc_ui_cfg_after(int r)
{
    g_changed = true;
    if (r == HCR_SAVE_FAILED) {
        char b[96];
        hc_ui_note(hc_save_failed_text(b, sizeof(b), "cannot save the boot menu"), HCT_BAD);
    }
}

// One step of an entry in the order: the cursor goes with it.
static void move_step(int i, int dir)
{
    const int r = hc_entry_move(i, dir);
    hc_nav_sel_step(dir);
    hc_ui_cfg_after(r);
    if (g_env.swapped) {
        g_env.swapped(g_env.ctx, i, i + dir);
    }
}

bool hc_ui_entry_move_to(int at, int to)
{
    if (to < 0 || to >= cfg().n || at < 0 || at >= cfg().n) {
        return false;
    }
    hc_nav_set_sel(at);                                  // move_step takes the cursor along
    for (const int dir = to > at ? 1 : -1; at != to; at += dir) {
        move_step(at, dir);
    }
    return true;
}

void hc_ui_refuse(int cor_res, const CorInfo &ci)
{
    char t[160];
    int tone;
    hc_fo_refuse((cor_result_t)cor_res, ci, t, sizeof(t), &tone);
    hc_ui_note(t, tone);
}

void hc_ui_refuse_full(int cfw_res)
{
    char t[160];
    int tone;
    hc_fo_refuse_full((cfw_result_t)cfw_res, t, sizeof(t), &tone);
    hc_ui_note(t, tone);
}

// ---- the view -------------------------------------------------------------------------------------------------------------------------------
static int g_apps_from = HCV_MENU;        // T324 D17: the view the page Apps was opened over
void hc_ui_apps_back(void)
{
    if (hc_nav().view == HCV_APPS) {
        hc_ui_go(g_apps_from == HCV_APPS || g_apps_from == HCV_COLORS ? HCV_MENU : g_apps_from);
        g_changed = true;
    }
}

void hc_ui_go(int view)
{
    if (hc_cfgov_is_open()) {
        hc_cfgov_close();
        if (g_env.wifi && g_env.wifi->pick_end) {
            g_env.wifi->pick_end(g_env.wifi->ctx);
        }
    }
    hc_fo_replace_drop();                     // T139: a pending question ends with the view
    const int from = hc_nav().view;
    if (from == HCV_DOWNLOAD && view != HCV_DOWNLOAD && hc_dl_reading()) {
        return;                               // D10: the read task is inside the registry client; nothing leaves F5 until it has ended
    }
    if (from == HCV_DOWNLOAD && view != HCV_DOWNLOAD) {
        hc_dl_leave();                        // T239.4.2 D9: the registry client is given back when F5 is left
    }
    hc_nav_go(view);
    if (view == HCV_SET && from != HCV_SET) {
        hc_ui_set_tab_enter();                // the tab F8 reopens on reads what it shows (tab 3 the drive, tab 4 the sources)
    }
    if (g_env.show) {
        g_env.show(g_env.ctx, view);
    }
    if (view == HCV_DOWNLOAD && from != HCV_DOWNLOAD) {
        hc_dl_enter();                        // T328 D20, T239.4.2: the gate and the index of every source, after the page says it reads them
    }
}

// T328 D4: F8's tab changes. Every path that picks a tab comes here (the digits, nav.net, a coach step, the model's focus and step): the tab that comes up
// reads what it shows (hc_ui_set_tab_enter), at once while F8 is up, else when hc_ui_go opens F8 on it. Picking the tab that is up reads nothing.
void hc_ui_set_tab(int tab)
{
    const int t0 = hc_nav().stab;
    hc_nav_set_tab(tab);
    if (hc_nav().stab != t0 && hc_nav().view == HCV_SET) {
        hc_ui_set_tab_enter();
    }
}

// T327 S7, T328 D14: a tab of F8 is opened: tab 3 reads the drive again, tab 4 the list of sources
void hc_ui_set_tab_enter(void)
{
    if (hc_nav().stab == 2) {
        hc_fh_invalidate();
        if (hc_fh_note()[0]) {
            hc_ui_note(hc_fh_note(), HCT_WARN);      // T327 D6: the core larger than the setting, named in a note that says to raise the value
        }
    } else if (hc_nav().stab == 3) {
        hc_reg_refresh();
    } else if (hc_nav().stab == 4) {
        hc_nd_refresh();                             // T352: the drives and how they stand now
    }
}

static bool g_wiz_pass;                       // T299: a coach step hands a key to the view: the view's context answers

int hc_ui_ctx(void)
{
    if (hv_state()->pending) {
        return HCX_PICTURE;                   // the picture question first: a picture changed while the overlay is open is kept or reverted by a key, and reverts by itself otherwise
    }
    if (hc_find_open()) {
        return HCX_FIND;                      // T192.4: the overlay owns every key
    }
    if (hc_wiz_is_open() && !g_wiz_pass) {
        return HCX_WIZARD;                    // T294: the setup wizard owns every key (T299: a coach step hands some to the view)
    }
    return hc_ui_view_ctx();
}

bool hc_ui_plain(void)
{
    const int c = hc_ui_ctx();             // not the view's alone: the picture question and the find overlay lie over it
    return !hc_wiz_is_open() && (c == HCX_MENU || c == HCX_BROWSE || c == HCX_DOWNLOAD || c == HCX_EDIT || c == HCX_SET || c == HCX_COLORS || c == HCX_APPS);
}

int hc_ui_view_ctx(void)
{
    const HcNav &v = hc_nav();
    if (hc_cfgov_is_open()) {
        return HCX_CFG;
    }
    if (v.view == HCV_SET && v.pm_mode) {
        return HCX_PICMODES;
    }
    switch (v.view) {
    case HCV_MENU: return HCX_MENU;
    case HCV_BROWSE: return hc_fo_replace_pending() ? (hc_fo_replace_is_reg() ? HCX_BROWSE_ASK_REG : HCX_BROWSE_ASK) : v.br_mode == HCB_INSPECT ? HCX_BROWSE_INSPECT : v.br_mode == HCB_PICK ? HCX_BROWSE_PICK : HCX_BROWSE;
    case HCV_EDIT: return HCX_EDIT;
    case HCV_SET: return v.pw_ask ? HCX_SET_ASK : v.cm_mode == HCM_ASK1 ? HCX_CORES_ASK1 : v.cm_mode == HCM_ASK2 ? HCX_CORES_ASK2 : v.cm_mode != HCM_OFF ? HCX_CORES : v.wm_mode ? HCX_WIFI : v.em_mode ? HCX_ETH : HCX_SET;
    case HCV_DOWNLOAD: return hc_dl_ctx();
    case HCV_COLORS: return HCX_COLORS;
    case HCV_APPS: return HCX_APPS;
    }
    return HCX_MENU;
}

// What a key may change; a key that leaves it as it was does not rebuild the view.
static unsigned g_list_rev;
void hc_ui_list_changed(void) { g_list_rev++; }

unsigned hc_ui_fingerprint(void)
{
    const HcNav &v = hc_nav();
    unsigned est = 0;
    for (int i = 0; i < cfg().n; i++) {                       // the badges: a check that ends in the background changes the web page's list too
        est = est * 33 + (unsigned)hc_est(i) + 1;
    }
    return g_list_rev * 7207 + est * 8191 + (unsigned)v.view * 7 + (unsigned)v.sel * 131 + (unsigned)v.bsel * 17 + (unsigned)cfg().n * 977 + (unsigned)(cfg().def + 1) * 31 +
           (unsigned)cfg().boot * 3571 + (unsigned)v.bn * 53 + (unsigned)strlen(v.bpath) * 11 + (unsigned)v.note[0] + (unsigned)v.cpat +
           (unsigned)(hc_arm_row() + 1) * 19 + (unsigned)v.br_mode * 23 + (unsigned)hc_fo_replace_pending() * 29 + (unsigned)v.ssel * 41 +
           (unsigned)hc_wiz_rev() * 89 + (unsigned)hc_cfgov_is_open() * 43 + (unsigned)hc_cfgov().cur * 47 + (unsigned)hc_cfgov().ask * 59 + (unsigned)hc_cfgov().l.n * 61 + (unsigned)strlen(hc_cfgov().msg) * 67 + (unsigned)v.pm_mode * 71 + (unsigned)v.pw_ask * 97 + (unsigned)hc_ui_pm().sel * 73 + (unsigned)hc_find_open() * 79 + (unsigned)hc_setov_rev() * 101 + (unsigned)hc_setov_is_open() * 103 + hc_find_rev() * 83 + hc_marks_rev() * 107;
}

// ---- the browser's pick, delete and add ----------------------------------------------------------------------------------------------------
namespace {

HcFoRow fo_row(void)
{
    const HcNav &v = hc_nav();
    HcFoRow r;
    r.valid = !hc_browse_at_media() && v.bsel >= 0 && v.bsel < v.bn;
    r.dir = v.bpath;
    r.name = r.valid ? v.bl[v.bsel].name : "";
    r.is_dir = r.valid && v.bl[v.bsel].dir;
    r.cut = r.valid && v.bl[v.bsel].cut;
    return r;
}

// T393: the keys that make a path of the row under the cursor, on a row whose name is cut: the cut name may be another file's whole name.
bool cut_row_refused(int ctx, int act)
{
    const HcNav &v = hc_nav();
    if ((ctx != HCX_BROWSE && ctx != HCX_BROWSE_PICK && ctx != HCX_BROWSE_INSPECT) || hc_browse_at_media() || v.bsel < 0 || v.bsel >= v.bn || !v.bl[v.bsel].cut) {
        return false;
    }
    const bool enter = act == HCA_BROWSE_OPEN || act == HCA_BROWSE_ENTER || act == HCA_CONFIG_LIST;
    if (ctx == HCX_BROWSE_PICK) {
        return enter && v.bl[v.bsel].dir;            // RETURN on a file picks the folder that is shown: the row's name is not used
    }
    if (act == HCA_BROWSE_DELETE || act == HCA_BROWSE_COPY || act == HCA_BROWSE_MOVE) {
        return !hc_marks().count();                  // with marks they act on the marked rows, never on a cut one
    }
    return enter || act == HCA_BROWSE_RENAME || act == HCA_BROWSE_ADD || act == HCA_BROWSE_CONVERT || act == HCA_BROWSE_RESTORE || act == HCA_BROWSE_UPDATE || act == HCA_BROWSE_START ||
           act == HCA_BROWSE_MCFOLDER;
}

void pick_start(bool move)
{
    const HcNav &v = hc_nav();
    char path[200];
    bool media = hc_browse_at_media();
    const bool row = !media && v.bsel >= 0 && v.bsel < v.bn && strcmp(v.bl[v.bsel].name, "..");      // T393 D9: a folder, too
    if (row) {
        snprintf(path, sizeof(path), "%s%s%s", v.bpath, strcmp(v.bpath, "/") ? "/" : "", v.bl[v.bsel].name);
    }
    if (hc_fo_pick_start(*g_env.fo, move, media, row ? path : 0, v.bpath, v.bsel, hc_marks().count() ? &hc_marks() : 0)) {
        hc_nav_set_br_mode(HCB_PICK);
        hc_note_clear();
        g_changed = true;
    }
}

// DEL in the browser; armed: the row the previous key armed (-1 = none).
void browse_delete(int armed)
{
    char path[200];
    const char *warn;
    int c = hc_ui_delete_check(path, sizeof(path), &warn);
    if (c == 1) {
        return;
    }
    g_changed = true;
    if (c == 2) {
        hc_ui_note(warn, HCT_WARN);
        return;
    }
    if (armed != hc_nav().bsel) {
        hc_ui_delete_arm(path);
        return;
    }
    if (hc_arm_yes()) {
        hc_ui_delete_run(path);
    }
}

}  // namespace

// T373, T414 D8: the browser picks the ROM folder (R; I when none is set); the page comes back when the pick or the import ends.
static bool g_pick_imports;                     // the pick was I's: the import follows
static void roms_pick_start(bool then_import)
{
    g_pick_imports = then_import;
    hc_cm_close();
    hc_ui_go(HCV_BROWSE);
    hc_fo_pick_roms_start(hc_nav().bpath, hc_nav().bsel);
    hc_nav_set_br_mode(HCB_PICK);
    hc_ui_note("Open the folder with your ROMs. Subfolders are searched, too.", HCT_HOST);
    g_changed = true;
}

// T358 D9 (#423): "Another folder" of the move: the browser picks it, F8 comes back when the pick ends.
void hc_ui_mc_pick_start(void)
{
    hc_ui_go(HCV_BROWSE);
    hc_fo_pick_mc_start(hc_nav().bpath, hc_nav().bsel);
    hc_nav_set_br_mode(HCB_PICK);
    hc_ui_note("Open the new folder. It must be on a card or stick.", HCT_HOST);
    g_changed = true;
}

void hc_ui_cores_reopen(void)
{
    hc_ui_go(HCV_SET);
    if (hc_nav().cm_mode == HCM_OFF && g_env.cm) {
        hc_cm_open(*g_env.cm);
    }
    g_changed = true;
}

void hc_ui_pick_end(void)
{
    hc_nav_set_br_mode(HCB_NORMAL);
    hc_fo_replace_drop();
    hc_browse_set_path(hc_fo_pick_back());
    hc_browse_load();
    hc_nav_set_bsel(hc_fo_pick_bsel());
    hc_nav_bsel_clamp();                              // after a move the neighbour moved up into the row
    if (hc_fo_pick_marks()) {
        hc_mark_set(hc_fo_pick_back(), hc_fo_pick_marks());        // T393 D3: the folder comes back with its marks
    }
    if (hc_fo_pick_roms()) {                          // T419 D6: a pick, a clearing or a cancel shows the report the page has; only an import scans again
        hc_ui_go(HCV_SET);
        if (hc_nav().cm_mode == HCM_OFF && g_env.cm) {
            hc_cm_show(*g_env.cm);
        }
        g_changed = true;
    }
    if (hc_fo_pick_mc()) {
        hc_ui_go(HCV_SET);
    }
}

void hc_ui_pick_confirm(void)
{
    g_changed = true;
    if (hc_fo_pick_roms() || hc_fo_pick_mc()) {
        if (hc_browse_at_media()) {
            hc_ui_note("Open a drive with RIGHT first, then choose the folder", HCT_WARN);
            return;
        }
        char path[200];
        const bool mc = hc_fo_pick_mc();
        snprintf(path, sizeof(path), "%s", hc_nav().bpath);
        if (!mc) {                                                   // T414 D8: the picked folder is the set one now
            char m[200], was[HC_NOTE_MAX];
            snprintf(was, sizeof(was), "%s", hc_nav().note);
            const int st = hostops_board("roms.folder", m, sizeof(m), path);
            if (st != OPE_OK) {
                refused(st, was, m);
                return;                                              // not saved: the pick stays
            }
            if (!g_pick_imports) {
                hc_ui_pick_end();
                return;
            }
        }
        hc_nav_set_br_mode(HCB_NORMAL);
        hc_note_clear();
        if (mc) {
            hc_browse_set_path(hc_fo_pick_back());
            hc_browse_load();
            hc_ui_go(HCV_SET);
        }
        key_op(mc ? "folder.move" : "roms.import", path);
        return;
    }
    if (hc_browse_at_media()) {
        hc_ui_note("Open a medium with RIGHT first, then choose the folder", HCT_WARN);
        return;
    }
    key_op(hc_fo_pick_move() ? "files.move" : "files.copy", hc_fo_pick_src(), hc_nav().bpath);
}

// DEL on a browser row, the checks the first and the second DEL share. 0: go on (`path` is the row's); 1: nothing to do, the key says nothing; 2: refused, `*warn` is the note.
int hc_ui_delete_check(char *path, int pcap, const char **warn)
{
    const HcNav &v = hc_nav();
    if (hc_marks().count() && !hc_browse_at_media() && v.bsel >= 0 && v.bsel < v.bn) {      // T393 D2: DEL is for the marked rows
        char ask[160];
        snprintf(path, (size_t)pcap, "%s", v.bpath);
        return hc_fo_delete_list(v.bpath, hc_marks(), true, ask, sizeof(ask), warn);
    }
    return hc_fo_delete_check(fo_row(), path, pcap, warn);
}

// The first DEL: arms the row and says what the second one does.
void hc_ui_delete_arm(const char *path)
{
    const HcNav &v = hc_nav();
    char t[160];
    if (hc_marks().count()) {                            // T393 D5: one question for the list
        const char *warn = 0;
        if (hc_fo_delete_list(v.bpath, hc_marks(), true, t, sizeof(t), &warn)) {
            hc_ui_note(warn, HCT_WARN);
            return;
        }
    } else {
        hc_fo_delete_arm_text(fo_row(), path, t, sizeof(t));
    }
    hc_arm_register(AR_FILE, v.bsel, v.bl[v.bsel].name, t);
    hc_ui_note(t, HCT_WARN);
}

// The second DEL: the row is deleted.
void hc_ui_delete_run(const char *path) { key_op("files.delete", path); }

// menu.add: a core or a firmware goes into the boot menu, a .txp to the patches. The SHA-256 of a large .cor takes seconds: the board's screen says so first (the env's busy line).
// Returns whether the menu has the entry now; msg is the sentence (the note the add left).
void hc_ui_web_add_progress(void (*cb)(uint32_t done, uint32_t total, void *ctx), void *ctx) { hc_fo_set_verify_progress(cb, ctx); }

bool hc_ui_web_add(const char *path, char *msg, int cap)
{
    static CfwInfo cw;
    static CorInfo ci;
    if (hc_txp_name(path)) {
        hc_fo_register_txp(*g_env.fo, path);                 // T271 D12
        snprintf(msg, (size_t)cap, "%s", hc_nav().note);
        return hc_nav().note_tone == HCT_OK;
    }
    const bool full = hc_is_full(path);
    cfw_result_t cr = CFW_ERR_IO;
    cor_result_t kr = COR_ERR_IO;
    if (full) {
        FileSource s(path);
        cr = s.ok() ? cfw_probe(s, cfw_host_idcode(), cw) : CFW_ERR_IO;
    } else {
        FileSource s(path);
        kr = s.ok() ? cor_probe(s, ci) : COR_ERR_IO;
    }
    hc_note_clear();
    hc_fo_browse_add(*g_env.fo, path, full, cr, cw, kr, ci);
    snprintf(msg, (size_t)cap, "%s", hc_nav().note);
    return hc_in_menu(path) >= 0;
}

// T152 D8: the File Browser picks the file; RETURN on a .cfw/.ue2 runs the inspection, ESC goes back to the settings.
void hc_ui_inspect_pick_start(void)
{
    hc_ui_go(HCV_BROWSE);
    hc_nav_set_br_mode(HCB_INSPECT);
    hc_ui_note("Pick a .cfw or .ue2 and press RETURN. <- goes back to the settings.", HCT_HOST);
}

// ---- the entries ---------------------------------------------------------------------------------------------------------------------------------
// DEL in the editor on row `s`: the first one arms it, the second one removes it.
void hc_ui_entry_remove_arm(int s)
{
    char nb[96];
    snprintf(nb, sizeof(nb), "DEL again to remove %s (any other key cancels)", cfg().e[s].name);
    hc_arm_register(AR_ENTRY, s, cfg().e[s].name, nb);
    hc_ui_note(nb, HCT_WARN);
}

void hc_ui_entry_remove_run(int s)
{
    hc_ui_cfg_after(hc_entry_remove(s));
    if (g_env.lazy_reset) {
        g_env.lazy_reset(g_env.ctx);
    }
    hc_nav_sel_after_remove();
    hc_note_clear();
}

bool hc_ui_report_write(char *m, int cap)
{
    char nm[40], why[64] = "not on this screen";
    if (!g_env.report || !g_env.report(g_env.ctx, nm, sizeof(nm), why, sizeof(why))) {
        snprintf(m, (size_t)cap, "Bug report not written: %s", why);
        return false;
    }
    hc_set_report_name(nm);
    char dir[48] = "";
    if (g_env.report_dir) {
        g_env.report_dir(g_env.ctx, dir, sizeof(dir));
    }
    snprintf(m, (size_t)cap, "Bug report written: %s/%s", dir, nm);
    return true;
}

void hc_ui_start_run(const HcUiStart &s)
{
    hc_start_config_set(s.config);
    hc_start_safe_set(s.safe);
    hc_start_defaults_set(s.defaults);
    if (s.entry >= 0 && s.entry < cfg().n) {
        const BootEntry &e = cfg().e[s.entry];
        if (hc_startable(s.entry) && !strcmp(s.path, e.path)) {      // the rows may have moved since the call
            g_env.start_any(g_env.ctx, e.path, e.name, &e, true);
        }
    } else if (s.entry < 0) {
        g_env.start_any(g_env.ctx, s.path, s.title, 0, true);
    }
    hc_start_config_set("");                             // a start that came back leaves nothing armed
    hc_start_safe_set(false);
    hc_start_defaults_set(false);
}

void hc_ui_rows_changed(void)
{
    int kinds[HC_SET_KINDS_CAP];
    hc_nav_clamp_ssel(hc_set_kinds(kinds));
    g_changed = true;
}

static HcUiStart g_later;
static bool g_later_set;
bool hc_ui_start_later(const HcUiStart &s)
{
    g_later = s;
    g_later_set = g_env.key && g_env.key(g_env.ctx, HC_ACT_KEY(HCA_START_LATER));
    return g_later_set;
}

// ---- the settings -------------------------------------------------------------------------------------------------------------------------------
// A row with a value: the key says which one, the sentence of the setting is the note
static void row_set(int kind, const char *value, int bad = HCT_BAD)
{
    char m[200];
    const bool ok = hostops_board("settings.set", m, sizeof(m), hc_set_key_name(kind), value) == OPE_OK;
    hc_ui_note(m, ok ? HCT_HOST : bad);
}
static const char *next_of(const char *const *names, int n, int now, int dir) { return names[(now + (dir < 0 ? n - 1 : 1)) % n]; }      // RIGHT / RETURN forward, LEFT back

// dir: -1 LEFT, +1 RIGHT / RETURN
void hc_ui_settings_change(int kind, int dir)
{
    switch (kind) {
    case SK_BOOT: {
        static const char *const v[BOOT_BEHAVIOURS] = { "auto", "last", "menu" };
        row_set(kind, next_of(v, BOOT_BEHAVIOURS, cfg().boot, dir));
        break;
    }
    case SK_COREAPP: row_set(kind, hs_app_flash() ? "sd" : "flash"); break;          // T297 D16: two values, every key flips (and the next three)
    case SK_CORECHECK: row_set(kind, hs_core_check() ? "off" : "on"); break;
    case SK_JOYMENU: row_set(kind, hs_joystick_menu() ? "off" : "on"); break;
    case SK_LED1:                                        // T385 D2: LEFT and RIGHT / RETURN step through the seven values
    case SK_LED2:
    case SK_LED3:
        row_set(kind, next_of(ledshare_labels(), LEDSHARE_VALUES, hs_led(kind - SK_LED1), dir));
        break;
    case SK_HDMI:                                        // T187 D5 (Q-D5.1): LEFT / RIGHT on the closed row do nothing, RETURN opens the page (settings_key)
        break;
    case SK_AV: {
        static const char *const v[] = { "off", "rgb", "s-video" };
        row_set(kind, next_of(v, 3, hc_cfg().vid_av, dir));
        break;
    }
    case SK_AVCOL: {
        static const char *const v[] = { "auto", "ntsc", "pal" };
        row_set(kind, next_of(v, 3, hc_cfg().vid_avcol, dir));
        break;
    }
    case SK_SYNCPAUSE:                                   // T395: LEFT and RIGHT / RETURN step through the values
        row_set(kind, VID_SYNC_PAUSE[(hv_sync_pause() + (dir < 0 ? VID_SYNC_PAUSE_COUNT - 1 : 1)) % VID_SYNC_PAUSE_COUNT].name);
        break;
    case SK_CONFIRM:
        row_set(kind, VID_CONFIRM_TIME[(hv_confirm_time() + (dir < 0 ? VID_CONFIRM_COUNT - 1 : 1)) % VID_CONFIRM_COUNT].name);
        break;
    case SK_PROTECT: row_set(kind, flashprot_enabled() ? "off" : "on"); break;
    case SK_FTP: row_set(kind, ftp_state_now().on ? "off" : "on"); break;
    case SK_NTP: row_set(kind, ntp_state_now() ? "off" : "on"); break;
    case SK_WIFI:
        if (dir > 0) {
            hc_nav_wifi_open();
        }
        break;
    case SK_ETH:                                         // T328 D13: opens the Ethernet page over the tab, as WiFi opens its page
        if (dir > 0) {
            hc_nav_eth_open();
        }
        break;
    case SK_ESP:
        if (dir > 0) {
            hc_ui_inspect_pick_start();
        }
        break;
    case SK_CORES:
        if (dir > 0 && !hc_cm_open(*g_env.cm)) {
            hc_ui_note("Stopped with <- - Cores and ROMs shows nothing.", HCT_MUTED);
        }
        break;
    case SK_MCFOLDER:
        if (dir > 0) {
            key_op("folder.move", "");                        // T358 D9 (#423)
        }
        break;
    case SK_SETUP:
        if (dir > 0) {
            hostops_board("setup.start");                   // T294 D6, T299 D8: F8 > Setup opens the pick list at any time; the first-start mark is not touched
        }
        break;
    case SK_WEBPIN:
        if (dir > 0) {                                  // T360 D21
            char key[UIC_TOKEN_LEN + 1];
            if (!hc_key_text(key) && hc_key_unread()) {
                hc_ui_note("The PIN cannot be changed now. Put the card or stick with the settings in, then try again.", HCT_WARN);
                break;
            }
            if (!g_env.wifi || !g_env.job) {
                hc_ui_note("There is no entry field on this screen.", HCT_BAD);
                break;
            }
            hc_note_clear();
            g_env.job(g_env.ctx, hc_text_entry_job(*g_env.wifi, "Web PIN", "Four digits. The web page asks for them once in each browser.", "", UIC_PIN_LEN, KEY_RETURN, pin_typed, 0));
        }
        break;
    case SK_WEBKEY:
        if (dir > 0) {                                  // T360 D17: RETURN asks first; nothing runs before the answer
            char old[UIC_TOKEN_LEN + 1];
            if (!hc_key_text(old) && hc_key_unread()) {
                hc_ui_note("The access key cannot be read now. Put the card or stick with the settings in, then try again.", HCT_WARN);
                break;
            }
            const char *q = hc_key_text(old) ? "Make a new access key? The old one ends at once. RETURN = yes, <- = no" : "Make an access key? RETURN = yes, <- = no";
            hc_nav_rw().pw_ask = 8;
            g_ask_t = g_ask_ret = hc_now_ms();
            hc_ui_note(q, HCT_WARN);
            if (g_env.ask) {
                g_env.ask(g_env.ctx, q, KEY_RETURN, KEY_ESCAPE);
            }
        }
        break;
    case SK_POWER_CYCLE:
    case SK_POWER_OFF:
        if (dir > 0) {                                  // T305 D2: RETURN / RIGHT asks first; nothing runs before the answer
            const bool off = kind == SK_POWER_OFF;
            const char *q = off ? "Power off? RETURN = yes, <- = no" : "Power cycle? RETURN = yes, <- = no";
            hc_nav_rw().pw_ask = off ? 2 : 1;
            hc_ui_note(q, HCT_WARN);
            if (g_env.ask) {
                g_env.ask(g_env.ctx, q, KEY_RETURN, KEY_ESCAPE);
            }
        }
        break;
    case SK_FORMAT:
        if (dir > 0) {                                  // T327 D10: asks first, as Power cycle does; nothing runs before the answer
            if (const char *b = hc_fh_blocked()) {      // review 2, finding 8: as Compact: not while a flash job or another task holds the drive (it would freeze the menu for a rewrite)
                hc_ui_note(b, HCT_WARN);
                break;
            }
            const char *q = "Format /Flash? Every file on it is erased. RETURN = yes, <- = no";
            hc_nav_rw().pw_ask = 3;
            g_ask_t = g_ask_ret = hc_now_ms();
            hc_ui_note(q, HCT_WARN);
            if (g_env.ask) {
                g_env.ask(g_env.ctx, q, KEY_RETURN, KEY_ESCAPE);
            }
        }
        break;
    case SK_APPSLOT: {                                   // T327 D6: 64 clusters a step, in its row
        char v[12];
        snprintf(v, sizeof(v), "%u", (unsigned)hc_fh_app_slot_next(dir));
        row_set(kind, v);
        break;
    }
    case SK_FHBACKUP: row_set(kind, hc_fh_backup_medium() ? "ddr2" : "medium", HCT_HOST); break;      // T327 D7: DDR2 or the medium MultiCore runs from; without a medium its sentence says so
    case SK_FREELOST:
        if (dir > 0) {                                  // frees only what no file holds: no question
            char m[160];
            if (const char *b = hc_fh_blocked()) {      // T327: a flash job, the drive's lock in another task (the boot check) or an FTP upload; first: a busy drive says so, never a stale reason
                hc_ui_note(b, HCT_WARN);
                break;
            }
            hc_fh_invalidate();                         // Q8 review: the reason is taken from the drive as it is now, not from the page's last read (an FTP upload, a stick put in)
            int tone = HCT_MUTED;
            if (const char *why = hc_fh_free_why(&tone)) {   // Q8: nothing to free, or the drive is damaged: said at once, nothing runs
                hc_ui_note(why, tone);
                break;
            }
            const bool ok = hostops_board("flash.free", m, sizeof(m)) == OPE_OK;
            hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
        }
        break;
    case SK_COMPACT:
    case SK_DELCOPY:
        if (dir > 0) {                                  // T327 D4, D7: asks first, as Format does; the question of Compact names the backup place
            if (const char *b = hc_fh_blocked()) {      // T327: as above; the action checks again when it is answered
                hc_ui_note(b, HCT_WARN);
                break;
            }
            if (kind == SK_COMPACT) {
                int tone = HCT_MUTED;
                hc_fh_invalidate();                     // Q8 review: read again, the backup place too, before the reason is taken
                if (const char *why = hc_fh_compact_why(&tone)) {   // Q8: nothing to compact, or the drive is damaged: said at once, no question, no backup
                    hc_ui_note(why, tone);
                    break;
                }
            }
            char q[200];
            if (kind == SK_COMPACT) {
                hc_fh_compact_ask(q, sizeof(q));
            } else {
                snprintf(q, sizeof(q), "Delete the core copy in /Flash/legacy? RETURN = yes, <- = no");
            }
            hc_nav_rw().pw_ask = kind == SK_COMPACT ? 4 : 5;
            g_ask_t = g_ask_ret = hc_now_ms();
            hc_ui_note(q, HCT_WARN);
            if (g_env.ask) {
                g_env.ask(g_env.ctx, q, KEY_RETURN, KEY_ESCAPE);
            }
        }
        break;
    case SK_SHOWTEST: row_set(kind, hc_reg_show_test() ? "off" : "on"); break;      // T239.4.2 D6, S30: in its row (T328 D12)
    case SK_REGADD:
        if (dir > 0) {
            hc_ui_reg_add_open(0);                       // the service's step (no key opened it); RETURN and RIGHT pass their key (settings_key)
        }
        break;
    case SK_REPORT:
        if (dir > 0 && g_env.report) {
            char m[96];
            const bool ok = hostops_board("diag.bug_report", m, sizeof(m)) == OPE_OK;
            hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
        }
        break;
    }
}

// T305: the question of Power cycle / Power off ends without an answer (the screen leaves the page): no note, nothing runs
void hc_ui_power_ask_end(void)
{
    if (hc_nav().pw_ask) {
        hc_nav_rw().pw_ask = 0;
        if (g_env.ask) {
            g_env.ask(g_env.ctx, "", 0, 0);
        }
    }
}

static int g_reg_ask;                                   // the source the question of DEL is about (pw_ask 6)
static int g_nd_ask;                                    // T352: the network drive the question of DEL is about (pw_ask 7)

// T328 D14, T239.4.2 D1: A (or RETURN on "Add registry by URL") opens the entry field; RETURN there adds the typed address, the note says what came of it
static void reg_added(void *, const char *text)
{
    char m[200];
    const bool ok = hostops_board("registry.add", m, sizeof(m), text) == OPE_OK;
    hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
}

void hc_ui_reg_add_open(int open_key)
{
    if (!g_env.wifi || !g_env.job) {
        hc_ui_note("There is no entry field on this screen.", HCT_BAD);
        return;
    }
    hc_note_clear();
    g_env.job(g_env.ctx, hc_text_entry_job(*g_env.wifi, "Add registry", "The URL of the registry repository, like https://github.com/owner/registry", "https://github.com/",
                                           RC_URL_MAX - 1, open_key, reg_added, 0));
}

namespace {

// T305 D2, S5: RETURN runs what the question asked; every other key ends it, nothing runs
void power_answer(int act)
{
    const int q = hc_nav().pw_ask;
    hc_ui_power_ask_end();
    if (act != HCA_SET_POWER_YES) {
        hc_ui_note("Not done. Nothing was changed.", HCT_MUTED);
        return;
    }
    static const char *const OP[] = { "", "board.power_cycle", "board.power_off", "flash.format", "flash.compact", "flash.delete_copy", "registry.remove", "netdrive.remove", "access.key_new" };
    char m[200];
    if (q == 6 || q == 7) {                             // T328 D16: a registry; T352: a network drive
        const HcNdRow *r = hc_nd_row(g_nd_ask);
        const bool ok = hostops_board(OP[q], m, sizeof(m), q == 6 ? hc_reg_url(g_reg_ask) : r ? r->name : "") == OPE_OK;
        hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
        return;
    }
    hc_note_clear();
    hostops_board(OP[q], m, sizeof(m));                 // hc_ui_power_run: its note says how it went
    if (!hc_nav().note[0]) {
        hc_ui_note(m, HCT_BAD);
    }
}

}  // namespace

void hc_ui_power_run(int q)
{
    const bool off = q == HCPW_OFF, format = q == HCPW_FORMAT;
    if (q == 8) {                                       // T360 D17: the note names no key: a note goes into the snapshot and the start log
        const bool ok = g_key_new && g_key_new();
        hc_ui_note(ok ? "New access key made. Scripts need it now; browsers ask for the PIN again." : "Key not stored (is the card or stick out?). Nothing was changed.", ok ? HCT_OK : HCT_BAD);
        return;
    }
    if (q == 4 || q == 5) {                             // T327 D4: Compact, Delete the core copy
        char m[200];
        const bool ok = q == 4 ? hc_fh_compact(m, sizeof(m)) : hc_fh_delete_copy(m, sizeof(m));
        int kinds[HC_SET_KINDS_CAP];
        const int was = hc_nav().ssel;
        int cnt = hc_set_kinds(kinds);
        if (q == 5 && was > 0 && (was >= cnt || kinds[was] != SK_DELCOPY)) {
            hc_nav_set_ssel(was - 1);                   // Q10 review: the row is gone: the one before it (Compact), never the destructive Format that moved up under a held RETURN
        }
        hc_nav_clamp_ssel(cnt);                         // a row may be gone (Q10: the core copy that was deleted): the selection stays on a row
        hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
        return;
    }
    if (format) {                                       // T327 D10
        const char *why = "not on this screen";
        const bool ok = g_env.format_flash && g_env.format_flash(g_env.ctx, &why);
        hc_fh_invalidate();                             // tab 3 reads the drive again, formatted or not: a failed format may have written part of it
        {
            int kinds[HC_SET_KINDS_CAP];
            hc_nav_clamp_ssel(hc_set_kinds(kinds));     // Q10: a formatted drive has no core copy: its row is gone, the selection stays on a row
        }
        if (ok) {
            hc_ui_note("/Flash formatted. Copy your files back by FTP.", HCT_OK);
        } else {
            char m[120];
            snprintf(m, sizeof(m), "Format failed: %s", why);
            hc_ui_note(m, HCT_BAD);
        }
        return;
    }
    const char *why = "no control module on this screen";
    if (g_env.power && g_env.power(g_env.ctx, off, &why)) {
        hc_ui_note(off ? "Power off requested" : "Power cycle requested", HCT_OK);
    } else {
        char m[120];
        snprintf(m, sizeof(m), "%s failed: %s", off ? "Power off" : "Power cycle", why);
        hc_ui_note(m, HCT_BAD);
    }
}

namespace {

// ---- T352: F8 tab 5, the network drives. The pages are the WiFi page's (host_core_flow_wifi.cc: hc_netdrive_job), the list and the connection are the board's (host_core_nd.h)
int g_nd_at;                                            // the drive the entry pages are for (-1: a new one)

void nd_saved(void *, const HcNdForm &f)
{
    char m[200], t[500];                                // the lines name=value of netdrive.add and netdrive.set; the form's fields are 24 + 64 + 128 + 48 + 48 bytes
    const HcNdRow &r = f.row;
    int l = snprintf(t, sizeof(t), "name=%s\ntype=%s\nserver=%s\npath=%s\nuser=%s\naccess=%s\nstart=%s", r.name, r.type == HCND_NFS ? "nfs" : "smb", r.server, r.path, r.user,
                     r.read_only ? "read" : "write", r.connect_at_start ? "yes" : "no");
    if (f.pw_mode != HCND_PW_KEEP) {
        snprintf(t + l, sizeof(t) - (size_t)l, "\npassword=%s", f.pw_mode == HCND_PW_NEW ? f.password : "");
    }
    const HcNdRow *old = hc_nd_row(g_nd_at);
    const bool ok = hostops_board(g_nd_at < 0 ? "netdrive.add" : "netdrive.set", m, sizeof(m), old ? old->name : r.name, t) == OPE_OK;
    memset(t, 0, sizeof(t));
    hc_ui_note(m, ok ? HCT_OK : HCT_BAD);
}

void nd_open(int at, int open_key)
{
    if (!g_env.wifi || !g_env.job) {
        hc_ui_note("There is no entry field on this screen.", HCT_BAD);
        return;
    }
    if (!hc_nd_available()) {
        hc_ui_note(hc_nd_unavailable(), HCT_BAD);
        return;
    }
    if (at < 0 && hc_nd_count() >= HC_ND_MAX) {
        hc_ui_note("8 drives: remove one first.", HCT_WARN);
        return;
    }
    static HcNdForm form;
    hc_nd_form_of(at, &form);
    g_nd_at = at;
    hc_note_clear();
    g_env.job(g_env.ctx, hc_netdrive_job(*g_env.wifi, form, at < 0, open_key, nd_saved, 0));
}

void nd_key(int act, int rawk)
{
    int kinds[HC_SET_KINDS_CAP], n = hc_set_kinds(kinds);
    const int k = n ? kinds[hc_nav().ssel < n ? hc_nav().ssel : 0] : -1;
    const int at = k >= SK_ND0 && k < SK_COUNT ? k - SK_ND0 : -1;
    char m[200];
    if (act == HCA_REG_ADD) {
        for (int i = 0; i < n; i++) {
            if (kinds[i] == SK_NDADD) {
                hc_nav_set_ssel(i);
            }
        }
        nd_open(-1, rawk);
    } else if (act == HCA_REG_REMOVE) {
        if (at >= 0 && hc_nd_remove_ask(at, m, sizeof(m))) {
            g_nd_ask = at;
            hc_nav_rw().pw_ask = 7;
            hc_ui_note(m, HCT_WARN);
            if (g_env.ask) {
                g_env.ask(g_env.ctx, m, KEY_RETURN, KEY_ESCAPE);
            }
        } else {
            hc_ui_note("Select a drive first.", HCT_MUTED);
        }
    } else if (act == HCA_ND_TEST) {
        if (at < 0) {
            hc_ui_note("Select a drive first.", HCT_MUTED);
        } else {
            const bool ok = hostops_board("netdrive.test", m, sizeof(m), hc_nd_row(at) ? hc_nd_row(at)->name : "") == OPE_OK;
            hc_ui_note(m, ok ? HCT_HOST : HCT_BAD);
        }
    }
}

void settings_key(int act, int rawk)
{
    if (hc_nav().cm_mode == HCM_LIST && (act == HCA_CORES_FOLDER || act == HCA_CORES_IMPORT)) {
        char at[CM_PATH];
        if (act == HCA_CORES_FOLDER || !hs_romdir()[0]) {
            roms_pick_start(act == HCA_CORES_IMPORT);
        } else if (!ri_folder(hs_romdir(), hc_folder_there, at, sizeof(at))) {
            char name[48], m[80];
            ri_short(hs_romdir(), name, sizeof(name), 40);
            snprintf(m, sizeof(m), "%s is not there. R picks another.", name);
            hc_cm_say(HCT_WARN, m);
            g_changed = true;
        } else {
            hc_cm_close();                                          // read again when the import ends (hc_ui_cores_reopen)
            key_op("roms.import", "");
            g_changed = true;
        }
        return;
    }
    if (hc_nav().cm_mode != HCM_OFF) {
        hc_cm_key(*g_env.cm, act);
        g_changed = true;
        return;
    }
    if (hc_nav().pm_mode) {
        hc_ui_pm_key(act);
        g_changed = true;
        return;
    }
    if (hc_nav().wm_mode) {
        hc_ui_wifi_key(act, rawk);
        g_changed = true;
        return;
    }
    if (hc_nav().em_mode) {
        hc_ui_eth_key(act, rawk);
        g_changed = true;
        return;
    }
    g_changed = true;
    if (act >= HCA_SET_TAB1 && act <= HCA_SET_TAB5) {                       // T328 D4: the digits pick the tab
        hc_note_clear();
        hc_ui_set_tab(act - HCA_SET_TAB1);
        return;
    }
    if ((act == HCA_REG_ADD || act == HCA_REG_REMOVE || act == HCA_ND_TEST) && hc_nav().stab == 4) {      // T352: tab 5's A, DEL and T
        nd_key(act, rawk);
        return;
    }
    if (act == HCA_ND_TEST) {
        return;                                                             // T is a key of tab 5 only
    }
    if (act == HCA_REG_ADD || act == HCA_REG_REMOVE) {                     // T328 D14, D16: tab 4's A and DEL
        if (hc_nav().stab != 3) {
            return;
        }
        int kinds[HC_SET_KINDS_CAP], n = hc_set_kinds(kinds);
        if (act == HCA_REG_ADD) {
            for (int i = 0; i < n; i++) {
                if (kinds[i] == SK_REGADD) {
                    hc_nav_set_ssel(i);
                }
            }
            hc_ui_reg_add_open(rawk);
            return;
        }
        const int k = n ? kinds[hc_nav().ssel] : -1;
        char q[160];
        if (k >= SK_SRC0 && k < SK_SRCEND && hc_reg_remove_ask(k - SK_SRC0, q, sizeof(q))) {
            g_reg_ask = k - SK_SRC0;
            hc_nav_rw().pw_ask = 6;
            hc_ui_note(q, HCT_WARN);
            if (g_env.ask) {
                g_env.ask(g_env.ctx, q, KEY_RETURN, KEY_ESCAPE);
            }
        } else if (k == SK_SRC0 && hc_reg_official(0)) {
            hc_ui_note("The official registry stays: it has no DEL.", HCT_MUTED);
        }
        return;
    }
    if (act == HCA_NET_COLORS) {                                            // the colour test: tab 1's foot names it
        if (hc_nav().stab == 0) {
            hostops_board("picture.test");
        }
        return;
    }
    int kinds[HC_SET_KINDS_CAP], n = hc_set_kinds(kinds);
    hc_nav_clamp_ssel(n);                                                   // the list may have lost a row since the selection was made (Q10: the core copy)
    if (act == HCA_SET_KEY_REPORT || act == HCA_SET_KEY_CYCLE || act == HCA_SET_KEY_OFF) {      // T328 D5: the letter of an action row does what RETURN on it does (tab 1)
        const int kind = act == HCA_SET_KEY_REPORT ? SK_REPORT : act == HCA_SET_KEY_CYCLE ? SK_POWER_CYCLE : SK_POWER_OFF;
        for (int i = 0; hc_nav().stab == 0 && i < n; i++) {
            if (kinds[i] == kind) {
                hc_nav_set_ssel(i);
                hc_ui_settings_change(kind, 1);
            }
        }
        return;
    }
    if (n == 0) {                                                           // a tab with no rows
        return;
    }
    if (hc_nav_settings_act(act, n)) {
        hc_note_clear();                    // S9: the note of the last change belongs to that row; it goes when the selection moves
    } else if (kinds[hc_nav().ssel] == SK_HDMI && act == HCA_SET_ACTIVATE) {
        hc_ui_pm_open();
    } else if ((kinds[hc_nav().ssel] == SK_NDADD || (kinds[hc_nav().ssel] >= SK_ND0 && kinds[hc_nav().ssel] < SK_COUNT)) && act == HCA_SET_ACTIVATE) {
        nd_open(kinds[hc_nav().ssel] == SK_NDADD ? -1 : kinds[hc_nav().ssel] - SK_ND0, rawk);      // T352: RETURN adds a drive or changes the one under the cursor
    } else if (kinds[hc_nav().ssel] >= SK_ND0 && kinds[hc_nav().ssel] < SK_COUNT) {
        // T352: LEFT, RIGHT and SPACE do nothing on a drive row (a change is a page, and RETURN opens it)
    } else if (kinds[hc_nav().ssel] == SK_REGADD && (act == HCA_SET_ACTIVATE || act == HCA_SET_INC)) {
        hc_ui_reg_add_open(rawk);           // the key that opened the field: its auto-repeat is not typed into it, as with A (above) and the WiFi page
    } else if ((act == HCA_SET_DEC || act == HCA_SET_INC) && hc_set_is_action(kinds[hc_nav().ssel])) {
        // T327 Q7 (Alex 2026-12-19): only RETURN runs an action row of tab 3 (Free lost clusters, Compact, Delete the core copy, Format flash drive); LEFT and RIGHT do nothing there
    } else if (act == HCA_SET_DEC || act == HCA_SET_INC || act == HCA_SET_ACTIVATE) {
        hc_ui_settings_change(kinds[hc_nav().ssel], act == HCA_SET_DEC ? -1 : 1);
    }
    g_changed = true;
}

}  // namespace

// The first F of "forget the stored access points": arms and says so, or bails with the reason the page gives (no module, nothing to forget now). Returns that reason, null when armed.
const char *hc_ui_wifi_forget_arm(void)
{
    if (const char *why = hc_wifi_unavailable(hc_status().wifi)) {
        hc_ui_net_note(why, HCT_WARN);
        return why;
    }
    static const char text[] = "F again forgets all stored access points (any other key cancels)";
    hc_arm_register(AR_WIFI, 0, "", text);
    hc_ui_net_note(text, HCT_WARN);
    return 0;
}

// The keys of the WiFi page of the settings (F8).
void hc_ui_wifi_key(int act, int rawk)
{
    int armed = hc_arm_take_wifi();
    hc_nnote_clear();
    if (act == HCA_BACK) {
        hc_nav_wifi_close();
        return;
    }
    if (hc_nav_wifi_act(act, NS_N)) {
    } else {
        HcJob *job = 0;
        int wr = hc_wifi_key(*g_env.wifi, act, hc_nav().nsel, rawk, armed != 0, &job);
        if (wr == HCW_FORGET_ARM) {
            hc_ui_wifi_forget_arm();
        } else if (wr == HCW_JOB && job) {
            g_env.job(g_env.ctx, job);                       // the access point list, the entry fields: modal pages the screen steps
        }
    }
    g_changed = true;
}

// T328 D13: the keys of the Ethernet page: the WiFi page's rows (Use DHCP and the four addresses, the same flow) on the cable's store. Its rows are the WiFi rows NS_DHCP .. NS_DNS.
void hc_ui_eth_key(int act, int rawk)
{
    hc_nnote_clear();
    if (act == HCA_BACK) {
        hc_nav_eth_close();
        g_changed = true;                                    // #434: the screen redraws without waiting for the next key (the WiFi page's caller sets it, this one is called bare from the key switch)
        return;
    }
    if (!hc_nav_wifi_act(act, EN_N)) {
        HcJob *job = 0;
        if (g_env.eth && hc_wifi_key(*g_env.eth, act, hc_nav().nsel + NS_DHCP, rawk, false, &job) == HCW_JOB && job) {
            g_env.job(g_env.ctx, job);                       // a typed address: the entry field is a modal page the screen steps
        }
    }
    g_changed = true;
}

// ---- the Picture page (T187 D5, GitHub #50) ---------------------------------------------------------------------------------------------------
// F8 > Picture and the V key open the page of the modes the screen names (the rows, texts, cursor and keys are picmodes.cc, the core's page too). Browsing applies
// nothing; RETURN on another row puts the mode up through the one path (picture_set -> hv_user_set) and starts the 8-second question.
static PicPage g_pp;
static int g_pm_list[VID_HDMI_COUNT];                   // the resolution of row n+1, as the page was read

static void pm_fill(PictureModes *pm)
{
    const HvState *hs = hv_state();
    memset(pm, 0, sizeof(*pm));
    int n = hv_list(hs->mask, hs->def_sys, g_pm_list);
    pm->n = 1 + n;
    pm->no_edid = !hs->have_edid;       // T259 D33 (F3): no EDID or one that does not parse (as picture.cc); a valid EDID that names only the six television rows is not "no EDID"
    int choice = hs->pending ? hs->pend_def : hs->def_hdmi;
    for (int i = 0; i < n; i++) {
        if (g_pm_list[i] == choice) {
            pm->cur = i + 1;
        }
    }
    int now = hc_picture_hdmi();
    int a = hv_auto();
    char nm[48];
    snprintf(nm, sizeof(nm), a >= 0 ? "Auto (%s from the screen)" : "Auto", video_hdmi_name(a));
    picmodes_set_row(pm, 0, nm, a, hs->mask, hs->native, hs->def_sys, now, pm->cur == 0);
    for (int i = 0; i < n; i++) {
        picmodes_set_row(pm, i + 1, video_hdmi_name(g_pm_list[i]), g_pm_list[i], hs->mask, hs->native, hs->def_sys, now, pm->cur == 0);
    }
}

const PicPage &hc_ui_pm(void) { return g_pp; }

void hc_ui_pm_refresh(bool keep)
{
    PictureModes pm;
    pm_fill(&pm);
    picpage_refresh(&g_pp, &pm, keep);
    g_changed = true;
}

void hc_ui_pm_open(void)
{
    PictureModes pm;
    pm_fill(&pm);
    picpage_open(&g_pp, &pm);
    hc_nav_pm_open();
}

void hc_ui_pm_key(int act)
{
    if (hc_page_dir(act)) {                                              // T296: the modes are all in view: a page goes to the last or the first
        int first = 0;
        hc_list_pages(&g_pp.sel, &first, g_pp.pm.n, g_pp.pm.n, act);
        return;
    }
    int pk = act == HCA_CURSOR_UP ? PMK_UP : act == HCA_CURSOR_DOWN ? PMK_DOWN : act == HCA_PM_APPLY ? PMK_OK : act == HCA_BACK ? PMK_BACK : PMK_OTHER;
    switch (pk == PMK_OTHER ? PMA_NONE : picpage_key(&g_pp, pk)) {
    case PMA_CLOSE:
        hc_nav_pm_close();
        break;
    case PMA_APPLY:
        if (g_env.picture_set) {
            key_op("settings.set", hc_set_key_name(SK_HDMI), g_pp.sel == 0 ? "auto" : video_hdmi_name(g_pm_list[g_pp.sel - 1]));
        }
        hc_ui_pm_refresh(true);
        break;
    default:
        break;
    }
}

// V: opens the Picture page, from any view (the footer's "V picture"). T187 D5 replaces the blind step through the modes.
bool hc_ui_picture_step(void)
{
    if (hc_nav().view != HCV_SET) {
        hc_ui_go(HCV_SET);
    }
    hc_ui_pm_open();
    return true;
}

// ---- one input ---------------------------------------------------------------------------------------------------------------------------------

// ---- the config overlay (T198) -----------------------------------------------------------------------------------------------------------------
void hc_ui_cfgov_draw(bool fresh)
{
    if (g_env.wifi && g_env.wifi->draw_pick && hc_cfgov_is_open()) {
        HcWifiPick p;
        hc_cfgov_pick(&p);
        static char cfoot[320];                                                              // T296: more rows than the overlay shows: its paging keys
        const char *cbase = hc_foot(hc_cfgov_on_take() ? HCF_CFG_TAKE : hc_cfgov().cur == 0 && hc_cfgov().def[0] ? HCF_CFG_PATCH        // T408 D3: A takes the auto config out, a lost patch too
                                  : hc_cfgov().cur == 0 || hc_cfgov_on_safe() || hc_cfgov_on_defaults() || hc_cfgov_patch_grey() ? HCF_CFG_PLAIN
                                                                                                                  : (hc_cfgov_on_patch() ? HCF_CFG_PATCH : HCF_CFG));
        static char cnew[320], cset[320];
        static bool settings;                              // T389 D9: the core describes settings: read when the list opens
        const HcCfgOv &o = hc_cfgov();
        if (fresh) {
            settings = hc_web_cfg_has_settings(o.path);
        }
        if (o.can_new) {                                                                     // T389 D9: N new config on every row, S settings where a row has settings of its own
            cbase = hc_foot_add(cnew, sizeof(cnew), cbase, HCX_CFG, HCA_CONFIG_CREATE, "new config");
        }
        if (settings && o.cur <= o.l.n) {
            cbase = hc_foot_add(cset, sizeof(cset), cbase, HCX_CFG, HCA_CONFIG_SETTINGS, "settings");
        }
        p.keys = hc_cfgov_paged() ? hc_foot_page(cfoot, sizeof(cfoot), cbase, HCX_CFG) : cbase;       // T271: a patch row has no rename, no delete; a greyed one cannot be the auto config either
        g_env.wifi->draw_pick(g_env.wifi->ctx, p, fresh);
    }
}

namespace {
void cfgov_close(void)
{
    hc_cfgov_close();
    if (g_env.wifi && g_env.wifi->pick_end) {
        g_env.wifi->pick_end(g_env.wifi->ctx);
    }
}

// RIGHT on a core row (F1, F7) or on a .cor or a firmware file (F3): the overlay opens for every core. T224 D1: it holds the rescue row even with no config. A foreign firmware
// (.cfw, .ue2) has no hand-over, so neither configs nor the safe row (T271: the patches that fit it); T304 D4: it is a stock firmware, its last row "Start with default settings".
void cfgov_open(int ctx, HcUiResult *res)
{
    const HcNav &v = hc_nav();
    char path[200];
    char title[BOOT_NAME_MAX + 1];
    int entry = -1;
    if (ctx != HCX_BROWSE) {
        if (v.sel < 0 || v.sel >= cfg().n) {
            return;
        }
        entry = v.sel;
        snprintf(path, sizeof(path), "%s", cfg().e[entry].path);
        snprintf(title, sizeof(title), "%s", cfg().e[entry].name);
    } else {
        if (hc_browse_at_media() || !hc_browse_sel_bundle(path, sizeof(path))) {
            return;
        }
        entry = hc_in_menu(path);
        snprintf(title, sizeof(title), "%s", entry >= 0 ? cfg().e[entry].name : v.bl[v.bsel].name);
        char *dot = strrchr(title, '.');
        if (entry < 0 && dot) {
            *dot = 0;
        }
    }
    if (hc_cfgov_open(path, title, entry, ctx == HCX_BROWSE)) {
        hc_ui_cfgov_draw(true);
        res->redraw = true;
        g_changed = true;
    }
}

// The keys of the overlay. True: handled here; false: the key is a global one (F keys, V) and goes on.
bool cfgov_input(int act, HcUiResult *res)
{
    if (act != HCA_CONFIG_DELETE) {
        hc_cfgov_disarm();
    }
    switch (act) {
    case HCA_CURSOR_UP: hc_cfgov_move(-1); break;
    case HCA_CURSOR_DOWN: hc_cfgov_move(+1); break;
    case HCA_LIST_PAGE_DOWN:
    case HCA_LIST_PAGE_UP:
    case HCA_LIST_JUMP_DOWN:                                               // T348 D1: SHIFT with + / -
    case HCA_LIST_JUMP_UP:
        hc_cfgov_page(hc_page_dir(act) * hc_page_n(act));
        break;
    case HCA_BACK:
        cfgov_close();
        res->redraw = true;
        g_changed = true;
        return true;
    case HCA_CONFIG_DEFAULT:
        hc_cfgov_default();
        break;
    case HCA_CONFIG_DELETE:
        if (hc_cfgov_delete() == 2) {
            hc_ui_changed();
        }
        break;
    case HCA_CONFIG_RENAME:
        if (hc_cfgov().cur > 0 && !hc_cfgov_on_safe() && !hc_cfgov_on_defaults() && !hc_cfgov_on_take() && !hc_cfgov_on_patch()) {
            g_env.flow(g_env.ctx, HUF_CFGRENAME, "", -2);
        }
        return true;
    case HCA_CONFIG_CREATE:
        if (hc_cfgov().can_new) {
            hc_ui_web_name(2, "");
        }
        return true;
    case HCA_CONFIG_SETTINGS: {
        const HcCfgOv &o = hc_cfgov();
        if (o.cur > o.l.n) {                              // a patch, the safe row, the take-over row, the defaults row
            hc_cfgov_say("Settings belong to the first row (the saved ones) and to a config.", HCT_MUTED);
            break;
        }
        char path[200], title[96], name[CONFIG_NAME_MAX + 1];
        snprintf(path, sizeof(path), "%s", o.path);
        snprintf(title, sizeof(title), "%s", o.title);
        snprintf(name, sizeof(name), "%s", hc_cfgov_cur_name());
        const char *why = "";
        if (hc_web_cfg_op(HWC_EDIT, path, o.entry, title, "", name, &why)) {      // the settings overlay takes the list's place and gives it back when it closes
            hc_cfgov_say(why, HCT_WARN);
            break;
        }
        res->redraw = true;
        g_changed = true;
        return true;
    }
    case HCA_CONFIG_START: {
        if (hc_cfgov_on_take()) {                     // T382: no start: the list of the other firmwares, over the overlay
            if (hc_cfgov_take_ready()) {
                g_env.flow(g_env.ctx, HUF_TAKE, "", 0);
                return true;
            }
            break;
        }
        char path[200], name[CONFIG_NAME_MAX + 1];
        const HcCfgOv &o = hc_cfgov();
        const int entry = o.entry;
        snprintf(path, sizeof(path), "%s", o.path);
        snprintf(name, sizeof(name), "%s", hc_cfgov_cur_name());
        const bool safe = hc_cfgov_on_safe();
        const bool defaults = hc_cfgov_on_defaults();
        if (hc_cfgov_patch_grey()) {                  // S5: a patch that does not fit starts nothing; the row says why
            hc_cfgov_say("This patch does not fit the firmware: it cannot be started.", HCT_WARN);
            hc_ui_cfgov_draw(false);
            res->redraw = true;
            g_changed = true;
            return true;
        }
        cfgov_close();
        res->redraw = true;
        g_changed = true;
        const char *mode = safe ? "safe" : defaults ? "defaults" : name[0] ? "" : "plain";
        const char *patch = name[0] == '@' ? name : "", *config = name[0] == '@' ? "" : name;
        if (entry >= 0) {
            char m[200], was[HC_NOTE_MAX];
            snprintf(was, sizeof(was), "%s", hc_nav().note);
            refused(hostops_board_entry("menu.start", entry, m, sizeof(m), config, patch, mode), was, m);
        } else {
            key_op("files.start", path, config, patch, mode);       // a file of the File Browser that is no menu entry: a firmware or a large core
        }
        return true;
    }
    default:
        return false;
    }
    hc_ui_cfgov_draw(false);
    res->redraw = true;
    g_changed = true;
    return true;
}
}

// ---- T192.4: the search overlay ---------------------------------------------------------------------------------------------------------------------------
// The index is the declaration's (hostdecl.cc) and nothing else: the pages of the navigation, the rows of the pages (HItem, not the information lines) and the actions marked HAF_FIND (the
// keys of a page that has no HItem row). A row the page does not show now (field not visible) is not listed; one that is shown but does nothing now is dimmed with the page's help text.
// A boot menu entry, a file, a core is no row of the declaration: it is not found (D8).
namespace {
FindState g_find;
FindRecent g_find_rec[FIND_RECENT];
int g_find_nrec;
uint32_t g_find_rev;

int nav_act_of_view(int view)
{
    switch (view) {
    case HVW_MENU: return HCA_NAV_MENU;
    case HVW_BROWSE: return HCA_NAV_BROWSE;
    case HVW_DOWNLOAD: return HCA_NAV_DOWNLOAD;
    case HVW_EDIT: return HCA_NAV_EDIT;
    case HVW_SET: return HCA_NAV_SETTINGS;
    }
    return HCA_NONE;
}

int page_index(const HostDecl &d, const char *id)
{
    const HPage *p = hd_page(d, id);
    return p ? (int)(p - d.pages) : -1;
}

// "F8 Settings" / "F8 Settings > WiFi" (D6: the place column names the key like the core application's): the navigation key and title of the page, behind its parent's when the page is a page over the settings.
const char *page_path(const HostDecl &d, const char *id)
{
    const HPage *p = hd_page(d, id);
    if (!p) {
        return "";
    }
    const HPage *base = strchr(id, '/') ? hd_page(d, "settings") : p;
    char b[96], key[8] = "";
    for (int i = 0; base && base->nav && base->nav[i] && i < 6; i++) {
        key[i] = (char)(base->nav[i] >= 'a' && base->nav[i] <= 'z' ? base->nav[i] - 32 : base->nav[i]);
        key[i + 1] = 0;
    }
    snprintf(b, sizeof(b), "%s%s%s", key, key[0] ? " " : "", base ? base->title : "");
    if (base != p) {
        const size_t n = strlen(b);
        snprintf(b + n, sizeof(b) - n, " > %s", p->title);
    }
    return find_keep(&g_find, b);
}

void find_build(void)
{
    HostModel *m = hc_model();
    const HostDecl &d = host_decl();
    g_find.here_a = page_index(d, hd_current_page(d, *m).id);
    g_find.here_b = -1;
    for (int i = 0; i < d.npages; i++) {
        if (d.pages[i].nav) {
            find_add(&g_find, d.pages[i].title, page_path(d, d.pages[i].id), "", 0, FK_PG, i, 0, i);
        }
    }
    for (int i = 0; i < d.nitems; i++) {
        const HItem &it = d.items[i];
        if (it.kind == HI_INFO) {
            continue;
        }
        HField f;
        memset(&f, 0, sizeof(f));
        f.visible = f.enabled = true;
        if (it.field && m->field(it.field, &f) && !f.visible) {
            continue;
        }
        const char *why = f.enabled ? 0 : find_keep(&g_find, f.help[0] ? f.help : "Not available now", 60);
        find_add(&g_find, it.title, page_path(d, it.page), it.kind == HI_BUTTON ? "" : it.kind == HI_TOGGLE ? (f.on ? "On" : "Off") : find_keep(&g_find, f.value, 24), why, it.kind == HI_BUTTON ? FK_ACT : FK_SET, page_index(d, it.page), 1, i);
    }
    for (int i = 0; i < d.nactions; i++) {
        const HAction &a = d.actions[i];
        if (!(a.flags & HAF_FIND)) {
            continue;
        }
        const char *page = 0;
        for (int k = 0; k < d.nitems && !page; k++) {                    // the page the row stands on: the item of the same field or action, else the page of the view
            if ((a.field && d.items[k].field && !strcmp(a.field, d.items[k].field)) || (d.items[k].activate && !strcmp(d.items[k].activate, a.name))) {
                page = d.items[k].page;
            }
        }
        if (!page) {
            const HPage *pv = hd_page_of_view(d, a.view);
            page = pv ? pv->id : "settings";
        }
        find_add(&g_find, a.title, page_path(d, page), "", 0, FK_ACT, page_index(d, page), 2, i);
    }
}

// The way to a page of the declaration: its navigation key, and for a page over the settings (WiFi, Cores and ROMs) the row of the settings that opens it.
void find_to_page(const char *page_id)
{
    const HostDecl &d = host_decl();
    const HPage *p = hd_page(d, page_id);
    HcUiResult r;
    if (!p) {
        return;
    }
    hc_ui_input(HC_ACT_KEY(nav_act_of_view(p->view)), &r);
    const char *slash = strchr(page_id, '/');
    if (slash) {
        for (int i = 0; i < d.nitems; i++) {
            if (!strcmp(d.items[i].page, "settings") && !strcmp(d.items[i].id, slash + 1)) {
                hc_model()->field_focus(d.items[i].field);
                hc_ui_input(KEY_RETURN, &r);
                break;
            }
        }
    }
}

// RETURN on a result: the page of the row is shown and the row focused; a button or an action then gets the key the page gives it (RETURN, or the action's own intent), so the page's question
// and its refusals are what the person meets; the search runs nothing itself (R24).
void find_go(const FindEntry &e)
{
    const HostDecl &d = host_decl();
    HcUiResult r;
    if (e.b == 0) {
        hc_ui_input(HC_ACT_KEY(nav_act_of_view(d.pages[e.c].view)), &r);
    } else if (e.b == 1) {
        const HItem &it = d.items[e.c];
        find_to_page(it.page);
        if (it.field) {
            hc_model()->field_focus(it.field);
        }
        if (it.kind == HI_BUTTON) {
            hc_ui_input(KEY_RETURN, &r);
        }
    } else {
        const HAction &a = d.actions[e.c];
        find_to_page(d.pages[e.a].id);
        hc_ui_input(HC_ACT_KEY(hc_act_by_name(a.name)), &r);
    }
}

void find_open(HcUiResult *res)
{
    if (g_find.open || !find_begin(&g_find, 96, 4096, g_find_rec, &g_find_nrec)) {
        return;
    }
    g_find.open = true;
    find_build();
    find_run(&g_find);
    g_find_rev++;
    res->redraw = true;
    g_changed = true;
}

void find_input(int k, HcUiResult *res)
{
    if (HC_IS_ACT_KEY(k)) {
        return;                                       // an intent of a remote client: nothing reaches the page under the overlay
    }
    g_changed = true;
    switch (find_key(&g_find, k)) {
    case FA_CLOSE:
        find_end(&g_find);
        g_find_rev++;
        res->redraw = true;
        break;
    case FA_REDRAW:
        g_find_rev++;
        break;
    case FA_GO: {
        const FindEntry hit = *find_selected(&g_find);
        find_note_recent(&g_find, hit);
        find_end(&g_find);
        g_find_rev++;
        find_go(hit);
        res->redraw = true;
        g_changed = true;
        break;
    }
    default:
        break;
    }
}
}  // namespace

bool hc_find_open(void) { return g_find.open; }
void hc_find_close(void)
{
    if (g_find.open) {
        find_end(&g_find);
        g_find_rev++;
        g_changed = true;
    }
}
const FindState &hc_find_state(void) { return g_find; }
uint32_t hc_find_rev(void) { return g_find_rev; }

static void entry_move(int to)                    // SHIFT with UP / DOWN in the editor: the entry under the cursor
{
    char t[8];
    snprintf(t, sizeof(t), "%d", to);
    hostops_board_entry("menu.move", hc_nav().sel, 0, 0, t);
}

void hc_ui_input(int k, HcUiResult *res)
{
    memset(res, 0, sizeof(*res));
    g_changed = false;
    const HcNav &v = hc_nav();
    const int ctx = hc_ui_ctx();
    if (ctx == HCX_FIND) {
        find_input(k, res);
        return;
    }
    if (ctx == HCX_WIZARD && hc_wiz_coach() && !HC_IS_ACT_KEY(k)) {
        // T299 P7: a coach step: the wizard's keys first (D6), then the key as the view takes it - a waited or allowed intent goes through to the view
        const int vctx = hc_ui_view_ctx();
        const int vact = hc_resolve(vctx, k);
        const int c = hc_wiz_coach_key(hc_resolve(ctx, k), vact);
        if (c == TC_PASS || c == TC_WAIT) {
            const unsigned nt0 = (unsigned)v.note_tone, nh0 = (unsigned)v.note[0] * 131 + (unsigned)strlen(v.note);
            g_wiz_pass = true;
            hc_ui_input(HC_ACT_KEY(vact), res);
            g_wiz_pass = false;
            const bool noted = (unsigned)hc_nav().note_tone != nt0 || (unsigned)hc_nav().note[0] * 131 + (unsigned)strlen(hc_nav().note) != nh0;
            const bool bad = noted && (hc_nav().note_tone == HCT_WARN || hc_nav().note_tone == HCT_BAD);
            res->done = (res->redraw || res->selmove) && !bad;
            hc_wiz_coach_ran(vact, res->done);
        }
        g_changed = true;
        res->redraw = true;                                 // the panel, the bar and the mark follow (the wizard ended: the view's own foot comes back)
        return;
    }
    if (ctx == HCX_WIZARD) {                                // T294: a key of the board, or an intent the wizard's keys reach (the service's back is ESC: it ends)
        hc_wiz_key(HC_IS_ACT_KEY(k) ? HC_ACT_OF_KEY(k) : hc_resolve(ctx, k));    // the wizard acts on its own intents only
        g_changed = true;
        res->redraw = !hc_wiz_is_open() || hc_wiz_coach();  // the wizard ended, or a coach step brought a view up: the view under it is drawn again
        return;
    }
    int act;
    const int rawk = HC_IS_ACT_KEY(k) ? -1 : k;            // the key itself, for the pages that type or ignore the repeat of the key that opened them
    if (HC_IS_ACT_KEY(k)) {
        act = HC_ACT_OF_KEY(k);
        if (act == HCA_BACK) {
            act = hc_back_act(ctx);                         // the intent "back" is whatever ESC does on this page
        }
        if (!hc_act_in_ctx(ctx, act)) {
            act = HCA_NONE;                                 // no key reaches it here: it does nothing here
        }
    } else {
        act = hc_resolve(ctx, k);
    }
    if (act == HCA_FIND_OPEN) {
        find_open(res);
        return;
    }
    if (ctx == HCX_PICTURE && act != HCA_PICTURE_REVERT) {
        act = HCA_PICTURE_KEEP;                             // Q7: the first input of any kind keeps the picture the question was about; it is spent on that (LEFT / ESC goes back, Q-D5.2)
    }
    if (act == HCA_PICTURE_REVERT && hv_revert()) {
        if (g_env.picture_event) {
            g_env.picture_event(g_env.ctx, HV_REVERTED);
        }
        if (hc_nav().pm_mode) {
            hc_ui_pm_refresh(true);                         // the cursor stays on the rejected mode, "now" is back on the old one
        }
        res->redraw = true;
        g_changed = true;
        hc_arm_clear_keys();
        HcKeyArm spent;
        return;
    }
    if (act == HCA_PICTURE_KEEP && hc_picture_keep()) {
        if (g_env.pq_hide) {
            g_env.pq_hide(g_env.ctx);
        }
        hc_ui_note("Picture kept", HCT_OK);
        if (hc_nav().pm_mode) {
            hc_ui_pm_refresh(true);
        }
        res->redraw = true;
        g_changed = true;
        hc_arm_clear_keys();                // the key is spent on the picture: it ends any arm like every other non-confirming key (an arm survived it before; same on main)
        HcKeyArm spent;
        return;
    }
    if (ctx == HCX_CFG && cfgov_input(act, res)) {
        return;
    }
    if (cut_row_refused(ctx, act)) {
        hc_arm_take_row();                  // an armed DEL ends with this key
        hc_ui_note(HOSTFS_NAME_CUT, HCT_WARN);
        res->redraw = true;
        g_changed = true;
        return;
    }
    if (act == HCA_CONFIG_LIST && ctx == HCX_BROWSE && hc_nav().bsel < hc_nav().bn && hc_nav().bl[hc_nav().bsel].dir) {
        act = HCA_BROWSE_OPEN;              // GitHub #90 (T219): RIGHT on a folder goes in, as RETURN does; ".." goes up like RETURN
    } else if (act == HCA_CONFIG_LIST && (ctx == HCX_MENU || ctx == HCX_BROWSE || ctx == HCX_EDIT)) {
        if (ctx == HCX_EDIT) {              // #534: any key ends an armed DEL and the editor's note
            hc_arm_take_row();
            hc_note_clear();
        }
        cfgov_open(ctx, res);
        return;
    }
    int armed = hc_arm_take_row();          // T101 D6: only an unbroken DEL, DEL removes
    if (armed < 0 && ctx == HCX_EDIT && v.note[0]) {
        hc_note_clear();                        // the editor's note (Renamed to ...) lasts until the next key; this key's own outcome sets a new one after this
        g_changed = true;
    }
    HcKeyArm key_arm;                       // T192 D21: the arm ends with this key (yes when it is the confirming one)
    switch (act) {
    case HCA_NAV_MENU: hc_ui_go(HCV_MENU); res->redraw = true; return;
    case HCA_NAV_BROWSE:
        if (!(v.view == HCV_DOWNLOAD && hc_dl_reading())) {      // T403 D2: hc_ui_go stays on F5 then
            hc_browse_home_enter();
        }
        hc_ui_go(HCV_BROWSE);
        res->redraw = true;
        return;
    case HCA_NAV_DOWNLOAD: hc_ui_go(HCV_DOWNLOAD); res->redraw = true; return;
    case HCA_NAV_EDIT:
        if (setloc_menu_text(' ')[0] && setloc_state() != SETS_THERE && setloc_medium() != SETM_FLASH) {     // T358 S8: the boot menu is on a medium that is not there: nothing to edit and nothing that could be saved
            hc_ui_note(setloc_menu_text(' '), HCT_BAD);
            res->redraw = true;                                  // the note is on the page now
            return;
        }
        hc_ui_go(HCV_EDIT);
        res->redraw = true;
        return;
    case HCA_NAV_NET: hc_ui_set_tab(1); hc_ui_go(HCV_SET); res->redraw = true; return;      // T328: the old F7 page's name is F8 tab 2 Network (no key)
    case HCA_NAV_SETTINGS: hc_ui_go(HCV_SET); res->redraw = true; return;       // SHIFT+F7 on the C64 keyboard
    case HCA_NAV_APPS:                                                          // T324 D15, D17: the page Apps; F6 again goes back
        if (v.view == HCV_APPS) {
            hc_ui_apps_back();
            res->redraw = true;
        } else if (g_env.open_apps && !env_busy() && hc_apps_state && hc_apps_state()) {      // D16: without an application F6 does nothing
            g_apps_from = v.view;
            g_env.open_apps(g_env.ctx);
            hc_ui_go(HCV_APPS);
            res->redraw = true;
        }
        return;
    case HCA_START_LATER:
        if (g_later_set) {
            g_later_set = false;
            g_remote_ask = true;                         // the question belongs to a remote client: it answers no after 60 s
            hc_ui_start_run(g_later);
            g_remote_ask = false;
            res->redraw = true;
        }
        return;
    // The way back from a black screen: V opens the Picture page from any view (hc_ui_picture_step); RETURN or SPACE on a mode applies it and asks "Keep this picture?" (T105, T187 D5).
    case HCA_PICTURE_STEP:
        hc_arm_take_wifi();                 // this key returns before the WiFi page's keys: it ends the F arm like any other key (the arm's token ends in HcKeyArm)
        hc_ui_power_ask_end();              // T305: V leaves the question of Power cycle / Power off unanswered: nothing runs
        hc_ui_picture_step();
        res->redraw = true;
        return;
    default:
        break;
    }
    bool selmove = false;
    int sel0 = v.sel, bsel0 = v.bsel;
    const HcWindows win0 = hc_nav_windows();      // a page key moves the window itself (listwin_page): a changed window is a redraw
    // a key that changes nothing must not rebuild the view (with one core, UP/DOWN do nothing at all)
    unsigned fp0 = hc_ui_fingerprint();
    char bp0[160];
    strcpy(bp0, v.bpath);
    char path[200];
    switch (ctx) {
    case HCX_MENU:
        if (int nr = hc_nav_act(ctx, act)) { selmove = (nr & HCN_SELMOVE) != 0; }
        else if (act == HCA_ENTRY_START) {
            if (v.sel < 0 || v.sel >= cfg().n) {
            } else if (hc_startable(v.sel)) {
                hostops_board_entry("menu.start", v.sel);       // T290 D8: with its auto config; RIGHT's list has "No config"
            } else if (hc_est(v.sel) == ES_PARTIAL) {
                hc_ui_note(cor_result_str(COR_ERR_PARTIAL), HCT_WARN);   // T284 S3: the reason and the way out, the File Browser's words
            } else if (hc_est(v.sel) == ES_FWBAD && hc_ewhy(v.sel) == CFW_ERR_NO_50T) {
                hc_ui_note(cfw_result_str(CFW_ERR_NO_50T), HCT_WARN);    // T53 S9: a core built for the other FPGA part says so, not "see its badge"
            } else {
                hc_ui_note("this entry cannot be started (see its badge)", HCT_WARN);
            }
        } else if (act == HCA_SETLOC_PICK1 || act == HCA_SETLOC_PICK2) {
            char m[200];
            const int r = hostops_board("settings.pick_medium", m, sizeof(m), act == HCA_SETLOC_PICK1 ? "1" : "2");
            if (r != OPE_FAILED) {                              // T358 D13: nothing happens when no question is up
                hc_ui_note(m, r == OPE_OK ? HCT_OK : HCT_BAD);
            }
            g_changed = true;
        } else if (act == HCA_ENTRY_RECHECK) {
            hostops_board_entry("menu.check", v.sel);           // R: the full check of the selected entry again, storing size, mtime and header digest anew
        } else if (act == HCA_ENTRY_CHECK_ALL) {                // T372 D5 (#380): SHIFT R
            int open = 0;
            for (int i = 0; i < cfg().n; i++) {
                open += hc_est(i) != ES_OK;
            }
            if (open) {
                hostops_board("menu.check_all");
            } else {
                hc_ui_note(cfg().n ? "All cores are ready. Nothing to check." : "The boot menu is empty.", cfg().n ? HCT_OK : HCT_MUTED);
            }
        }
        break;
    case HCX_BROWSE_ASK:
    case HCX_BROWSE_ASK_REG:                                  // T139: the question "replace the file that is there?"
        hc_fo_replace_drop();
        if (g_env.ask) {
            g_env.ask(g_env.ctx, "", 0, 0);
        }
        g_changed = true;
        if (act == HCA_BROWSE_REPLACE) {
            hc_fo_replace_run(*g_env.fo);
        } else {
            hc_ui_note("Not replaced. Nothing was changed.", HCT_MUTED);
        }
        break;
    case HCX_BROWSE_INSPECT:                              // T152 D8: the browser picks a .cfw/.ue2 to look into
        if (int nr = hc_nav_act(ctx, act)) { selmove = (nr & HCN_SELMOVE) != 0; }
        else if (act == HCA_BROWSE_OPEN) {
            if (!hc_browse_at_media() && !env_busy() && hc_browse_sel_file(path, sizeof(path)) && hc_esp_pickable(v.bl[v.bsel].name)) {
                key_op("esp.inspect", path);
                hc_browse_load();
            } else {
                hc_ui_note("That is not a .cfw or .ue2 file", HCT_WARN);
            }
        } else if (act == HCA_BROWSE_PICK_CANCEL) {
            hc_ui_go(HCV_SET);
            res->redraw = true;
        }
        break;
    case HCX_BROWSE_PICK:                                 // T139: the browser picks the target folder
        if (int nr = hc_nav_act(ctx, act)) { selmove = (nr & HCN_SELMOVE) != 0; }
        else if (act == HCA_BROWSE_OPEN) { hc_ui_pick_confirm(); }
        else if (act == HCA_BROWSE_HOME) {                    // T414 D12: no ROM folder, as O clears the home folder on the list of media
            if (hc_fo_pick_roms() && hs_romdir()[0]) {
                char m[200];
                const int st = hostops_board("roms.folder", m, sizeof(m), "/");
                if (st == OPE_OK) {
                    hc_ui_pick_end();
                }
                hc_ui_note(m, st == OPE_OK ? HCT_OK : HCT_BAD);
            }
        }
        else if (act == HCA_BROWSE_PICK_CANCEL && hc_fo_pick_roms()) { hc_ui_pick_end(); }
        else if (act == HCA_BROWSE_PICK_CANCEL) {
            hc_ui_pick_end();
            hc_ui_note("Cancelled. Nothing was changed.", HCT_MUTED);
        }
        break;
    case HCX_BROWSE:
        if (int nr = hc_nav_act(ctx, act)) { selmove = (nr & HCN_SELMOVE) != 0; }
        else if (act == HCA_BROWSE_DELETE) {
            browse_delete(armed);
        } else if (act == HCA_BROWSE_COPY) {
            pick_start(false);
        } else if (act == HCA_BROWSE_MOVE) {
            pick_start(true);
        } else if (act == HCA_BROWSE_RENAME) {                   // T389 D9: the name is typed on the board, files.rename does it
            if (!hc_browse_at_media() && !env_busy() && v.bsel >= 0 && v.bsel < v.bn && strcmp(v.bl[v.bsel].name, "..")) {
                if ((size_t)snprintf(path, sizeof(path), "%s/%s", v.bpath, v.bl[v.bsel].name) < sizeof(path)) {
                    hc_ui_web_name(0, path);
                } else {
                    hc_ui_note("That path is too long", HCT_WARN);
                }
            }
        } else if (act == HCA_BROWSE_MKDIR) {                    // ... and files.mkdir
            if (!hc_browse_at_media() && !env_busy()) {
                hc_ui_web_name(1, v.bpath);
            }
        } else if (act == HCA_BROWSE_ADD) {
            if (hc_browse_sel_bundle(path, sizeof(path))) {       // offered for the types the boot menu takes, nowhere else (T111 Q1)
                key_op("menu.add", path);
            } else if (!hc_browse_at_media() && !env_busy() && hc_browse_sel_file(path, sizeof(path)) && hc_u2a_name(v.bl[v.bsel].name)) {     // T324 D16
                key_op("app.add", path);
                hc_ui_changed();
                res->redraw = true;
                g_changed = true;
            }
        } else if (act == HCA_BROWSE_CONVERT) {
            if (!hc_browse_at_media() && !env_busy() && hc_browse_sel_file(path, sizeof(path)) && hc_txp_name(v.bl[v.bsel].name)) {     // T271 D12: P registers a .txp
                key_op("menu.add", path);
                hc_ui_changed();
                res->redraw = true;
                g_changed = true;
            } else if (!hc_browse_at_media() && !env_busy() && hc_browse_sel_bundle(path, sizeof(path)) && cfw_is_name(path)) {     // T137: only a .cfw/.ue2
                key_op("firmware.convert", path);
            }
        } else if (act == HCA_BROWSE_RESTORE) {
            if (!hc_browse_at_media() && !env_busy() && hc_browse_sel_bundle(path, sizeof(path)) && (cfw_is_name(path) || hc_is_backup_cor(path))) {     // T137: R restores
                key_op("firmware.restore", path);
            }
        } else if (act == HCA_BROWSE_UPDATE) {
            if (!hc_browse_at_media() && !env_busy() && hc_browse_sel_file(path, sizeof(path)) && txu_is_name(v.bl[v.bsel].name)) {     // T152: U installs a .txu
                key_op("firmware.update", path);
            }
        } else if (act == HCA_BROWSE_MCFOLDER) {                 // T358 D16: the folder in the cursor holds cores: MultiCore uses it from the next start on
            if (hc_browse_at_media() || env_busy() || v.bsel < 0 || v.bsel >= v.bn || !v.bl[v.bsel].dir) {
                hc_ui_note("H on a folder that holds the folder cores: MultiCore uses it", HCT_WARN);
            } else {
                const bool up = !strcmp(v.bl[v.bsel].name, "..");
                snprintf(path, sizeof(path), "%s%s%s", v.bpath, up ? "" : "/", up ? "" : v.bl[v.bsel].name);
                key_op("folder.use", path);
            }
        } else if (act == HCA_BROWSE_OPEN) {                     // T324 D11: RETURN on a file (a folder is gone into above)
            if (g_env.open_file && !hc_browse_at_media() && !env_busy() && hc_browse_sel_file(path, sizeof(path))) {
                g_env.open_file(g_env.ctx, path);
                res->redraw = true;
            }
        } else if (act == HCA_BROWSE_HOME) {                     // T403 D1: the folder that is shown; on the list of media the key clears
            if (!env_busy()) {
                key_op("files.set_home", v.bpath);
            }
        } else if (act == HCA_BROWSE_FORMAT && hc_browse_at_media() && v.bsel < v.bn && !hc_browse_is_home_row(v.bsel)) {
            key_op("files.format", v.bl[v.bsel].name);
        } else if (act == HCA_BROWSE_START) {
            if (hc_browse_sel_bundle(path, sizeof(path))) {
                HcBrowseProbe pr;
                hc_browse_probe(&pr);                    // the manifest of the selection (the panel's probe, once per row)
                if (hc_is_full(path)) {
                    if (pr.res != CFW_OK) {
                        hc_ui_refuse_full(pr.res);
                    } else {
                        key_op("files.start", path);
                    }
                } else {
                    hc_ui_refuse(pr.res, *pr.ci);                  // T284: a .cor that is no large core is a partial core of 0.3.x: refused with the message that says why
                }
            }
        }
        break;
    case HCX_EDIT:
        if (int nr = hc_nav_act(ctx, act)) { selmove = (nr & HCN_SELMOVE) != 0; }
        else if (act == HCA_ENTRY_MOVE_UP) {
            if (v.sel > 0) {
                entry_move(v.sel - 1);
            }
        } else if (act == HCA_ENTRY_MOVE_DOWN) {
            if (v.sel + 1 < cfg().n) {
                entry_move(v.sel + 1);
            }
        } else if (act == HCA_ENTRY_DEFAULT && v.sel < cfg().n) {
            hostops_board_entry("menu.default", v.sel);
        } else if (act == HCA_ENTRY_REMOVE && v.sel < cfg().n) {
            if (armed == v.sel) {
                if (hc_arm_yes()) {
                    hostops_board_entry("menu.remove", v.sel);
                }
            } else {
                hc_ui_entry_remove_arm(v.sel);
            }
        } else if (act == HCA_ENTRY_RENAME && v.sel < cfg().n) {
            g_env.flow(g_env.ctx, HUF_RENAME, "", v.sel);
        }
        break;
    case HCX_SET_ASK: {
        const int q = hc_nav().pw_ask;
        const uint32_t now = hc_now_ms();
        if (act == HCA_SET_POWER_YES && rawk >= 0 && ((q >= 3 && q <= 5) || q == 8) && now) {    // a remote intent is no key and is never held back
            const bool early = (uint32_t)(now - g_ask_t) < FMTC_MIN_GAP_MS;
            const bool repeat = (uint32_t)(now - g_ask_ret) < FMTC_REPEAT_MS;
            g_ask_ret = now;
            if (early || repeat) {
                break;                                  // a held RETURN repeats into the question it opened: no answer
            }
        }
        power_answer(act);
        g_changed = true;
        break;
    }
    case HCX_SET:
    case HCX_WIFI:
    case HCX_PICMODES:
    case HCX_CORES:
    case HCX_CORES_ASK1:
    case HCX_CORES_ASK2:
        settings_key(act, rawk);
        break;
    case HCX_DOWNLOAD:                                       // T328 D15-D22: the list, its questions, the box of the four checks, the bar
    case HCX_DL_ASK:
    case HCX_DL_HOME:
    case HCX_DL_GATE:
    case HCX_DL_BUSY:
        hc_dl_key(act);
        g_changed = true;
        break;
    case HCX_ETH:
        hc_ui_eth_key(act, rawk);
        break;
    case HCX_APPS:                                           // T324 D17
        if (act == HCA_BACK) {
            hc_ui_apps_back();
        } else if (hc_apps_list && (act == HCA_CURSOR_UP || act == HCA_CURSOR_DOWN)) {
            const int at = hc_apps_list->sel() + (act == HCA_CURSOR_UP ? -1 : 1);
            if (at >= 0 && at < hc_apps_list->count()) {
                hc_apps_list->select(at);
                hc_note_clear();                             // the note belongs to the row it was made on
            }
        } else if (hc_apps_list && act == HCA_APPS_OPEN) {
            hc_note_clear();
            hc_apps_list->open();
        }
        res->redraw = true;
        g_changed = true;
        break;
    case HCX_COLORS:
        // stays until Esc / RUN/STOP / RETURN (or an F key, handled above): a key's auto-repeat or a stray key must not end it (the repeat of the C that opened it did)
        if (act == HCA_COLORS_REPORT) {
            g_env.colors(g_env.ctx, HUC_REPORT);
        } else if (act == HCA_COLORS_SINGLE) {
            g_env.colors(g_env.ctx, HUC_SINGLE);
        } else if (act == HCA_COLORS_MULTI) {
            g_env.colors(g_env.ctx, HUC_MULTI);
        } else if (act == HCA_COLORS_PATTERN && rawk > 0) {
            hc_nav_colors_pattern((char)rawk);
        } else if (act == HCA_COLORS_CLOSE) {
            hc_nav_colors_pattern(0);
            hc_ui_go(HCV_SET);
        }
        break;
    default:
        break;
    }
    if (armed >= 0 && hc_arm_row() < 0 && v.note[0] && (v.view == HCV_EDIT || (v.view == HCV_BROWSE && act != HCA_BROWSE_DELETE))) {
        hc_note_clear();                                 // another key than DEL: the question goes away
        g_changed = true;
        selmove = false;
    }
    if (selmove && (v.view == HCV_MENU || v.view == HCV_EDIT)) {
        if (hc_nav_window_follow()) {
            selmove = false;                         // the window scrolls: the rows are refilled
        }
    }
    if (selmove && hc_nav_windows_moved(win0)) {
        selmove = false;
    }
    unsigned fp1 = hc_ui_fingerprint();
    if (!selmove && fp0 == fp1 && !strcmp(bp0, v.bpath) && !g_changed) {
        return;                                      // nothing changed
    }
    res->selmove = selmove;
    res->sel0 = sel0;
    res->bsel0 = bsel0;
    res->redraw = !selmove;
}

// ---- T299 P6: the view a coach step needs (`goto`) ------------------------------------------------------------------------------------------------------
bool hc_ui_wiz_go(void *, const char *name)
{
    const HcNav &v = hc_nav();
    static const char *const NAV[] = { "nav.menu", "nav.browse", "nav.download", "nav.edit", "nav.net", "nav.settings" };
    static const int VIEW[] = { HCV_MENU, HCV_BROWSE, HCV_DOWNLOAD, HCV_EDIT, HCV_SET, HCV_SET };
    for (int i = 0; i < 6; i++) {
        if (!strcmp(name, NAV[i])) {
            if (hc_dl_reading() && v.view == HCV_DOWNLOAD && VIEW[i] != HCV_DOWNLOAD) {
                return false;                               // D10: a coach step does not leave F5 while it reads
            }
            const bool go = v.view != VIEW[i] || hc_cfgov_is_open() || (i == 4 && v.stab != 1);
            if (i == 4) {
                hc_ui_set_tab(1);                           // T328: the old F7 page's name is F8 tab 2 Network
            }
            if (go) {
                hc_ui_go(VIEW[i]);
            }
            return true;
        }
    }
    if (!strncmp(name, "browse:", 7)) {
        char why[96];
        const char *dot = strrchr(name, '.');
        if (dot && !strcasecmp(dot, ".cor")) {                  // a file: its folder, the cursor on its row ($corefile)
            char dir[200];
            const char *slash = strrchr(name, '/');
            int l = 0;                                          // "browse:<folder>" by hand: the board's printf has no "%.*s" (small_printf)
            for (const char *p = name; slash && p < slash && l < (int)sizeof(dir) - 1; p++) {
                dir[l++] = *p;
            }
            dir[l] = 0;
            if (!slash || !hc_ui_wiz_go(0, dir)) {
                return false;
            }
            for (int i = 0; i < v.bn; i++) {
                if (!strcmp(v.bl[i].name, slash + 1)) {
                    hc_nav_set_bsel(i);
                    return true;
                }
            }
            return false;
        }
        if (v.view != HCV_BROWSE || v.br_mode != HCB_NORMAL) {
            hc_ui_go(HCV_BROWSE);
        }
        if (strcmp(v.bpath, name + 7) && !hc_browse_goto(name + 7, why, sizeof(why))) {
            hc_browse_set_path(name + 7);                       // the folder came from the wizard's own listing ($core, $cores): read it, the listing says whether it is there
            hc_nav_set_bsel(0);
            hc_browse_load();
        }
        return v.bn > 0 && !strcmp(v.bpath, name + 7);
    }
    if (!strcmp(name, "set.cores_open")) {
        hc_ui_set_tab(hc_set_tab_of(SK_CORES));
        if (v.view != HCV_SET) {
            hc_ui_go(HCV_SET);
        }
        if (v.pm_mode) {
            hc_ui_go(HCV_SET);
        }
        if (v.cm_mode == HCM_OFF && g_env.cm) {
            return hc_cm_open(*g_env.cm);
        }
        return v.cm_mode != HCM_OFF;
    }
    // a declared row of F8 ("settings.boot"): the page comes up and the row is selected
    for (int kind = 0; kind < SK_COUNT; kind++) {
        char id[48];
        snprintf(id, sizeof(id), "settings.%s", hc_set_id(kind));
        int tab = hc_set_tab_of(kind);
        if (!strcmp(id, name) && tab >= 0) {
            if (v.view != HCV_SET) {
                hc_ui_set_tab(tab);                         // T328: F8 opens on the row's tab, hc_ui_go reads it
            }
            if (v.view != HCV_SET || v.cm_mode != HCM_OFF || v.pm_mode || v.wm_mode || v.em_mode) {
                if (v.cm_mode != HCM_OFF) {
                    hc_cm_close();
                }
                hc_ui_go(HCV_SET);
            }
            hc_ui_set_tab(tab);                             // F8 was up on another tab: it changes now and reads (after the page closed: its note stays)
            int kinds[HC_SET_KINDS_CAP], n = hc_set_kinds(kinds);
            bool there = false;
            for (int i = 0; i < n; i++) {
                if (kinds[i] == kind) {
                    hc_nav_set_ssel(i);
                    there = true;
                }
            }
            return there;                                   // Q10 review: a row that is not on the page now (Delete the core copy without a copy) is not "opened"
        }
    }
    return false;
}

// ---- rename an entry as a job ---------------------------------------------------------------------------------------------------------------------------
// The code of hostui.cc's rename_flow: modal, it returns when the person has saved or cancelled. The name goes into the boot menu's list and is read back.
namespace {

class RenameJob : public HcJob {
public:
    RenameJob(const HcFlowEnv &f, const HcRenameEnv &r, int i) : HcJob(f), re(r), idx(i) { kind = 6; }

protected:
    bool run() override;

private:
    const HcRenameEnv &re;
    int idx;
    LineEdit le;
    HcRenamePage pg;
    bool save, lead, wf;
    uint32_t t0;
    int k, rr, opener;
    char m[160];

    void draw(const char *msg, bool first)
    {
        memcpy(pg.typed, le.buf, sizeof(pg.typed));
        pg.cur = le.cur;
        snprintf(pg.msg, sizeof(pg.msg), "%s", msg);
        re.draw(re.ctx, pg, first);
    }
};

bool RenameJob::run()
{
    HJ_BEGIN();
    wf = idx == -3 || idx == -4 || idx == -5 || idx == -6;
    if (idx == -2 && !(hc_cfgov_is_open() && hc_cfgov().cur > 0)) {
        return finish(false);
    }
    if (idx != -2 && !wf && (idx < 0 || idx >= hc_cfg().n)) {
        return finish(false);
    }
    if (idx == -5 && !hc_cfgov_is_open()) {
        return finish(false);
    }
    // T198: idx -2 renames the config under the overlay's cursor (the name rules of configlist.h, the file renamed on its folder)
    if (wf) {
        const char *bn = strrchr(g_web_name_path, '/');
        le_init(&le, idx == -3 ? (bn ? bn + 1 : g_web_name_path) : idx == -6 ? g_web_name_path : "", idx == -5 ? CONFIG_NAME_MAX : LE_MAX, idx == -6 ? "" : "\\/:*?\"<>|");
        snprintf(pg.head, sizeof(pg.head), "%s", idx == -3 ? "Rename file" : idx == -4 ? "New folder" : idx == -6 ? "Setting" : "New config");
        snprintf(pg.sub, sizeof(pg.sub), "%s", idx == -5 ? hc_cfgov().title : idx == -6 ? "Type the text. RETURN keeps it, <- leaves it." : g_web_name_path);
    } else {
        le_init(&le, idx == -2 ? hc_cfgov_cur_name() : hc_cfg().e[idx].name, idx == -2 ? CONFIG_NAME_MAX : BOOT_NAME_MAX, "|");
        snprintf(pg.head, sizeof(pg.head), "%s", idx == -2 ? "Rename config" : "Rename menu entry");
        snprintf(pg.sub, sizeof(pg.sub), "%s", idx == -2 ? hc_cfgov().title : hc_cfg().e[idx].path);
    }
    opener = idx == -3 ? 'e' : idx == -4 || idx == -5 ? 'n' : idx == -6 ? 0 : 'c';
    draw("", true);
    save = false;
    lead = true;
    t0 = env.now(env.ctx);
    for (;;) {
        k = poll_key();
        if (k < 0) {
            env.sleep_ms(env.ctx, 20);
            HJ_YIELD();
            continue;
        }
        if (lead && opener && (k == opener || k == opener - 'a' + 'A') && env.now(env.ctx) - t0 < 300) {
            continue;                                // the auto-repeat of the key that opened this is not typed into the field
        }
        lead = false;
        rr = le_key(&le, k);
        if (rr == LE_CANCEL) {
            break;
        }
        if (rr == LE_DONE) {
            if (le_blank(&le) && idx != -6) {
                draw("A name cannot be empty.", false);
                continue;
            }
            if (wf) {                                    // a file, a folder, a config, a text: the operation answers; a refusal stays in the entry
                const char *bn = strrchr(g_web_name_path, '/');
                if (idx == -3 && bn && !strcmp(bn + 1, le.buf)) {
                    break;                               // the same name: nothing to do
                }
                if (!name_commit(idx, le.buf, m, sizeof(m))) {
                    draw(m[0] ? m : "That name cannot be used.", false);
                    continue;
                }
            }
            save = true;
            break;
        }
        draw("", false);
    }
    re.end(re.ctx);
    hc_ui_changed();
    if (wf) {
        if (save || idx == -3) {                     // a cancel says something for a rename only
            hc_ui_note(!save ? "Name unchanged" : idx == -3 ? "Renamed" : idx == -4 ? "Folder made" : idx == -6 ? "Setting saved" : "Config made", save ? HCT_OK : HCT_MUTED);
        }
        if (idx == -5) {
            hc_ui_cfgov_draw(true);                  // back to the overlay, which shows the new config
        }
        return finish(save);
    }
    if (idx == -2) {
        if (save) {
            hc_cfgov_rename(le.buf);                 // its message line says how it went
        }
        hc_ui_cfgov_draw(true);
        return finish(save);
    }
    if (!save) {
        hc_ui_note("Name unchanged", HCT_MUTED);
        return finish(false);
    }
    if (re.history) {
        re.history(re.ctx, le.buf);
    }
    rr = hostops_board_entry("menu.rename", idx, m, sizeof(m), le.buf);
    hc_ui_note(m, rr == OPE_OK ? HCT_OK : rr == OPE_ARG ? HCT_WARN : HCT_BAD);
    return finish(rr != OPE_ARG);
    HJ_END();
}

}  // namespace

HcJob *hc_rename_job(const HcFlowEnv &flow, const HcRenameEnv &re, int entry) { return new RenameJob(flow, re, entry); }
