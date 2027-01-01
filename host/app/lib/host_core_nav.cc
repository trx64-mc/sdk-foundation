// The navigation state of the host's screen and the intents that change it (host_core_nav.h). The text of every note is the screen's, the movements are the old on_key's,
// moved here with their conditions unchanged.
#include "host_core_nav.h"
#include "host_core_nav_rw.h"
#include "host_core_flow.h"
#include "hostfs.h"
#include "hostsetup.h"
#include "listwin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

HcNav g_nav;
HcNavPlatform g_plat;
FoNames g_marks;                          // T393: the marked names, of the folder g_mfolder
char g_mfolder[sizeof(((HcNav *)0)->bpath)];
unsigned g_mrev;

struct StartState {                       // the state a fresh start has, before anything runs
    StartState() { hc_nav_reset(); }
} g_start_state;
int g_mrows = 5, g_erows = 5, g_brows = 13, g_cmrows = 1;

HcArm g_arm;
uint32_t g_arm_seq;
int g_del_arm = -1;                       // T101 D6: the row DEL armed for removal, -1 = none
int g_wf_arm;                             // F pressed once on the WiFi page: a second F in a row forgets
HcKeyArm *g_cur_ka;

void plat_arm_drop(void) { hc_arm_drop(HARM_END_GONE); }

void note_copy(char *dst, const char *s)
{
    snprintf(dst, HC_NOTE_MAX, "%s", s ? s : "");
}

// "/" has no parent; a folder's parent is the path up to its last slash ("/" itself for a medium)
void path_up(char *p)
{
    char *s = strrchr(p, '/');
    if (s == p) {
        p[1] = 0;
    } else {
        *s = 0;
    }
}

#define HOME_ROW "[Home]"                 // T403 D4: the row behind the media
#define HOME_ROW_PATH "/" HOME_ROW

// "/[Home]" is the home folder; every other path is itself
const char *home_resolve(const char *path)
{
    return !strcmp(path, HOME_ROW_PATH) && hs_home()[0] ? hs_home() : path;
}

}  // namespace

const HcNav &hc_nav(void) { return g_nav; }
HcNav &hc_nav_rw(void) { return g_nav; }
const HcNavPlatform &hc_nav_plat(void) { return g_plat; }

void hc_nav_geometry(int menu_rows, int browse_rows, int cores_rows, int edit_rows)
{
    g_mrows = menu_rows;
    g_erows = edit_rows > 0 ? edit_rows : menu_rows;
    g_brows = browse_rows;
    g_cmrows = cores_rows;
}
int hc_nav_menu_rows(void) { return g_mrows; }
int hc_nav_edit_rows(void) { return g_erows; }
int hc_nav_browse_rows(void) { return g_brows; }
int hc_nav_cores_rows(void) { return g_cmrows; }

void hc_nav_init(const HcNavPlatform *p)
{
    memset(&g_plat, 0, sizeof(g_plat));
    if (p) {
        g_plat = *p;
    }
}

void hc_nav_reset(void)
{
    g_marks.clear();
    g_mfolder[0] = 0;
    memset(&g_nav, 0, sizeof(g_nav));
    g_nav.view = HCV_MENU;
    strcpy(g_nav.bpath, "/");
    g_nav.note_tone = HCT_MUTED;
    g_nav.nnote_tone = HCT_NONE;
    g_nav.cm_mode = HCM_OFF;
}

// ---- the arm ----------------------------------------------------------------------------------------------------------------------------------
const HcArm &hc_arm(void) { return g_arm; }

void hc_arm_register(int act, int row, const char *name, const char *note_text)
{
    if (act == AR_WIFI) {
        g_wf_arm = 1;
    } else {
        g_del_arm = row;
    }
    g_arm.act = act;
    g_arm_seq++;
    if (!g_arm_seq) {
        g_arm_seq = 1;
    }
    g_arm.token = g_arm_seq;
    g_arm.row = row;
    snprintf(g_arm.name, sizeof(g_arm.name), "%s", name ? name : "");
    snprintf(g_arm.note, sizeof(g_arm.note), "%s", note_text ? note_text : "");
}

void hc_arm_drop(int how)
{
    uint32_t tok = g_arm.act ? g_arm.token : 0;
    g_arm.act = AR_NONE;
    g_del_arm = -1;
    g_wf_arm = 0;
    if (tok && g_plat.arm_end) {
        g_plat.arm_end(tok, how);
    }
}

void hc_arm_quiet(void)
{
    g_arm.act = AR_NONE;
    g_del_arm = -1;
    g_wf_arm = 0;
}

int hc_arm_take_row(void)
{
    int r = g_del_arm;
    g_del_arm = -1;
    return r;
}
int hc_arm_take_wifi(void)
{
    int r = g_wf_arm;
    g_wf_arm = 0;
    return r;
}
int hc_arm_row(void) { return g_del_arm; }
void hc_arm_clear_keys(void)
{
    g_del_arm = -1;
    g_wf_arm = 0;
}

HcKeyArm::HcKeyArm() : prev(g_cur_ka)
{
    tok = g_arm.act ? g_arm.token : 0;
    g_arm.act = AR_NONE;
    g_cur_ka = this;
}

bool HcKeyArm::yes()
{
    if (!tok) {
        return false;
    }
    uint32_t t = tok;
    tok = 0;
    if (g_plat.arm_end) {
        g_plat.arm_end(t, HARM_END_YES);
    }
    return true;
}

HcKeyArm::~HcKeyArm()
{
    g_cur_ka = prev;
    if (tok && g_plat.arm_end) {
        g_plat.arm_end(tok, g_plat.key_local && g_plat.key_local() ? HARM_END_NO : HARM_END_GONE);
    }
}

bool hc_arm_yes(void) { return g_cur_ka && g_plat.key_local && g_plat.key_local() && g_cur_ka->yes(); }

// ---- the feedback lines --------------------------------------------------------------------------------------------------------------------
void hc_note_set(const char *text, int tone)
{
    note_copy(g_nav.note, text);
    g_nav.note_tone = (uint8_t)tone;
}
void hc_note_clear(void) { g_nav.note[0] = 0; }
void hc_nnote_set(const char *text, int tone)
{
    note_copy(g_nav.nnote, text);
    g_nav.nnote_tone = (uint8_t)tone;
}
void hc_nnote_clear(void) { g_nav.nnote[0] = 0; }

// ---- the browser -----------------------------------------------------------------------------------------------------------------------------
// The list's buffer: cap rows and one zeroed after them. It is kept between two loads (the first one never fails a later load), grown for a longer folder.
static bool br_buf(int cap)
{
    HcNav &n = g_nav;
    if (n.bl && n.bcap >= cap) {
        return true;
    }
    HostDirEntry *b = (HostDirEntry *)calloc((size_t)cap + 1, sizeof(HostDirEntry));
    if (!b) {
        return false;
    }
    if (n.bl) {                                  // growing: what was read stays (the parent row is in it)
        memcpy(b, n.bl, sizeof(HostDirEntry) * (size_t)(n.bn < n.bcap ? n.bn : n.bcap));
    }
    free(n.bl);
    n.bl = b;
    n.bcap = cap;
    return true;
}

void hc_browse_more_text(char *out, int n) { snprintf(out, n, "... %d more not shown", g_nav.bmore); }
int hc_browse_nrows(void) { return g_nav.bn + (g_nav.bmore > 0 ? 1 : 0); }
int hc_browse_nsel(void) { return g_nav.bn; }       // the rows the cursor can stand on: the "more not shown" row is a line of the list, not an entry (ux-review R10)

// The browser's position line (ux-review R5, same words as the menu's): "13-24 of 784", the entries only (the ".." row and the "more not shown"
// line are not counted), empty while the list fits its window.
void hc_browse_pos_text(char *b, int n, int first, int rows)
{
    const HcNav &v = g_nav;
    int skip = v.bup && v.bn > 0 ? 1 : 0;
    int total = v.bn - skip;
    const int marked = g_marks.count() && !strcmp(v.bpath, g_mfolder) ? g_marks.count() : 0;       // T393 D1: the position line says how many are marked
    if (hc_browse_nrows() <= rows || total <= 0) {
        b[0] = 0;
        if (marked) {
            snprintf(b, n, "%d marked", marked);
        }
        return;
    }
    int a = first - skip < 0 ? 0 : first - skip;
    int z = first + rows - skip > total ? total : first + rows - skip;
    a = a >= total ? total - 1 : a;
    snprintf(b, n, "%d-%d of %d", a + 1, z, total);
    if (marked) {
        const size_t l = strlen(b);
        snprintf(b + l, (size_t)n - l, ", %d marked", marked);
    }
}

void hc_browse_load(void)
{
    plat_arm_drop();                          // the list is read anew: an arm on one of its rows does not hold
    HcNav &n = g_nav;
    n.gen++;
    n.bup = strcmp(n.bpath, "/") != 0;
    n.bn = 0;
    n.bmore = 0;
    if (n.bwhy) {                                // the sentence of the folder before is not this folder's
        hc_note_clear();
        n.bwhy = false;
    }
    int c = -1, total = -1;
    bool part = false;
    if (n.bl && n.bcap > HC_BR_START) {          // a long folder's buffer goes back to the heap before the next one is sized against what is free
        free(n.bl);
        n.bl = 0;
        n.bcap = 0;
    }
    if (br_buf(n.bcap > HC_BR_START ? n.bcap : HC_BR_START)) {
        n.bl[0].name[0] = 0;
        if (n.bup) {
            strcpy(n.bl[0].name, "..");
            n.bl[0].dir = true;
            n.bl[0].cut = false;
            n.bl[0].size = 0;
            n.bl[0].size64 = 0;
            n.bn = 1;
        }
        c = hostpage_part(g_plat.list ? g_plat.list(n.bpath, n.bl + n.bn, n.bcap - n.bn, &total) : -1, &part);
        if (c >= 0 && total > c && g_plat.list) {      // the folder is longer than the buffer: grow it by what the heap allows (a quarter of what is free), then read again
            int want = n.bn + total;
            int room = want;
            if (g_plat.free_heap) {
                uint32_t fh = g_plat.free_heap();
                uint32_t rows = fh / 4 / (uint32_t)sizeof(HostDirEntry);
                room = rows > (uint32_t)HC_BR_HARD ? HC_BR_HARD : (int)rows;
            } else if (room > HC_BR_HARD) {
                room = HC_BR_HARD;
            }
            if (room > want) {
                room = want;
            }
            if (room > n.bcap && br_buf(room)) {
                c = hostpage_part(g_plat.list(n.bpath, n.bl + n.bn, n.bcap - n.bn, &total), &part);
            }
        }
        if (c < 0) {
            c = -1;
        }
    }
    if (c < 0 && g_plat.why && strcmp(n.bpath, "/") != 0) {      // a folder that cannot be read is no empty folder: say what is wrong and what to do (T352)
        char w[HC_NOTE_MAX];
        w[0] = 0;
        g_plat.why(n.bpath, w, sizeof(w));
        if (w[0]) {
            hc_note_set(w, HCT_BAD);
            n.bwhy = true;
        }
    }
    if (c >= 0 && part) {                          // a damaged entry: what was read before it stays usable
        hc_note_set("The folder could not be read to its end", HCT_BAD);
        n.bwhy = true;
    }
    if (c > 0) {
        n.bn += c;
        if (total > c) {
            n.bmore = total - c;                   // the user sees what did not fit: one last row
        }
    }
    if (!n.bup && n.bl && n.bn < n.bcap && hs_home()[0]) {      // T403 D4: the list of media ends with the home folder
        memset(&n.bl[n.bn], 0, sizeof(n.bl[0]));
        strcpy(n.bl[n.bn].name, HOME_ROW);
        n.bl[n.bn].dir = true;
        n.bn++;
    }
    if (n.bl) {
        memset(&n.bl[n.bn], 0, sizeof(n.bl[0]));    // the row behind the last one (the "more" row) reads as empty
    }
    if (n.bsel >= n.bn) {
        n.bsel = n.bn ? n.bn - 1 : 0;
    }
    if (g_marks.count() && strcmp(n.bpath, g_mfolder)) {      // T393 D2: another folder drops the marks
        hc_mark_none();
    } else if (g_marks.count() && c >= 0 && !part && !n.bmore) {          // a marked name that is gone goes with it
        FoNames keep;
        for (int i = 0; i < n.bn; i++) {
            if (!n.bl[i].cut && g_marks.has(n.bl[i].name)) {
                keep.add(n.bl[i].name);
            }
        }
        if (keep.count() != g_marks.count()) {
            g_marks.set(keep);
            g_mrev++;
        }
    }
    if (g_plat.loaded) {
        g_plat.loaded();
    }
}

const FoNames &hc_marks(void) { return g_marks; }
bool hc_marked(const char *name) { return g_marks.count() && !strcmp(g_nav.bpath, g_mfolder) && g_marks.has(name); }
unsigned hc_marks_rev(void) { return g_mrev; }

static bool mark_folder(void)              // false: nothing is marked here (the media level)
{
    if (hc_browse_at_media()) {
        return false;
    }
    if (strcmp(g_mfolder, g_nav.bpath)) {
        g_marks.clear();
        snprintf(g_mfolder, sizeof(g_mfolder), "%s", g_nav.bpath);
    }
    return true;
}

void hc_mark_toggle(void)
{
    HcNav &n = g_nav;
    if (n.bsel < 0 || n.bsel >= n.bn || !strcmp(n.bl[n.bsel].name, "..") || !mark_folder()) {
        return;
    }
    if (n.bl[n.bsel].cut) {                // T393: a mark is a name; a cut one may be another file's
        hc_note_set(HOSTFS_NAME_CUT, HCT_WARN);
        return;
    }
    plat_arm_drop();                       // an armed delete named other rows
    if (g_marks.has(n.bl[n.bsel].name)) {
        g_marks.remove(n.bl[n.bsel].name);
    } else {
        g_marks.add(n.bl[n.bsel].name);
    }
    g_mrev++;
    if (n.bsel + 1 < n.bn) {
        n.bsel++;
    }
}

void hc_mark_all(void)
{
    HcNav &n = g_nav;
    if (!mark_folder()) {
        return;
    }
    plat_arm_drop();
    for (int i = 0; i < n.bn; i++) {
        if (n.bl[i].cut) {
            hc_note_set(HOSTFS_NAME_CUT, HCT_WARN);      // the other rows are marked
        } else if (strcmp(n.bl[i].name, "..")) {
            g_marks.add(n.bl[i].name);
        }
    }
    g_mrev++;
}

void hc_mark_none(void)
{
    if (g_marks.count()) {
        plat_arm_drop();
        g_marks.clear();
        g_mrev++;
    }
}

void hc_mark_set(const char *folder, const FoNames *names)
{
    if (strcmp(folder, g_nav.bpath) || !mark_folder()) {
        return;
    }
    plat_arm_drop();
    if (names) {
        g_marks.set(*names);
    } else {
        g_marks.clear();
    }
    g_mrev++;
}

// T403 D5: the parent folder, the cursor on the folder that was left; row 0 when it is not in the list (gone, behind the end of a cut list, or its name is cut)
void hc_browse_up(void)
{
    char left[sizeof(g_nav.bpath)];
    const char *s = strrchr(g_nav.bpath, '/');
    snprintf(left, sizeof(left), "%s", s ? s + 1 : "");
    path_up(g_nav.bpath);
    g_nav.bsel = 0;
    hc_browse_load();
    for (int i = 0; i < g_nav.bn; i++) {
        if (!g_nav.bl[i].cut && !strcmp(g_nav.bl[i].name, left)) {
            g_nav.bsel = i;
            break;
        }
    }
}

// T403 D2, D6: coming from another view, no folder open yet, the home folder there to be read: F3 opens in it. The path is set before the view changes, so it is
// read once. A chooser never comes here (it calls hc_ui_go itself).
void hc_browse_home_enter(void)
{
    if (g_nav.view == HCV_BROWSE || !hc_browse_at_media() || !hs_home()[0] || !g_plat.home_ok || !g_plat.home_ok(hs_home())) {
        return;
    }
    hc_browse_set_path(hs_home());
    g_nav.bsel = 0;
}

bool hc_browse_is_home_row(int i)
{
    return hc_browse_at_media() && hs_home()[0] && i >= 0 && i == g_nav.bn - 1 && !strcmp(g_nav.bl[i].name, HOME_ROW);
}

void hc_browse_enter(void)
{
    HcNav &n = g_nav;
    if (n.bsel < 0 || n.bsel >= n.bn) {          // the "more not shown" row (or no row) opens nothing
        return;
    }
    if (!strcmp(n.bl[n.bsel].name, "..")) {
        hc_browse_up();
        return;
    }
    if (hc_browse_is_home_row(n.bsel)) {
        snprintf(n.bpath, sizeof(n.bpath), "%s", hs_home());
    } else {
        char np[160];
        int len = snprintf(np, sizeof(np), "%s%s%s", n.bpath, strcmp(n.bpath, "/") ? "/" : "", n.bl[n.bsel].name);
        if (len < 0 || len >= (int)sizeof(np)) {     // a path that does not fit is refused, never opened cut short
            return;
        }
        strcpy(n.bpath, np);
    }
    n.bsel = 0;
    hc_browse_load();
}

bool hc_browse_goto(const char *path, char *why, int cap)
{
    path = home_resolve(path);
    if (path[0] != '/') {
        snprintf(why, cap, "an absolute path, like /USB0/games");
        return false;
    }
    if (strcmp(path, "/") && !(g_plat.exists && g_plat.exists(path))) {
        snprintf(why, cap, "%s is not there", path);
        return false;
    }
    snprintf(g_nav.bpath, sizeof(g_nav.bpath), "%s", path);
    g_nav.bsel = 0;
    hc_browse_load();
    return true;
}

void hc_browse_set_path(const char *path) { snprintf(g_nav.bpath, sizeof(g_nav.bpath), "%s", path); }
void hc_nav_set_bsel(int i) { g_nav.bsel = i; }
void hc_nav_bsel_clamp(void)
{
    if (g_nav.bsel >= g_nav.bn) {
        g_nav.bsel = g_nav.bn ? g_nav.bn - 1 : 0;
    }
}
bool hc_browse_at_media(void) { return !strcmp(g_nav.bpath, "/"); }
void hc_nav_set_br_mode(int mode) { g_nav.br_mode = mode; }

// ---- go ------------------------------------------------------------------------------------------------------------------------------------
void hc_nav_go(int v)
{
    HcNav &n = g_nav;
    if (n.view == HCV_EDIT && v != HCV_EDIT) {
        hc_order_flush();                     // T347 D5: F7 is left: a moved order is written now (a failure is noted by the loop's retry)
    }
    n.view = v;
    plat_arm_drop();
    hc_note_clear();
    n.cm_mode = HCM_OFF;                      // T148: the Cores and ROMs page ends with the view
    n.pw_ask = 0;                             // T305: so does the question of Power cycle / Power off
    if (g_plat.ask_gone) {
        g_plat.ask_gone();
    }
    n.wm_mode = 0;                            // T184 D3: so does the WiFi page
    n.em_mode = 0;                            // T328 D13: and the Ethernet page
    n.pm_mode = 0;                            // T187 D5: and the Picture page
    n.br_mode = HCB_NORMAL;                   // T139: a target pick or a pending question ends with the view
    if (g_plat.ask_gone) {
        g_plat.ask_gone();
    }
    if (v == HCV_BROWSE) {
        hc_browse_load();
    }
    if (v == HCV_MENU || v == HCV_EDIT) {
        int total = hc_cfg().n;
        if (n.sel >= total) {
            n.sel = total ? total - 1 : 0;
        }
    }
}

// ---- the cursor keys -------------------------------------------------------------------------------------------------------------------------
namespace {

// the browser's UP / DOWN: a note on the line ends with the key (and then the rows are redrawn: no selection-only move)
int browse_cursor(int act)
{
    HcNav &n = g_nav;
    if (act == HCA_CURSOR_UP && n.bsel > 0) {
        n.bsel--;
    } else if (act == HCA_CURSOR_DOWN && n.bsel + 1 < n.bn) {
        n.bsel++;
    } else {
        return HCN_NONE;
    }
    int r = HCN_DONE | (n.note[0] ? 0 : HCN_SELMOVE);
    n.note[0] = 0;
    return r;
}

// T296: a page of a list whose selection and window are `*sel` and `*first`: HCN_NONE for an empty list
int sel_page(int *sel, int *first, int n, int rows, int act)
{
    if (n <= 0) {
        return HCN_NONE;
    }
    int t = *sel;
    hc_list_pages(&t, first, n, rows, act);
    if (t == *sel) {
        return HCN_DONE;
    }
    *sel = t;
    return HCN_DONE | HCN_SELMOVE;
}

// T296: the direction of a page intent, 0 for any other intent (T348: the jump intents are page intents of HC_JUMP_PAGES pages)
int page_dir(int act) { return hc_page_dir(act); }

// T180 D7, T296: a page moves the selection one page (the rows the list shows), stopping at the ends.
int browse_page(int act)
{
    HcNav &n = g_nav;
    if (!page_dir(act) || hc_browse_nrows() <= 0) {
        return HCN_NONE;
    }
    int t = n.bsel;
    hc_list_pages(&t, &n.bfirst, hc_browse_nrows(), g_brows, act);
    if (t >= n.bn) {                                  // the last line of a cut list is information, the cursor stops on the last entry
        t = n.bn ? n.bn - 1 : 0;
    }
    int r = HCN_DONE;
    if (t != n.bsel) {
        n.bsel = t;
        r |= n.note[0] ? 0 : HCN_SELMOVE;
        n.note[0] = 0;
    }
    return r;
}

bool row_is_dir(void) { return g_nav.bsel < g_nav.bn && g_nav.bl[g_nav.bsel].dir; }

}  // namespace

int hc_nav_act(int ctx, int act)
{
    HcNav &n = g_nav;
    switch (ctx) {
    case HCX_MENU: {
        int r = HCN_NONE;
        if (page_dir(act)) {                                              // T209 D7: a page moves the selection one page (the rows the menu shows), stopping at the ends
            r = sel_page(&n.sel, &n.mfirst, hc_cfg().n, g_mrows, act);
        } else if (act == HCA_LIST_FIRST) {                               // T372: CLR/HOME: the first entry, the window at the top
            const bool still = n.sel == 0 && n.mfirst == 0;
            n.sel = n.mfirst = 0;
            r = still ? HCN_DONE | HCN_SELMOVE : HCN_DONE;
            if (!still) {
                n.note[0] = 0;                                                // the note of R belongs to the row it was made on
            }
        } else if (act == HCA_CURSOR_UP && n.sel > 0) {
            n.sel--;
            r = HCN_DONE | HCN_SELMOVE;
        } else if (act == HCA_CURSOR_DOWN && n.sel + 1 < hc_cfg().n) {
            n.sel++;
            r = HCN_DONE | HCN_SELMOVE;
        }
        if ((r & HCN_SELMOVE) && n.note[0]) {                             // UX review 0.3.5: the note of R (or of a start) belongs to the row it was made on: it goes when the selection moves,
            n.note[0] = 0;                                                // as in the browser and the settings; the row's own state word shows again (a redraw, not a selection-only move)
            r &= ~HCN_SELMOVE;
        }
        return r;
    }
    case HCX_EDIT:
        if (page_dir(act)) {                                              // T296: Page Down / Page Up (+ and - move an entry here: the view's own keys)
            return sel_page(&n.sel, &n.efirst, hc_cfg().n, g_erows, act);
        }
        if (act == HCA_CURSOR_UP && n.sel > 0) {
            n.sel--;
            return HCN_DONE | HCN_SELMOVE;
        }
        if (act == HCA_CURSOR_DOWN && n.sel + 1 < hc_cfg().n) {
            n.sel++;
            return HCN_DONE | HCN_SELMOVE;
        }
        return HCN_NONE;
    case HCX_BROWSE_INSPECT:                                  // T152 D8: the browser picks a .cfw/.ue2 to look into
    case HCX_BROWSE_PICK:                                     // T139: the browser picks the target folder
    case HCX_BROWSE: {
        int r = browse_cursor(act);
        if (r) {
            return r;
        }
        r = browse_page(act);
        if (r) {
            return r;
        }
        if (ctx == HCX_BROWSE && act == HCA_BROWSE_MARK) {       // T393 D1
            hc_mark_toggle();
            return HCN_DONE;                                     // not HCN_SELMOVE: the row's text and the position line change, the whole view is drawn
        }
        if (ctx == HCX_BROWSE && (act == HCA_BROWSE_MARK_ALL || act == HCA_BROWSE_MARK_NONE)) {
            act == HCA_BROWSE_MARK_ALL ? hc_mark_all() : hc_mark_none();
            return HCN_DONE;
        }
        if (act == HCA_BROWSE_UP && !hc_browse_at_media()) {
            hc_browse_up();
            return HCN_DONE;
        }
        if (ctx != HCX_BROWSE && act == HCA_BROWSE_ENTER && row_is_dir()) {
            hc_browse_enter();
            return HCN_DONE;
        }
        if (act == HCA_BROWSE_OPEN && row_is_dir() && (ctx != HCX_BROWSE_PICK || strcmp(n.bl[n.bsel].name, ".."))) {
            hc_browse_enter();                                // in the pick a highlighted folder is entered, never the target of its parent (T139 D1)
            return HCN_DONE;
        }
        return HCN_NONE;
    }
    }
    return HCN_NONE;
}

void hc_nav_clamp_ssel(int cnt)
{
    if (g_nav.ssel >= cnt) {
        g_nav.ssel = cnt - 1;
    }
    if (g_nav.ssel < 0) {
        g_nav.ssel = 0;
    }
}

// T296: a page of a list that shows all its rows (the settings, the WiFi page): the selection goes to the end, or to the start
static bool flat_page(int *sel, int cnt, int act)
{
    int first = 0;
    if (cnt > 0 && hc_page_dir(act)) {
        hc_list_pages(sel, &first, cnt, cnt, act);
        return true;
    }
    return false;
}

bool hc_nav_settings_act(int act, int cnt)
{
    if (g_nav.ssel >= cnt) {
        g_nav.ssel = cnt - 1;
    }
    if (flat_page(&g_nav.ssel, cnt, act)) {
        return true;
    }
    if (act == HCA_CURSOR_UP && g_nav.ssel > 0) {
        g_nav.ssel--;
        return true;
    }
    if (act == HCA_CURSOR_DOWN && g_nav.ssel + 1 < cnt) {
        g_nav.ssel++;
        return true;
    }
    return act == HCA_CURSOR_UP || act == HCA_CURSOR_DOWN;
}

bool hc_nav_wifi_act(int act, int rows)
{
    if (flat_page(&g_nav.nsel, rows, act)) {
        return true;
    }
    if (act == HCA_CURSOR_UP && g_nav.nsel > 0) {
        g_nav.nsel--;
        return true;
    }
    if (act == HCA_CURSOR_DOWN && g_nav.nsel + 1 < rows) {
        g_nav.nsel++;
        return true;
    }
    return act == HCA_CURSOR_UP || act == HCA_CURSOR_DOWN;
}

void hc_nav_pm_open(void)
{
    g_nav.cm_mode = HCM_OFF;
    g_nav.wm_mode = 0;
    g_nav.em_mode = 0;
    g_nav.pm_mode = 1;
}

void hc_nav_pm_close(void)
{
    g_nav.pm_mode = 0;
}

void hc_nav_wifi_open(void)
{
    g_nav.wm_mode = 1;
    g_nav.em_mode = 0;
    g_nav.nsel = 0;
    g_nav.nnote[0] = 0;
}

void hc_nav_wifi_close(void)
{
    g_nav.wm_mode = 0;
    g_nav.note[0] = 0;
}

void hc_nav_eth_open(void)
{
    g_nav.em_mode = 1;
    g_nav.wm_mode = 0;
    g_nav.nsel = 0;
    g_nav.nnote[0] = 0;
}

void hc_nav_eth_close(void)
{
    g_nav.em_mode = 0;
    g_nav.note[0] = 0;
}

void hc_nav_set_tab(int tab)
{
    tab = tab < 0 ? 0 : tab >= HC_SET_TABS ? HC_SET_TABS - 1 : tab;
    if (tab != g_nav.stab) {
        g_nav.stab = tab;
        g_nav.ssel = 0;
        g_nav.note[0] = 0;
    }
}

void hc_nav_clamp_nsel(int rows)
{
    if (g_nav.nsel >= rows) {
        g_nav.nsel = rows - 1;
    }
}

void hc_nav_colors_open(void) { g_nav.view = HCV_COLORS; }
void hc_nav_colors_pattern(char c) { g_nav.cpat = c; }

// ---- cursors set from outside ----------------------------------------------------------------------------------------------------------------
void hc_nav_set_sel(int i) { g_nav.sel = i; }
void hc_nav_set_ssel(int i) { g_nav.ssel = i; }
void hc_nav_set_nsel(int i) { g_nav.nsel = i; }
int hc_nav_sel_home(void)
{
    const BootCfg &c = hc_cfg();
    const int last = bootcfg_last_index(&c);
    return last >= 0 ? last : !c.last_path[0] && c.def >= 0 && c.def < c.n ? c.def : 0;
}
void hc_nav_sel_default(void)
{
    g_nav.sel = hc_nav_sel_home();
    g_nav.mfirst = 0;
    listwin_fix(g_nav.sel, hc_cfg().n, g_mrows, &g_nav.mfirst);
}
bool hc_nav_at_home(void)
{
    int first = 0;
    const int home = hc_nav_sel_home();
    listwin_fix(home, hc_cfg().n, g_mrows, &first);
    return g_nav.sel == home && g_nav.mfirst == first;
}
void hc_nav_sel_clamp(int total)
{
    if (g_nav.sel >= total) {
        g_nav.sel = total ? total - 1 : 0;
    }
}
void hc_nav_sel_step(int d) { g_nav.sel += d; }
void hc_nav_sel_after_remove(void)
{
    if (g_nav.sel >= hc_cfg().n && g_nav.sel) {
        g_nav.sel--;
    }
}
void hc_nav_set_cm(int mode, int top)
{
    g_nav.cm_mode = mode;
    g_nav.cm_top = top;
}

void hc_nav_focus(int src, int i)
{
    HcNav &n = g_nav;
    if (src == 0 && i >= 0 && i < hc_cfg().n) {
        n.sel = i;
        if (n.view == HCV_MENU) {
            listwin_fix(n.sel, hc_cfg().n, g_mrows, &n.mfirst);
        } else if (n.view == HCV_EDIT) {
            listwin_fix(n.sel, hc_cfg().n, g_erows, &n.efirst);
        }
    } else if (src == 1 && i >= 0 && i < n.bn) {
        n.bsel = i;
        n.note[0] = 0;
    } else if (src == 2 && i >= 0) {
        n.cm_top = i;
    }
}

int hc_nav_menu_first(int total)
{
    listwin_fix(g_nav.sel, total, g_mrows, &g_nav.mfirst);
    return g_nav.mfirst;
}

int hc_nav_edit_first(int total)
{
    listwin_fix(g_nav.sel, total, g_erows, &g_nav.efirst);
    return g_nav.efirst;
}

int hc_nav_browse_first(int rows)
{
    listwin_fix(g_nav.bsel, hc_browse_nrows(), rows, &g_nav.bfirst);
    return g_nav.bfirst;
}

HcWindows hc_nav_windows(void)
{
    HcWindows w = { g_nav.mfirst, g_nav.efirst, g_nav.bfirst };
    return w;
}

bool hc_nav_windows_moved(const HcWindows &before)
{
    return g_nav.mfirst != before.m || g_nav.efirst != before.e || g_nav.bfirst != before.b;
}

bool hc_nav_window_follow(void)
{
    HcNav &n = g_nav;
    if (n.view == HCV_MENU) {
        return listwin_fix(n.sel, hc_cfg().n, g_mrows, &n.mfirst);
    }
    if (n.view == HCV_EDIT) {
        return listwin_fix(n.sel, hc_cfg().n, g_erows, &n.efirst);
    }
    return false;
}

void hc_nav_test_view(int view, int sel, int bsel)
{
    g_nav.view = view;
    g_nav.sel = sel;
    g_nav.bsel = bsel;
}

void hc_nav_test_init(void)
{
    hc_nav_sel_default();
    g_nav.mfirst = g_nav.efirst = g_nav.bfirst = 0;
    hc_note_clear();
    g_nav.ssel = 0;
    g_nav.br_mode = HCB_NORMAL;
    g_nav.view = HCV_MENU;
    g_nav.pm_mode = 0;                  // a bench case may end with the Picture page open
}

bool hc_folder_there(const char *path) { return g_plat.dir_there && g_plat.dir_there(path); }
